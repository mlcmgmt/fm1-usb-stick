/* SPDX-License-Identifier: MIT */
/* test_stick.c - the whole storage stack, end to end, on the host:
 *
 *   FAT image --fat_ro--> sectors --msc--> CBW/CSW --fake_stick--> bytes back
 *
 * This is the answer to "can we read files off a USB stick?", minus the USB
 * controller: the file's bytes arrive through the same protocol a real stick speaks,
 * and are compared against what mkimage.sh wrote.
 *
 *   ./test_stick images/f32.img
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "fake_stick.h"
#include "fat_ro.h"
#include "msc.h"

/* mkimage.sh writes byte i = (i*7 + (i>>8)) & 0xFF */
static uint8_t pat(uint32_t i) { return (uint8_t)((i * 7u + (i >> 8)) & 0xFFu); }

typedef struct {
    msc_t *m;
} stick_ctx;

/* fat_ro's medium -> MSC READ(10). One call here is one SCSI command. */
static int sector_over_msc(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
    stick_ctx *s = ctx;
    if (count > 8u) return -1;                 /* the fake's data phase is 8 sectors */
    return msc_read(s->m, lba, (uint16_t)count, buf);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s IMG   (build it with storage/mkimage.sh)\n", argv[0]);
        return 2;
    }

    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *img = malloc((size_t)n);
    if (!img || fread(img, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); return 2; }
    fclose(f);

    uint32_t sectors = (uint32_t)(n / FAT_SECTOR);

    /* the stick, as the wire sees it */
    fake_stick fake;
    msc_xport x;
    msc_t m;
    fake_stick_init(&fake, img, sectors);
    fake_stick_xport(&x, &fake);

    /* 1. what an app does first: probe, then mount the filesystem on it */
    assert(msc_probe(&m, &x, 0) == 0);
    assert(m.blocks == sectors);
    assert(m.block_size == FAT_SECTOR);

    stick_ctx ctx = { &m };
    fat_medium med = { &ctx, sector_over_msc };
    fat_t fs;
    assert(fat_mount(&fs, &med) == 0);

    /* 2. list the library folder: the track appears under its long name */
    fat_dir d;
    fat_dirent e;
    uint32_t want_clus = 0, want_size = 0;
    int seen_short = 0;
    assert(fat_dir_open(&fs, &d, "/TRACKS") == 0);
    while (fat_dir_next(&d, &e) == 1) {
        if (strcasecmp(e.name, "Track One 130bpm.wav") == 0) {
            assert(e.size == 70000);
            want_clus = e.cluster;
            want_size = e.size;
        }
        if (strcasecmp(e.name, "TRACK002.WAV") == 0) { assert(e.size == 1000); seen_short = 1; }
    }
    assert(want_clus >= 2 && want_size == 70000 && seen_short);

    /* 3. the bytes: through CBW/CSW and the cluster chain, identical to the file */
    uint8_t *buf = malloc(want_size);
    assert(buf);
    uint32_t got = 0;
    while (got < want_size) {                    /* a player streaming the file */
        uint32_t chunk = 4096u;
        if (got + chunk > want_size) chunk = want_size - got;
        int r = fat_read(&fs, want_clus, want_size, got, buf + got, chunk);
        assert(r > 0);
        got += (uint32_t)r;
    }
    for (uint32_t i = 0; i < want_size; i++) {
        if (buf[i] != pat(i)) {
            fprintf(stderr, "byte %u: got %02X want %02X\n", i, buf[i], pat(i));
            return 1;
        }
    }

    /* 4. a mid-file stall is invisible to the reader: same bytes, one recovery */
    uint32_t resets = fake.resets;
    uint8_t probe[512];
    fake.fail_next_in = 1;
    assert(fat_read(&fs, want_clus, want_size, 33000, probe, 512) == 512);
    for (uint32_t i = 0; i < 512; i++) assert(probe[i] == pat(33000 + i));
    assert(fake.resets == resets + 1);

    /* 5. the read really did travel as SCSI, not out of a cache */
    assert(fake.data_sectors > 0);
    assert(fake.commands > 10);

    printf("stack: %s  FAT%d, %u sectors (%.1f MiB), %u SCSI commands, "
           "%u data sectors, 1 recovery\n",
           argv[1], fs.type, sectors, (double)n / (1024.0 * 1024.0),
           fake.commands, fake.data_sectors);

    /* what audio streaming needs per second, against what a full-speed bus gives */
    double bytes_per_s = 44100.0 * 2.0 * 2.0;          /* stereo int16, 44.1 kHz */
    double sectors_per_s = bytes_per_s / 512.0;
    printf("        one 44.1 kHz stereo stream needs %.0f sectors/s (%.0f KB/s); two need %.0f KB/s\n",
           sectors_per_s, bytes_per_s / 1024.0, 2.0 * bytes_per_s / 1024.0);
    free(buf);
    free(img);
    puts("stack: FAT over MSC over a stick: bytes match the file: OK");
    return 0;
}
