/* SPDX-License-Identifier: MIT */
/* fat_ro.h - read-only FAT16/FAT32: just enough to find and read tracks.
 *
 * Why not FatFS: we need mount, list, open, read - and nothing else. No writes means
 * no journaling, no cluster allocation, no time stamps. This is ~400 lines that can be
 * read in one sitting and tested against an image made by mkfs.vfat/mtools, which is a
 * stronger test than one against a hand-built image.
 *
 * Deliberate limits: 512-byte sectors, read-only, no VFAT long-name *creation*, no
 * exFAT, no fragmented-$MFT games. Long names are read (UTF-16 -> ASCII).
 *
 * The medium is a sector reader, so this layer knows nothing about USB: in the tests it
 * is a RAM disk, on the device it is diskio -> msc_read -> bulk endpoints.
 */
#ifndef FAT_RO_H
#define FAT_RO_H

#include <stdint.h>

#define FAT_SECTOR 512u
#define FAT_NAME_MAX 256

/* A UTF-16 unit outside ASCII in an EXACT name: a byte above 0x7f derived from the
 * unit, so two names that differ only in such characters still differ. Directory
 * listings fold them all to '?' (what the UI draws); fat_stat uses this form when the
 * path it is asked for has bytes above 0x7f, and whoever builds that path (the
 * rekordbox reader) folds with the same function. */
#define FAT_FOLD_EXACT(ch)  ((char)(0x80u | (((uint32_t)(ch) ^ ((uint32_t)(ch) >> 7) \
                                                ^ ((uint32_t)(ch) >> 14)) & 0x7fu)))
#define FAT_DIR_ENTRIES 65536u         /* FAT's own limit on one directory */

typedef struct {
    void *ctx;
    /* Read `count` 512-byte sectors starting at `lba`. 0 on success. */
    int (*read)(void *ctx, uint32_t lba, uint32_t count, void *buf);
} fat_medium;

enum { FAT_TYPE_16 = 16, FAT_TYPE_32 = 32 };

typedef struct {
    const fat_medium *med;
    uint32_t base_lba;          /* the volume's first sector (an MBR partition's
                                   LBA), 0 for a superfloppy; every LBA below is
                                   volume-relative and sector() adds this */
    uint8_t  type;              /* FAT_TYPE_16 / FAT_TYPE_32 */
    uint8_t  spc;               /* sectors per cluster */
    uint32_t fat_lba;           /* first FAT */
    uint32_t data_lba;          /* first data sector */
    uint32_t root_lba;          /* FAT16: fixed root directory; FAT32: unused (0) */
    uint32_t root_entries;
    uint32_t clusters;          /* count of data clusters */
    uint32_t root_clus;         /* FAT32: root directory cluster */
    /* one-sector FAT cache: directory walks and cluster chains hammer this */
    uint32_t cache_lba;
    int      cache_ok;
    uint8_t exact;      /* names are being matched, not shown (FAT_FOLD_EXACT) */
    uint8_t  cache[FAT_SECTOR];
    char     label[12];
} fat_t;

typedef struct {
    char     name[FAT_NAME_MAX];   /* long name if the entry has one, else 8.3 */
    uint32_t size;
    uint32_t cluster;              /* first cluster */
    uint8_t  attr;                 /* 0x10 = directory */
} fat_dirent;

typedef struct {
    fat_t   *fs;
    uint32_t clus;                 /* current cluster (0 with FAT16 root) */
    uint32_t off;                  /* byte offset inside the current cluster / root */
    uint32_t idx;                  /* entry index, for callers that want it */
    int      done;
    int      root16;
    char     lfn[FAT_NAME_MAX];    /* assembled long name */
    int      lfn_len;
} fat_dir;

/* why fat_find_boot / fat_mount refused a medium - DISTINCT NEGATIVE codes
 * (0 stays success, so every existing `!= 0` / `< 0` caller keeps working). */
enum {
    FAT_ERR_READ      = -1,  /* a sector read failed (the medium, not the format) */
    FAT_ERR_SIG       = -2,  /* no 55 AA boot signature, and not tolerated (below) */
    FAT_ERR_BPS       = -3,  /* bytes per sector != 512 (fat_ro is 512-only) */
    FAT_ERR_SPC       = -4,  /* sectors per cluster invalid: 0 or not a power of two */
    FAT_ERR_CLUSTERS  = -5,  /* zero data clusters */
    FAT_ERR_ROOTCLUS  = -6,  /* FAT32 root cluster out of range */
    FAT_ERR_FAT12     = -7,  /* fewer than 4085 clusters: FAT12, not supported */
    FAT_ERR_ROOT16    = -8,  /* FAT16 volume with 0 root entries */
    FAT_ERR_NO_VOLUME = -9   /* no FAT volume at all: sector 0 is not one and no
                               * partition entry holds one (exFAT/NTFS land here too;
                               * fat_boot_info.fstype says which) */
};

