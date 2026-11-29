// Read the files of a Games on Demand package: an STFS-style header file (content type 0x7000) beside a "<name>.data"
// folder of Data0000..DataNNNN files that hold the game's disc partition (an XDVDFS file system) in an SVOD volume.
//
// The layout, measured on the owner's Halo 3 package (2026-11-29) and checked by reading its disc root directory:
//  - each data file: block 0 a level-1 hash block, then groups of one level-0 hash block and 204 data blocks of 4 KB;
//    41412 data blocks per full file;
//  - "enhanced GDF layout" (descriptor flag 0x40): the volume descriptor (normally at partition offset 0x10000) is data
//    block 0, and the rest of the partition follows from data block 1, starting at the partition's block
//    `start_block` (the descriptor's last field, a little-endian 24-bit number);
//  - XDVDFS: sectors of 2 KB; the volume descriptor holds the root directory's sector and size; a directory is a binary
//    tree of entries (left, right in 4-byte units, sector, size, attributes, name length, name).
// Plain C file I/O, so the installer and its PC test (installer/test_god.cpp) run the same code.
#pragma once
#include <stdio.h>
#include <string.h>

enum { k_god_block = 0x1000, k_god_blocks_per_file = 41412, k_god_blocks_per_group = 204 };

struct s_god {
    char data_dir[260];   // "<header path>.data"
    unsigned start_block;
    unsigned root_sector, root_size;
    unsigned title_id;
    FILE *file;
    int file_index;
};

static unsigned god_be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

static void god_close(s_god *god)
{
    if (god->file)
        fclose(god->file);
    god->file = 0;
    god->file_index = -1;
}

// Reads `size` bytes at the volume's data block `block` + `within` (both inside one 4 KB block).
static bool god_read_block(s_god *god, unsigned block, unsigned within, void *out, unsigned size)
{
    unsigned file = block / k_god_blocks_per_file, m = block % k_god_blocks_per_file;
    unsigned offset = (2 + (m / k_god_blocks_per_group) * (k_god_blocks_per_group + 1) + m % k_god_blocks_per_group) * k_god_block;
    if ((int)file != god->file_index) {
        god_close(god);
        char path[300];
        sprintf(path, "%s\\Data%04u", god->data_dir, file);
        god->file = fopen(path, "rb");
        if (!god->file)
            return false;
        god->file_index = (int)file;
    }
    return fseek(god->file, (long)(offset + within), SEEK_SET) == 0 && fread(out, 1, size, god->file) == size;
}

// Reads from the disc partition at byte `offset` (a sector times 2048 for anything a directory points at). Data blocks
// are contiguous in a data file between two hash blocks (204 of them, 816 KB), so each read takes as much of such a
// run as it can: reading block by block left the console's hard drive seeking (about 1.25 MB/s on the first install).
static bool god_read(s_god *god, unsigned long long offset, void *out, unsigned size)
{
    unsigned char *dst = (unsigned char *)out;
    while (size) {
        unsigned long long block = offset / k_god_block;
        unsigned within = (unsigned)(offset % k_god_block);
        if (block + 1 < god->start_block)
            return false;
        unsigned volume_block = (unsigned)(block - god->start_block + 1);
        unsigned m = volume_block % k_god_blocks_per_file;
        unsigned in_group = m % k_god_blocks_per_group;
        // Large reads go through the hash blocks too: one read of the data file's span, the hash blocks dropped in
        // memory. Up to the end of this data file and of the scratch buffer.
        static unsigned char scratch[k_god_block * 2100];   // 2048 data blocks (8 MB) and the hash blocks among them
        unsigned blocks_wanted = (within + size + k_god_block - 1) / k_god_block;
        unsigned blocks_left_in_file = k_god_blocks_per_file - m;
        unsigned blocks = blocks_wanted < blocks_left_in_file ? blocks_wanted : blocks_left_in_file;
        if (blocks > 2048)
            blocks = 2048;
        unsigned take;
        if (blocks > k_god_blocks_per_group - in_group) {
            unsigned last = volume_block + blocks - 1;
            unsigned first_raw = 2 + (m / k_god_blocks_per_group) * (k_god_blocks_per_group + 1) + in_group;
            unsigned last_m = last % k_god_blocks_per_file;
            unsigned last_raw = 2 + (last_m / k_god_blocks_per_group) * (k_god_blocks_per_group + 1) + last_m % k_god_blocks_per_group;
            unsigned raw_blocks = last_raw - first_raw + 1;
            // god_read_block positions at the first data block; read the whole span from there
            if (!god_read_block(god, volume_block, 0, scratch, raw_blocks * k_god_block))
                return false;
            take = blocks * k_god_block - within;
            if (take > size)
                take = size;
            // gather: walk the span, skipping each level-0 hash block that follows a full group
            unsigned copied = 0, raw = 0, data_index = in_group, skip = within;
            while (copied < take) {
                unsigned piece = k_god_block - skip;
                if (piece > take - copied)
                    piece = take - copied;
                memcpy(dst + copied, scratch + raw * k_god_block + skip, piece);
                copied += piece;
                skip = 0;
                ++raw;
                if (++data_index == k_god_blocks_per_group) {
                    data_index = 0;
                    ++raw;   // the hash block before the next group
                }
            }
        } else {
            unsigned long long run = (unsigned long long)(k_god_blocks_per_group - in_group) * k_god_block - within;
            take = run < size ? (unsigned)run : size;
            if (!god_read_block(god, volume_block, within, dst, take))
                return false;
        }
        dst += take;
        offset += take;
        size -= take;
    }
    return true;
}

