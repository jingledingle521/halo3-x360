// PC test of god.h: list a Games on Demand package's disc and copy one file out of it.
//   test_god <package header file> [<path in the disc, e.g. default.xex or maps\shared.map> <out file>]
#include <stdio.h>
#include <string.h>
#include "god.h"

struct s_find { const char *want; unsigned sector, size; bool found, is_dir; };

static bool print_entry(void *, const char *name, unsigned sector, unsigned size, bool is_dir)
{
    printf("  %-28s sector %8u size %11u%s\n", name, sector, size, is_dir ? "  <dir>" : "");
    return true;
}

static bool find_entry(void *user, const char *name, unsigned sector, unsigned size, bool is_dir)
{
    s_find *f = (s_find *)user;
    if (_stricmp(name, f->want) == 0) {
        f->sector = sector;
        f->size = size;
        f->found = true;
        f->is_dir = is_dir;
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    s_god god;
    if (!god_open(&god, argv[1])) {
        printf("not a readable Games on Demand package\n");
        return 1;
    }
    printf("title %08X, start block %u, root sector %u size %u\n", god.title_id, god.start_block, god.root_sector, god.root_size);
    god_walk(&god, god.root_sector, god.root_size, print_entry, 0);
    if (argc < 4)
        return 0;
    // walk the path one component at a time
    unsigned sector = god.root_sector, size = god.root_size;
    char path[260];
    strncpy(path, argv[2], sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    for (char *part = strtok(path, "\\/"); part; part = strtok(0, "\\/")) {
        s_find f = {part, 0, 0, false, false};
        god_walk(&god, sector, size, find_entry, &f);
        if (!f.found) {
            printf("%s: not found\n", part);
            return 1;
        }
        sector = f.sector;
        size = f.size;
    }
    FILE *out = fopen(argv[3], "wb");
    static unsigned char buffer[8 << 20];
    bool ok = out && god_copy_file(&god, sector, size, out, buffer, sizeof(buffer), 0, 0);
    if (out)
        fclose(out);
    printf("%s: %u bytes %s\n", argv[2], size, ok ? "copied" : "FAILED");
    god_close(&god);
    return ok ? 0 : 1;
}
