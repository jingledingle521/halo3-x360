// Read ranges of an XEX2's image without unpacking all of it: decrypt (AES-128-CBC with the file key, itself under
// the retail key) and expand (basic compression: runs of data, each followed by a run of zeros) in a stream, keeping
// only the bytes inside the requested ranges. Plain C file I/O, so the installer (on the console) and its PC test
// (installer/test_resources.cpp, against tools/retail_resources.py) run the same code.
#pragma once
#include <stdio.h>
#include <string.h>

#include "aes.h"

struct s_xex_range { const char *name; unsigned address, size; };

static unsigned xex_be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

// outputs[i] are zeroed buffers of ranges[i].size; `buffer` is scratch (a multiple of 16 bytes). Returns false when
// the file is not a basic-compressed XEX2 that decrypts to a PE image.
static bool xex_read_ranges(const char *path, const s_xex_range *ranges, int count, unsigned char **outputs, unsigned char *buffer,
                            unsigned buffer_size, const unsigned char retail_key[16], unsigned image_base)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    static unsigned char headers[0x10000];
    bool ok = fread(headers, 1, 0x18, f) == 0x18 && memcmp(headers, "XEX2", 4) == 0;
    unsigned header_size = ok ? xex_be32(headers + 8) : 0;
    ok = ok && header_size <= sizeof(headers) && fseek(f, 0, SEEK_SET) == 0 && fread(headers, 1, header_size, f) == header_size;
    unsigned security = ok ? xex_be32(headers + 0x10) : 0, format = 0;
    for (unsigned i = 0, n = ok ? xex_be32(headers + 0x14) : 0; i < n && 0x20 + 8 * i <= header_size; ++i)
        if (xex_be32(headers + 0x18 + 8 * i) == 0x3FF)
            format = xex_be32(headers + 0x1C + 8 * i);
    ok = ok && format && format + 8 <= header_size && security + 0x160 <= header_size;
    unsigned format_size = ok ? xex_be32(headers + format) : 0;
    unsigned encryption = ok ? ((unsigned)headers[format + 4] << 8 | headers[format + 5]) : 0;
    unsigned compression = ok ? ((unsigned)headers[format + 6] << 8 | headers[format + 7]) : 0;
    ok = ok && compression == 1 && format + format_size <= header_size;
    if (!ok) {
        fclose(f);
        return false;
    }
    unsigned block_count = (format_size - 8) / 8;
    unsigned char session[16];
    c_aes128_decryptor(retail_key).decrypt_block(headers + security + 0x150, session);
    c_aes128_decryptor aes(session);

    unsigned char iv[16] = {0};
    unsigned block = 0, block_data = block_count ? xex_be32(headers + format + 8) : 0;
    unsigned image = 0;   // where the next data byte goes in the image
    bool checked = false;
    buffer_size &= ~15u;
    while (block < block_count) {
        unsigned read = (unsigned)fread(buffer, 1, buffer_size, f) & ~15u;
        if (read == 0)
            break;
        if (encryption == 1)
            aes.decrypt_cbc(buffer, buffer, read, iv);
        if (!checked) {
            checked = true;
            if (buffer[0] != 'M' || buffer[1] != 'Z') {
                ok = false;
                break;
            }
        }
        unsigned at = 0;
        while (at < read && block < block_count) {
            unsigned take = read - at < block_data ? read - at : block_data;
            for (int i = 0; i < count; ++i) {   // the part of [image, image + take) inside range i
                unsigned lo = ranges[i].address - image_base, hi = lo + ranges[i].size;
                unsigned a = image > lo ? image : lo, b = image + take < hi ? image + take : hi;
                if (a < b)
                    memcpy(outputs[i] + (a - lo), buffer + at + (a - image), b - a);
            }
            image += take;
            at += take;
            block_data -= take;
            if (block_data == 0) {
                image += xex_be32(headers + format + 12 + 8 * block);   // the zeros after this run
                if (++block < block_count)
                    block_data = xex_be32(headers + format + 8 + 8 * block);
            }
        }
    }
    fclose(f);
    return ok && checked;
}