// Opens the package whose header file is `header_path`; false unless it is a Games on Demand package of an
// enhanced-layout SVOD volume with a readable XDVDFS file system.
static bool god_open(s_god *god, const char *header_path)
{
    memset(god, 0, sizeof(*god));
    god->file_index = -1;
    FILE *f = fopen(header_path, "rb");
    if (!f)
        return false;
    unsigned char h[0x400];
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h);
    fclose(f);
    if (!ok || (memcmp(h, "LIVE", 4) && memcmp(h, "PIRS", 4) && memcmp(h, "CON ", 4)))
        return false;
    if (god_be32(h + 0x344) != 0x7000 || h[0x379] != 0x24 || !(h[0x391] & 0x40))
        return false;
    god->title_id = god_be32(h + 0x360);
    god->start_block = h[0x395] | (unsigned)h[0x396] << 8 | (unsigned)h[0x397] << 16;
    if (strlen(header_path) + 6 > sizeof(god->data_dir))
        return false;
    sprintf(god->data_dir, "%s.data", header_path);
    unsigned char vd[0x800];
    if (!god_read_block(god, 0, 0, vd, sizeof(vd)) || memcmp(vd, "MICROSOFT*XBOX*MEDIA", 20)) {
        god_close(god);
        return false;
    }
    god->root_sector = vd[0x14] | (unsigned)vd[0x15] << 8 | (unsigned)vd[0x16] << 16 | (unsigned)vd[0x17] << 24;
    god->root_size = vd[0x18] | (unsigned)vd[0x19] << 8 | (unsigned)vd[0x1A] << 16 | (unsigned)vd[0x1B] << 24;
    return true;
}

// Visits every entry of the directory at (sector, size): visit(user, name, sector, size, is_directory).
typedef bool (*god_visit)(void *user, const char *name, unsigned sector, unsigned size, bool is_directory);
static bool god_walk_node(const unsigned char *table, unsigned table_size, unsigned offset, god_visit visit, void *user, int depth)
{
    if (depth > 64 || offset + 14 > table_size)
        return true;
    const unsigned char *e = table + offset;
    unsigned left = e[0] | e[1] << 8, right = e[2] | e[3] << 8;
    if (left == 0xFFFF && right == 0xFFFF)
        return true;
    unsigned sector = e[4] | e[5] << 8 | e[6] << 16 | (unsigned)e[7] << 24;
    unsigned size = e[8] | e[9] << 8 | e[10] << 16 | (unsigned)e[11] << 24;
    unsigned attributes = e[12], length = e[13];
    if (offset + 14 + length > table_size)
        return true;
    char name[256];
    memcpy(name, e + 14, length);
    name[length] = 0;
    if (left && !god_walk_node(table, table_size, left * 4, visit, user, depth + 1))
        return false;
    if (!visit(user, name, sector, size, (attributes & 0x10) != 0))
        return false;
    return !right || god_walk_node(table, table_size, right * 4, visit, user, depth + 1);
}

static bool god_walk(s_god *god, unsigned sector, unsigned size, god_visit visit, void *user)
{
    static unsigned char tables[8][0x10000];   // one per directory depth being walked
    static int depth = 0;
    if (size == 0)
        return true;
    if (depth >= 8 || size > sizeof(tables[0]))
        return false;
    unsigned char *table = tables[depth];
    if (!god_read(god, (unsigned long long)sector * 0x800, table, size))
        return false;
    ++depth;
    bool ok = god_walk_node(table, size, 0, visit, user, 0);
    --depth;
    return ok;
}

// Copies the file at (sector, size) to `out` with `buffer` as scratch; `progress(user, bytes)` after each piece, which
// stops the copy (false) when it returns false.
static bool god_copy_file(s_god *god, unsigned sector, unsigned size, FILE *out, unsigned char *buffer, unsigned buffer_size,
                          bool (*progress)(void *, unsigned), void *user)
{
    unsigned long long offset = (unsigned long long)sector * 0x800;
    while (size) {
        unsigned take = size < buffer_size ? size : buffer_size;
        if (!god_read(god, offset, buffer, take) || fwrite(buffer, 1, take, out) != take)
            return false;
        if (progress && !progress(user, take))
            return false;
        offset += take;
        size -= take;
    }
    return true;
}
