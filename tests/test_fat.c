/* SPDX-License-Identifier: MIT */
/* test_fat.c - fat_ro against images built by mkfs.vfat/mtools (tests/mkimage.sh).
 *
 *   ./test_fat images/f16.img images/f32.img
 *
 * The medium here is a RAM copy of the image file: exactly the interface the device
 * will wire to diskio -> msc_read -> bulk endpoints, so nothing about the filesystem
 * code changes when the medium becomes a stick.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>        /* strcasecmp */

#include "fat_ro.h"

/* the pattern mkimage.sh writes: byte i = (i*7 + (i>>8)) & 0xFF */
static uint8_t pat(uint32_t i) { return (uint8_t)((i * 7u + (i >> 8)) & 0xFFu); }

typedef struct {
    uint8_t *img;
    uint32_t sectors;
} ramdisk;

static int rd(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
    ramdisk *r = ctx;
    if (lba + count > r->sectors) return -1;
    memcpy(buf, r->img + (size_t)lba * FAT_SECTOR, (size_t)count * FAT_SECTOR);
    return 0;
}

static uint8_t *load(const char *path, uint32_t *sectors)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); exit(2); }
    fclose(f);
    *sectors = (uint32_t)(n / FAT_SECTOR);
    return p;
}

static void check_image(const char *path, int want_type, const char *want_label, uint32_t want_lba)
{
    ramdisk r = {0};
    uint32_t sectors = 0;
    r.img = load(path, &sectors);
    r.sectors = sectors;

    fat_medium med = { &r, rd };
    fat_t fs;
    assert(fat_mount(&fs, &med) == 0);
    assert(fs.type == want_type);
    assert(fs.clusters > 0);
    assert(memcmp(fs.label, want_label, strlen(want_label)) == 0);
    assert(fs.base_lba == want_lba);          /* superfloppy vs MBR partition */

    /* root: TRACKS must be there as a directory */
    fat_dir d;
    fat_dirent e;
    int found_tracks = 0;
    assert(fat_dir_open(&fs, &d, "/") == 0);
    while (fat_dir_next(&d, &e) == 1) {
        if (strcasecmp(e.name, "TRACKS") == 0) {
            assert(e.attr & 0x10);
            found_tracks = 1;
        }
    }
    assert(found_tracks);

    /* the subdirectory lists both tracks, long name and 8.3 alike */
    int n_long = 0, n_short = 0;
    assert(fat_dir_open(&fs, &d, "/TRACKS") == 0);
    while (fat_dir_next(&d, &e) == 1) {
        if (strcasecmp(e.name, "Track One 130bpm.wav") == 0) { n_long = 1; assert(e.size == 70000); }
        if (strcasecmp(e.name, "TRACK002.WAV") == 0)         { n_short = 1; assert(e.size == 1000); }
    }
    assert(n_long && n_short);

    /* the same directory by its FIRST CLUSTER (fat_dir_open_clus: what the
     * browser's folder walk descends with - a dirent's cluster, no path and no
     * name to walk again), and the root by cluster 0 in both layouts */
    {
        fat_dir d2;
        uint32_t tclus;
        int n = 0;

        assert(fat_dir_open(&fs, &d, "/TRACKS") == 0);
        tclus = d.clus;
        assert(tclus >= 2);                          /* a subdirectory is a cluster chain */
        assert(fat_dir_open_clus(&fs, &d2, tclus) == 0);
        while (fat_dir_next(&d2, &e) == 1)
            if (strcasecmp(e.name, "Track One 130bpm.wav") == 0) n++;
        assert(n == 1);

        assert(fat_dir_open_clus(&fs, &d2, 0) == 0); /* 0 = the root: FAT16's fixed
                                                       area, FAT32's root cluster */
        n = 0;
        while (fat_dir_next(&d2, &e) == 1)
            if (strcasecmp(e.name, "TRACKS") == 0) n++;
        assert(n == 1);

        assert(fat_dir_open_clus(&fs, &d2, fs.clusters + 2) == -1);   /* outside the volume */
    }

    /* path lookup is case-insensitive, both ways */
    uint32_t size = 0, clus = 0;
    assert(fat_stat(&fs, "/TRACKS/Track One 130bpm.wav", &size, &clus) == 0);
    assert(size == 70000 && clus >= 2);
    assert(fat_stat(&fs, "/tracks/track one 130bpm.wav", &size, &clus) == 0);
    assert(fat_stat(&fs, "/TRACKS/NOPE.WAV", &size, &clus) == -1);

    /* whole file, byte for byte */
    uint8_t *buf = malloc(70000);
    assert(buf);
    assert(fat_read(&fs, clus, 70000, 0, buf, 70000) == 70000);
    for (uint32_t i = 0; i < 70000; i++) {
        if (buf[i] != pat(i)) {
            fprintf(stderr, "%s: content mismatch at %u (got %02X want %02X)\n",
                    path, i, buf[i], pat(i));
            exit(1);
        }
    }

    /* the same bytes read in odd pieces across cluster boundaries */
    uint32_t off = 0;
    int step = 0;
    while (off < 70000) {
        uint32_t n = 97u + (uint32_t)(step % 1000u);
        if (off + n > 70000) n = 70000 - off;
        assert(fat_read(&fs, clus, 70000, off, buf, n) == (int)n);
        for (uint32_t i = 0; i < n; i++) assert(buf[i] == pat(off + i));
        off += n;
        step++;
    }

    /* the end of the file is a short read, not slack and not an error */
    assert(fat_read(&fs, clus, 70000, 69900, buf, 1000) == 100);
    assert(fat_read(&fs, clus, 70000, 70000, buf, 1000) == 0);
    assert(fat_read(&fs, clus, 1000, 0, buf, 70000) == 1000);   /* a smaller file clamps too */

    printf("  %s: FAT%d, label %.*s, %u clusters, long+s.3 names, "
           "70000 B byte-exact, chunked reads OK\n",
           path, fs.type, 7, fs.label, fs.clusters);
    free(buf);
    free(r.img);
}

