// PC test of xex_resources.h: read the resource sections out of a retail default.xex the way the installer does on
// the console, and write them as <out dir>\<name>.bin, to compare with tools/retail_resources.py's.
//   test_resources <default.xex> <out dir>
#include <stdio.h>
#include <stdlib.h>
#include "xex_resources.h"

static const unsigned char k_retail_key[16] = {0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                                               0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};
static const s_xex_range k_ranges[] = {
    {"4D5307E6", 0x831DF900, 0x87810}, {"radio_qn", 0x83270000, 0x491}, {"mix_l360", 0x83270500, 0x210},
    {"occl_qn", 0x83270780, 0x449},    {"obstr_qn", 0x83270C00, 0x437}, {"01", 0x83280000, 0xA000},
    {"00", 0x83290000, 0x138},
};

int main(int argc, char **argv)
{
    const int n = sizeof(k_ranges) / sizeof(k_ranges[0]);
    unsigned char *outputs[n];
    for (int i = 0; i < n; ++i)
        outputs[i] = (unsigned char *)calloc(1, k_ranges[i].size);
    static unsigned char buffer[1 << 20];
    if (!xex_read_ranges(argv[1], k_ranges, n, outputs, buffer, sizeof(buffer), k_retail_key, 0x82000000)) {
        printf("xex_read_ranges failed\n");
        return 1;
    }
    for (int i = 0; i < n; ++i) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.bin", argv[2], k_ranges[i].name);
        FILE *f = fopen(path, "wb");
        fwrite(outputs[i], 1, k_ranges[i].size, f);
        fclose(f);
    }
    printf("wrote %d resources\n", n);
    return 0;
}
