/* SPDX-License-Identifier: MIT */
/* test_hint.c - what sequential reading costs on the stick (fat_read_h's chain hint).
 *
 *   ./test_hint image.img...
 *
 * A track is read as the MP3 source reads it: an 8 KB window from a sector boundary, the next one starting a little
 * BEHIND the end of the last (a frame never straddles a window). The sectors read from the FAT must stay about one
 * per 128 clusters of the file, whatever the cluster size; a walk from the file's start on each window is the fault.
 * Every byte is checked against a plain fat_read. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fat_ro.h"

typedef struct { uint8_t *img; uint32_t sectors, fat_lo, fat_hi, nfat, ncmd, nsec; } disk;

static int rd(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
    disk *r = ctx;
    if (lba + count > r->sectors) return -1;
    memcpy(buf, r->img + (size_t)lba * FAT_SECTOR, (size_t)count * FAT_SECTOR);
    r->ncmd++;
    r->nsec += count;
    if (lba >= r->fat_lo && lba < r->fat_hi) r->nfat += count;
    return 0;
}

int main(int argc, char **argv)
{
    int a, bad = 0;
    for (a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        disk r = {0};
        long n;
        fat_medium med = { &r, rd };
        fat_t fs;
        fat_dir d;
        fat_dirent e, big = {0};
        static uint8_t w[16 * FAT_SECTOR], ref[16 * FAT_SECTOR];

        assert(f);
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        r.img = malloc((size_t)n);
        assert(r.img && fread(r.img, 1, (size_t)n, f) == (size_t)n);
        fclose(f);
        r.sectors = (uint32_t)(n / FAT_SECTOR);
        assert(fat_mount(&fs, &med) == 0);
        assert(fat_dir_open(&fs, &d, "/TRACKS") == 0);
        while (fat_dir_next(&d, &e) > 0)
            if (!(e.attr & 0x10) && e.size > big.size)
                big = e;
        assert(big.size > 100000);
        r.fat_lo = fs.base_lba + fs.fat_lba;
        r.fat_hi = fs.base_lba + fs.data_lba;

        {
            fat_hint h = {0, 0};
            uint32_t off = 0, windows = 0, clusters = (big.size + fs.spc * FAT_SECTOR - 1) / (fs.spc * FAT_SECTOR);
            uint32_t nfat = 0, nsec = 0, ncmd = 0, once;
            while (off < big.size) {
                uint32_t base = off - off % FAT_SECTOR, len = sizeof w;
                uint32_t f0 = r.nfat, s0 = r.nsec, c0 = r.ncmd;
                int got;
                if (len > big.size - base) len = big.size - base;
                got = fat_read_h(&fs, big.cluster, big.size, base, w, len, &h);
                assert(got == (int)len);
                nfat += r.nfat - f0; nsec += r.nsec - s0; ncmd += r.ncmd - c0;
                assert(fat_read(&fs, big.cluster, big.size, base, ref, len) == (int)len);
                assert(!memcmp(w, ref, len));
                fs.cache_ok = 0;                  /* another stream took the one cached FAT sector in between */
                windows++;
                if (base + len >= big.size) break;
                off = base + len - 1u - (windows * 1103515245u + 12345u) % 2300u;   /* the next frame starts inside */
            }
            once = clusters / 128u + 1u;
            printf("%s: cluster %u B, %s %u B: %u windows, %u sectors read, %u of them FAT, %u commands\n",
                   argv[a], fs.spc * FAT_SECTOR, big.name, big.size, windows, nsec, nfat, ncmd);
            if (nfat > 2u * windows + once) {
                printf("  FAIL: the chain is walked again and again (%u FAT sectors, %u would do)\n", nfat, windows + once);
                bad = 1;
            }
        }
        free(r.img);
    }
    printf(bad ? "test_hint FAILED\n" : "test_hint ok\n");
    return bad;
}