/* the reason codes - one synthetic medium per failure, plus fat_mount_why's
 * tokens (what a diagnostics screen prints) */
static uint8_t why_img[FAT_SECTOR * 64];

static void mk_bpb(uint32_t off)                    /* a small FAT32 BPB skeleton at sector `off` */
{
    uint8_t *img = why_img + (size_t)off * FAT_SECTOR;
    memset(img, 0, FAT_SECTOR);
    img[0] = 0xEB; img[1] = 0x58; img[2] = 0x90;
    memcpy(img + 3, "MSDOS5.0", 8);                 /* OEM without "fat" in it */
    img[11] = 0x00; img[12] = 0x02;                 /* 512 bytes/sector */
    img[13] = 1;                                    /* 1 sector/cluster */
    img[14] = 32; img[15] = 0;                      /* reserved sectors */
    img[16] = 1;                                    /* 1 FAT */
    img[19] = 0x00; img[20] = 0x40;                 /* 16384 sectors total (16-bit) */
    img[36] = 64;                                   /* FAT size 32-bit = 64 */
    img[44] = 2;                                    /* root cluster 2 */
    memcpy(img + 82, "FAT32   ", 8);
    img[510] = 0x55; img[511] = 0xAA;
}

static void check_why(void)
{
    ramdisk r = { why_img, sizeof why_img / FAT_SECTOR };
    fat_medium med = { &r, rd };
    fat_t fs;
    int rc;

    memset(why_img, 0, sizeof why_img);
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_NO_VOLUME && strcmp(fat_mount_why(rc), "novol") == 0);

    memset(why_img, 0, sizeof why_img);
    why_img[510] = 0x55; why_img[511] = 0xAA;       /* a boot signature, but no BPB */
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_NO_VOLUME && strcmp(fat_mount_why(rc), "novol") == 0);

    memset(why_img, 0, sizeof why_img);
    memcpy(why_img + 3, "EXFAT   ", 8); why_img[510] = 0x55; why_img[511] = 0xAA;
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_NO_VOLUME);
    {   /* what fat_find_boot_ex reports for it: exFAT, named */
        uint32_t lba; uint8_t bs[FAT_SECTOR]; fat_boot_info bi;
        assert(fat_find_boot_ex(&med, &lba, bs, &bi) == FAT_ERR_NO_VOLUME);
        assert(bi.fstype == FAT_CLASS_EXFAT && bi.scheme == FAT_SCHEME_NONE);
    }

    memset(why_img, 0, sizeof why_img);
    memcpy(why_img + 3, "NTFS    ", 8); why_img[510] = 0x55; why_img[511] = 0xAA;
    {   uint32_t lba; uint8_t bs[FAT_SECTOR]; fat_boot_info bi;
        assert(fat_find_boot_ex(&med, &lba, bs, &bi) == FAT_ERR_NO_VOLUME);
        assert(bi.fstype == FAT_CLASS_NTFS);
    }

    mk_bpb(0);
    rc = fat_mount(&fs, &med);
    assert(rc == 0 && fs.type == FAT_TYPE_32 && strcmp(fat_mount_why(rc), "ok") == 0);

    mk_bpb(0); why_img[11] = 0x00; why_img[12] = 0x04;   /* 1024 bytes/sector */
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_BPS && strcmp(fat_mount_why(rc), "bps") == 0);

    mk_bpb(0); why_img[13] = 3;                      /* not a power of two */
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_SPC && strcmp(fat_mount_why(rc), "spc") == 0);

    mk_bpb(0);                                       /* no size in either field */
    why_img[19] = 0; why_img[20] = 0; why_img[32] = 0; why_img[33] = 0; why_img[34] = 0; why_img[35] = 0;
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_CLUSTERS && strcmp(fat_mount_why(rc), "nclus") == 0);

    mk_bpb(0); why_img[44] = 0xFF; why_img[45] = 0xFF; why_img[46] = 0xFF; why_img[47] = 0x0F;
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_ROOTCLUS && strcmp(fat_mount_why(rc), "rootcl") == 0);

    /* missing 55 AA, superfloppy - tolerated ONLY because the BPB is sane and
     * the FS-type string says FAT; without the string the sector is not a volume */
    mk_bpb(0); why_img[510] = 0; why_img[511] = 0;
    rc = fat_mount(&fs, &med);
    assert(rc == 0);                                /* string at 82 still says FAT32 */
    mk_bpb(0); why_img[510] = 0; why_img[511] = 0; memset(why_img + 82, ' ', 8);
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_NO_VOLUME);               /* unsure: not relaxed, reported */

    /* the same through a FAT-typed MBR slot (type trusted, BPB checked): no 55 AA
     * and no FAT string -> sig55aa; with the string -> tolerated */
    memset(why_img, 0, sizeof why_img);
    why_img[0x1BE + 4] = 0x0C;                      /* FAT32 LBA */
    why_img[0x1BE + 8] = 1;                         /* partition starts at LBA 1 */
    why_img[510] = 0x55; why_img[511] = 0xAA;
    mk_bpb(1);
    why_img[FAT_SECTOR + 510] = 0; why_img[FAT_SECTOR + 511] = 0;
    memset(why_img + FAT_SECTOR + 82, ' ', 8);
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_SIG && strcmp(fat_mount_why(rc), "sig55aa") == 0);
    memcpy(why_img + FAT_SECTOR + 82, "FAT32   ", 8);
    rc = fat_mount(&fs, &med);
    assert(rc == 0 && fs.base_lba == 1);

    /* FAT12: FAT16-shaped (root entries present, 16-bit FAT size), tiny volume */
    mk_bpb(0); why_img[17] = 0x00; why_img[18] = 0x02;   /* 512 root entries */
    why_img[22] = 64; why_img[36] = 0; why_img[37] = 0; why_img[38] = 0; why_img[39] = 0;
    why_img[19] = 0x00; why_img[20] = 0x10;             /* 4096 sectors -> < 4085 clusters */
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_FAT12 && strcmp(fat_mount_why(rc), "fat12") == 0);

    /* FAT16 shape with 0 root entries and no FAT size: refused */
    mk_bpb(0); why_img[17] = 0; why_img[18] = 0; why_img[22] = 0;
    why_img[36] = 0; why_img[37] = 0; why_img[38] = 0; why_img[39] = 0;
    rc = fat_mount(&fs, &med);
    assert(rc == FAT_ERR_ROOT16 && strcmp(fat_mount_why(rc), "root16") == 0);

    /* a read error is its own code (the medium, not the format) */
    {
        ramdisk bad = { why_img, 0 };               /* every read fails */
        fat_medium bmed = { &bad, rd };
        assert(fat_mount(&fs, &bmed) == FAT_ERR_READ);
        assert(strcmp(fat_mount_why(FAT_ERR_READ), "read") == 0);
    }

    puts("  reason codes: novol/sig55aa/bps/spc/nclus/rootcl/fat12/root16/read + the "
         "missing-55AA tolerance (sane BPB + FAT string only): OK");
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s IMG16 IMG32 [IMG32-MBR] [IMG32-GPT]   (build them with tests/mkimage.sh)\n", argv[0]);
        return 2;
    }
    puts("fat_ro:");
    check_image(argv[1], FAT_TYPE_16, "STICK16", 0);
    check_image(argv[2], FAT_TYPE_32, "STICK32", 0);
    if (argc > 3)                                   /* an MBR-wrapped volume */
        check_image(argv[3], FAT_TYPE_32, "STICK32", 2048);
    if (argc > 4)                                   /* a GPT-wrapped volume (mkgpt.py) */
        check_image(argv[4], FAT_TYPE_32, "STICK32", 34);
    check_why();
    puts("fat_ro: read-only FAT16+FAT32, long names, paths, cluster chains: OK");
    return 0;
}