/* Short token (<= 8 chars) naming a fat_mount / fat_find_boot return code, for the
 * diagnostics screen. 0 -> "ok", unknown -> "?". */
const char *fat_mount_why(int rc);

/* what fat_find_boot found on the medium, for a diagnostics screen. */
enum { FAT_SCHEME_NONE = 0, FAT_SCHEME_MBR = 1, FAT_SCHEME_GPT = 2 };
enum { FAT_CLASS_UNKNOWN = 0, FAT_CLASS_FAT = 1, FAT_CLASS_EXFAT = 2, FAT_CLASS_NTFS = 3 };
typedef struct {
    uint8_t  scheme;       /* FAT_SCHEME_*: none = superfloppy, MBR, GPT */
    uint8_t  part_type;    /* MBR: the chosen slot's type byte; GPT: 0 */
    uint8_t  fstype;       /* FAT_CLASS_* of the volume boot sector found */
    uint8_t  pad;
    uint32_t part_lba;     /* chosen partition's first LBA (0 = superfloppy) */
    uint8_t  s0_head[16];  /* sector 0, bytes 0..15 */
    uint8_t  s0_tail[2];   /* sector 0, bytes 510..511 */
} fat_boot_info;

/* Find the volume's boot sector: sector 0 of a superfloppy, an MBR entry of any
 * of the 4 slots with a known FAT type (0x01 0x04 0x06 0x0B 0x0C 0x0E), a protective
 * MBR (0xEE) -> the GPT at LBA 1 -> its first non-empty partition entry, or any
 * other nonzero-LBA slot whose boot sector's CONTENT says FAT. Reads into `bs`
 * (FAT_SECTOR bytes), returns its LBA in *lba, the story in `info` (may be NULL).
 * 0 on success (a FAT volume's boot sector), FAT_ERR_READ on a read error,
 * FAT_ERR_NO_VOLUME when no FAT volume is there (info->fstype then says what the
 * first candidate actually was: exFAT / NTFS / unknown). */
int fat_find_boot_ex(const fat_medium *med, uint32_t *lba, uint8_t *bs, fat_boot_info *info);

/* The old face of it: 0 on success, negative FAT_ERR_* (kept for the callers that
 * only want the boot sector). */
int fat_find_boot(const fat_medium *med, uint32_t *lba, uint8_t *bs);

/* Parse the BPB of the volume's boot sector (following the partition table first,
 * as fat_find_boot_ex does). 0 on success, a negative FAT_ERR_* otherwise - see
 * fat_mount_why() for each one's token. */
int fat_mount(fat_t *fs, const fat_medium *med);

/* Open a directory: "/" or "/TRACKS" or "TRACKS" (case-insensitive). */
int fat_dir_open(fat_t *fs, fat_dir *d, const char *path);

/* Open a directory by its FIRST CLUSTER, the way a directory walker already holds
 * one (a dirent's cluster, or 0 for the volume's root - FAT16's fixed root area,
 * FAT32's root cluster). No path, so no name has to be walked again: this is what
 * descending into a subdirectory costs. Both the fixed root and a cluster chain
 * are handled by fat_dir_next, which does not care where the cluster came from.
 * 0 on success, -1 when the cluster is outside the volume. */
int fat_dir_open_clus(fat_t *fs, fat_dir *d, uint32_t clus);

/* Next entry: 1 = filled, 0 = end of directory, -1 = error. Skips volume labels. */
int fat_dir_next(fat_dir *d, fat_dirent *e);

/* Resolve a full path to (size, first cluster). 0 on success. */
int fat_stat(fat_t *fs, const char *path, uint32_t *size, uint32_t *cluster);

/* Read `len` bytes at byte `offset` of a `size`-byte file starting at cluster `first`.
 * Returns bytes read (0 at or past the end), or -1.
 *
 * `size` is not optional: a cluster chain has slack past the end of the file, and
 * reading it would feed the player whatever the stick left there. Clamping here is what
 * keeps garbage out of the DAC. Stateless: the caller owns the position. */
int fat_read(fat_t *fs, uint32_t first, uint32_t size, uint32_t offset, void *buf, uint32_t len);

/* the same with a per-stream HINT - a cluster the last call read, at least 4 KB before its end (its index in the file's chain), so a
 * sequential reader continues from there instead of walking the chain from the first cluster each call. Not the last one:
 * a player's next window begins a little behind where the last one stopped, and a hint past the target
 * is no use (tests/test_hint.c). clus 0 = no hint. */
typedef struct {
    uint32_t idx;               /* the cluster's index in the chain */
    uint32_t clus;              /* the cluster, 0 = none */
} fat_hint;
int fat_read_h(fat_t *fs, uint32_t first, uint32_t size, uint32_t offset, void *buf, uint32_t len, fat_hint *h);

#endif /* FAT_RO_H */
