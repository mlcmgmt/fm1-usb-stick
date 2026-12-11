/* SPDX-License-Identifier: MIT */
#ifndef FAT_RO_C_INCLUDED
#define FAT_RO_C_INCLUDED
/* fat_ro.c - read-only FAT16/FAT32. See fat_ro.h. */
#include "fat_ro.h"

#include "stick_libc.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int sector(fat_t *fs, uint32_t lba, void *buf)
{
    return fs->med->read(fs->med->ctx, fs->base_lba + lba, 1, buf);
}

static uint8_t fat_multi_ok = 1;      /* whole runs of sectors in one READ(10); off until the next mount after one failure */

/* ------------------------------------------------------- the boot sector --- */

/* the reason codes' names, for a diagnostics screen (fat_ro.h's enum). */
const char *fat_mount_why(int rc)
{
    switch (rc) {
    case 0:                 return "ok";
    case FAT_ERR_READ:      return "read";
    case FAT_ERR_SIG:       return "sig55aa";
    case FAT_ERR_BPS:       return "bps";
    case FAT_ERR_SPC:       return "spc";
    case FAT_ERR_CLUSTERS:  return "nclus";
    case FAT_ERR_ROOTCLUS:  return "rootcl";
    case FAT_ERR_FAT12:     return "fat12";
    case FAT_ERR_ROOT16:    return "root16";
    case FAT_ERR_NO_VOLUME: return "novol";
    default:                return "?";
    }
}

/* case-insensitive compare against a lowercase literal */
static int ci_eq(const uint8_t *p, const char *s, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
        if ((uint8_t)s[i] != c) return 0;
    }
    return 1;
}

/* is this BPB fully consistent? (used to tolerate a missing 55 AA - only
 * together with an OEM / FS-type string that says FAT, see fs_says_fat) */
static int bpb_sane(const uint8_t *bs)
{
    uint16_t bps = rd16(bs + 11);
    uint8_t spc = bs[13];
    uint16_t rsvd = rd16(bs + 14);
    uint8_t nfat = bs[16];
    uint16_t fatsz = rd16(bs + 22);
    uint32_t fatsz32 = rd32(bs + 36);
    uint16_t tot16 = rd16(bs + 19);
    uint32_t tot32 = rd32(bs + 32);
    return bps == FAT_SECTOR && spc && !(spc & (spc - 1u)) && rsvd && nfat &&
           (fatsz || fatsz32) && (tot16 || tot32);
}

/* the OEM name (offset 3, 8 bytes) or the FS-type string (54 / 82) says FAT */
static int fs_says_fat(const uint8_t *bs)
{
    if (ci_eq(bs + 54, "fat", 3) || ci_eq(bs + 82, "fat", 3)) return 1;
    for (uint32_t i = 0; i + 3u <= 8u; i++)
        if (ci_eq(bs + 3 + i, "fat", 3)) return 1;      /* e.g. "mkfs.fat" */
    return 0;
}

/* what a boot sector's CONTENT says it is: the strings first, then a sane
 * BPB behind 55 AA (a partition-table sector never has a sane BPB) */
static int bs_class(const uint8_t *bs)
{
    if (ci_eq(bs + 3, "exfat   ", 8)) return FAT_CLASS_EXFAT;
    if (ci_eq(bs + 3, "ntfs    ", 8)) return FAT_CLASS_NTFS;
    if (ci_eq(bs + 82, "fat32   ", 8) || ci_eq(bs + 54, "fat16   ", 8)) return FAT_CLASS_FAT;
    if (bs[510] == 0x55 && bs[511] == 0xAA && bpb_sane(bs)) return FAT_CLASS_FAT;
    return FAT_CLASS_UNKNOWN;
}

static int rd_med(const fat_medium *med, uint32_t lba, uint8_t *buf)
{
    return med->read(med->ctx, lba, 1, buf) ? FAT_ERR_READ : 0;
}

/* find the volume's boot sector, following, in order:
 *   - sector 0 itself when its content says FAT (superfloppy);
 *   - an MBR entry of ANY of the 4 slots with a known FAT type (0x01 0x04 0x06
 *     0x0B 0x0C 0x0E) - the type byte is trusted, fat_mount checks the BPB;
 *   - a protective MBR (type 0xEE): the GPT at LBA 1 ("EFI PART"), its first
 *     non-empty partition entry (first LBA != 0), that entry's boot sector;
 *   - any other nonzero-LBA slot (0x07, 0x17, unknown): its boot sector, and the
 *     CONTENT decides (FAT strings / sane BPB => FAT; "EXFAT   " at 3 => exFAT;
 *     "NTFS    " at 3 => NTFS).
 * 0 = a FAT volume's boot sector in `bs` / *lba; FAT_ERR_READ on a read error;
 * FAT_ERR_NO_VOLUME when nothing FAT is there (info->fstype says what the first
 * candidate actually was). */
int fat_find_boot_ex(const fat_medium *med, uint32_t *lba, uint8_t *bs, fat_boot_info *info)
{
    static const uint8_t FAT_TYPE[6] = { 0x01, 0x04, 0x06, 0x0B, 0x0C, 0x0E };
    fat_boot_info local;
    uint8_t s0[FAT_SECTOR];
    int e, t, rc, c0;

    if (!info) info = &local;
    memset(info, 0, sizeof *info);

    rc = rd_med(med, 0, s0);
    if (rc) return rc;
    memcpy(info->s0_head, s0, sizeof info->s0_head);
    info->s0_tail[0] = s0[510];
    info->s0_tail[1] = s0[511];

    c0 = bs_class(s0);
    if (c0 == FAT_CLASS_FAT) {              /* a superfloppy (55 AA may be
                                             * missing when the BPB is sane and the
                                             * FS string says FAT - bs_class found it) */
        info->scheme = FAT_SCHEME_NONE;
        info->fstype = FAT_CLASS_FAT;
        memcpy(bs, s0, FAT_SECTOR);
        *lba = 0;
        return 0;
    }
    if (c0 == FAT_CLASS_EXFAT || c0 == FAT_CLASS_NTFS) {
        info->scheme = FAT_SCHEME_NONE;     /* a bare exFAT / NTFS volume */
        info->fstype = (uint8_t)c0;
        return FAT_ERR_NO_VOLUME;
    }
    if (!(s0[510] == 0x55 && s0[511] == 0xAA))
        return FAT_ERR_NO_VOLUME;           /* no signature, no recognizable content */

    /* an MBR, 1: any slot with a known FAT type, in slot order */
    for (e = 0; e < 4; e++) {
        const uint8_t *p = s0 + 0x1BEu + (uint32_t)e * 16u;
        uint32_t l = rd32(p + 8);
        int fat_type = 0;
        if (!l) continue;
        for (t = 0; t < 6; t++)
            if (p[4] == FAT_TYPE[t]) { fat_type = 1; break; }
        if (!fat_type) continue;
        info->scheme = FAT_SCHEME_MBR;
        info->part_type = p[4];
        info->part_lba = l;
        rc = rd_med(med, l, bs);
        if (rc) return rc;
        info->fstype = (uint8_t)bs_class(bs);
        *lba = l;
        return 0;
    }

    /* 2: a protective MBR (type 0xEE) -> the GPT header at LBA 1 */
    for (e = 0; e < 4; e++) {
        const uint8_t *p = s0 + 0x1BEu + (uint32_t)e * 16u;
        uint8_t gpt[FAT_SECTOR];
        uint32_t ent_lba, n_ent, ent_sz, i;
        if (p[4] != 0xEEu || !rd32(p + 8)) continue;
        rc = rd_med(med, 1, gpt);
        if (rc) return rc;
        if (memcmp(gpt, "EFI PART", 8) != 0) return FAT_ERR_NO_VOLUME;
        ent_lba = rd32(gpt + 72);
        n_ent = rd32(gpt + 80);
        ent_sz = rd32(gpt + 84);
        if (!ent_lba || !n_ent || ent_sz < 128u) return FAT_ERR_NO_VOLUME;
        if (n_ent > 16u) n_ent = 16u;       /* the array's first 4 sectors suffice */
        info->scheme = FAT_SCHEME_GPT;
        for (i = 0; i < n_ent; i++) {
            uint8_t ent[FAT_SECTOR];
            const uint8_t *pe;
            uint32_t first;
            rc = rd_med(med, ent_lba + i * ent_sz / FAT_SECTOR, ent);
            if (rc) return rc;
            pe = ent + (i * ent_sz) % FAT_SECTOR;
            first = rd32(pe + 32);          /* the entry's first LBA */
            if (!first) continue;           /* empty entry */
            info->part_type = 0;            /* a GUID, not a type byte */
            info->part_lba = first;
            rc = rd_med(med, first, bs);
            if (rc) return rc;
            info->fstype = (uint8_t)bs_class(bs);
            *lba = first;
            if (info->fstype == FAT_CLASS_FAT) return 0;
            return FAT_ERR_NO_VOLUME;       /* the first non-empty entry decides */
        }
        return FAT_ERR_NO_VOLUME;
    }

    /* 3: any other nonzero-LBA slot (0x07, 0x17, unknown type): content decides */
    {
        int named = 0;
        uint8_t named_type = 0;
        uint32_t named_lba = 0;
        for (e = 0; e < 4; e++) {
            const uint8_t *p = s0 + 0x1BEu + (uint32_t)e * 16u;
            uint32_t l = rd32(p + 8);
            int c;
            if (!l) continue;
            info->scheme = FAT_SCHEME_MBR;
            info->part_type = p[4];
            info->part_lba = l;
            rc = rd_med(med, l, bs);
            if (rc) return rc;
            c = bs_class(bs);
            info->fstype = (uint8_t)c;
            *lba = l;
            if (c == FAT_CLASS_FAT) return 0;
            if ((c == FAT_CLASS_EXFAT || c == FAT_CLASS_NTFS) && !named) {
                named = c;
                named_type = p[4];
                named_lba = l;
            }
        }
        if (named) {                        /* name it: the UI says exFAT or NTFS */
            info->fstype = (uint8_t)named;
            info->part_type = named_type;
            info->part_lba = named_lba;
        }
        return FAT_ERR_NO_VOLUME;
    }
}

int fat_find_boot(const fat_medium *med, uint32_t *lba, uint8_t *bs)
{
    return fat_find_boot_ex(med, lba, bs, 0);
}

/* ------------------------------------------------------------- the FAT --- */

static int next_cluster(fat_t *fs, uint32_t c)
{
    uint32_t per = FAT_SECTOR / (fs->type == FAT_TYPE_32 ? 4u : 2u);
    uint32_t lba = fs->fat_lba + c / per;
    uint32_t off = (c % per) * (fs->type == FAT_TYPE_32 ? 4u : 2u);
    uint32_t v;

    if (fs->type == FAT_TYPE_32) {
        if (!fs->cache_ok || fs->cache_lba != lba) {
            if (sector(fs, lba, fs->cache)) return -1;
            fs->cache_lba = lba;
            fs->cache_ok = 1;
        }
        v = rd32(fs->cache + off) & 0x0FFFFFFFu;
        if (v >= 0x0FFFFFF8u) return -1;                 /* end of chain */
        if (v == 0x0FFFFFF7u || v < 2u || v >= fs->clusters + 2u) return -1;  /* bad, free or outside */
        return (int)v;
    } else {
        if (!fs->cache_ok || fs->cache_lba != lba) {
            if (sector(fs, lba, fs->cache)) return -1;
            fs->cache_lba = lba;
            fs->cache_ok = 1;
        }
        v = rd16(fs->cache + off);
        if (v >= 0xFFF8u) return -1;                     /* end of chain */
        if (v < 2u || v >= fs->clusters + 2u) return -1; /* free, or outside the volume */
        return (int)v;
    }
}

/* Byte lba of the first sector of a cluster. Cluster numbers are 2-based. */
static uint32_t clus_lba(const fat_t *fs, uint32_t c)
{
    return fs->data_lba + (c - 2u) * fs->spc;
}

/* ------------------------------------------------------------ mounting --- */

int fat_mount(fat_t *fs, const fat_medium *med)
{
    uint8_t bs[FAT_SECTOR];
    uint32_t total, fatsz, rootsec;

    memset(fs, 0, sizeof *fs);
    fs->med = med;
    fat_multi_ok = 1;                       /* a new mount: try whole runs again */
    {   /* follow an MBR to the volume's boot sector; fs->base_lba makes every
         * later LBA volume-relative. distinct reason codes come back */
        uint32_t boot_lba;
        int rc = fat_find_boot_ex(med, &boot_lba, bs, 0);
        if (rc) return rc;                  /* FAT_ERR_READ / FAT_ERR_NO_VOLUME */
        fs->base_lba = boot_lba;
    }
    if (bs[510] != 0x55 || bs[511] != 0xAA) {
        /* some cheap sticks omit 55 AA - tolerate that ONLY when the rest of
         * the BPB is fully consistent AND the OEM / FS-type string says FAT;
         * otherwise the sector is just not a boot sector */
        if (!(bpb_sane(bs) && fs_says_fat(bs))) return FAT_ERR_SIG;
    }

    uint16_t bps = rd16(bs + 11);
    if (bps != FAT_SECTOR) return FAT_ERR_BPS;               /* 512 only, by design */
    fs->spc = bs[13];
    if (!fs->spc || (fs->spc & (fs->spc - 1u))) return FAT_ERR_SPC;   /* power of two */
    uint16_t rsvd = rd16(bs + 14);
    uint8_t nfat = bs[16];
    fs->root_entries = rd16(bs + 17);
    total = rd16(bs + 19);
    if (!total) total = rd32(bs + 32);                      /* either field, */
    fatsz = rd16(bs + 22);
    if (!fatsz) fatsz = rd32(bs + 36);

    rootsec = (fs->root_entries * 32u + FAT_SECTOR - 1u) / FAT_SECTOR;
    fs->fat_lba = rsvd;
    fs->root_lba = rsvd + nfat * fatsz;
    fs->data_lba = fs->root_lba + rootsec;

    uint32_t datasec = total > fs->data_lba ? total - fs->data_lba : 0;
    fs->clusters = datasec / fs->spc;
    if (!fs->clusters) return FAT_ERR_CLUSTERS;

    /* The type follows the cluster count, not the label on the tin: a "FAT16" volume
     * with >4085 clusters is FAT32 whatever the BPB claims. */
    if (fatsz && fs->root_entries == 0) {
        fs->type = FAT_TYPE_32;
        fs->root_clus = rd32(bs + 44);
        if (fs->root_clus < 2 || fs->root_clus >= fs->clusters + 2) return FAT_ERR_ROOTCLUS;
    } else if (fs->clusters < 4085u) {
        return FAT_ERR_FAT12;              /* FAT12: not supported, and never on a stick */
    } else {
        fs->type = FAT_TYPE_16;                              /* 4085..65524 clusters */
        if (fs->root_entries == 0) return FAT_ERR_ROOT16;
    }

    /* Volume label, for the UI. FAT32 extends the BPB by 28 bytes, so the boot
     * signature and the label sit at different offsets than on FAT16 — getting this
     * wrong silently loses the label (the tests caught exactly that). */
    memset(fs->label, 0, sizeof fs->label);
    if (fs->type == FAT_TYPE_16 && bs[38] == 0x29) memcpy(fs->label, bs + 43, 11);
    if (fs->type == FAT_TYPE_32 && bs[66] == 0x29) memcpy(fs->label, bs + 71, 11);
    fs->cache_ok = 0;
    return 0;
}

/* ---------------------------------------------------------- directories --- */

/* Assemble a UTF-16LE long-name entry into d->lfn at slot (seq-1)*13. */
static void lfn_take(fat_dir *d, const uint8_t *e)
{
    uint32_t seq = e[0] & 0x1Fu;
    uint32_t at = (seq - 1u) * 13u;
    static const uint8_t pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

    if (!seq) return;
    if (e[0] & 0x40u) {                       /* last entry of the name: start clean */
        memset(d->lfn, 0, sizeof d->lfn);
        d->lfn_len = 0;
    }
    for (uint32_t i = 0; i < 13u; i++) {
        uint16_t ch = rd16(e + pos[i]);
        if (!ch || ch == 0xFFFFu) continue;
        uint32_t k = at + i;
        if (k + 1u >= sizeof d->lfn) break;
        d->lfn[k] = ch < 0x80u ? (char)ch              /* ASCII-fold: what the UI draws */
                    : d->fs->exact ? FAT_FOLD_EXACT(ch) : '?';
        if ((int)k + 1 > d->lfn_len) d->lfn_len = (int)k + 1;
    }
}

/* the NT case bits lower LETTERS only: "SONG.MP3" with both set is "song.mp3",
 * never "song.mpS" (adding 32 to everything turned every digit into a letter and
 * hid every lowercase 8.3 .mp3 from the browser) */
static char sn_lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static void short_name(const uint8_t *e, char *out)
{
    uint32_t n = 0;
    uint8_t nt = e[12];

    for (int i = 0; i < 8; i++) {
        char c = (char)e[i];
        if (c == ' ') break;
        if (i == 0 && c == 0x05) c = (char)0xE5;
        out[n++] = (nt & 0x08) ? sn_lower(c) : c;
    }
    if (e[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11; i++) {
            char c = (char)e[i];
            if (c == ' ') break;
            out[n++] = (nt & 0x10) ? sn_lower(c) : c;
        }
    }
    out[n] = 0;
}

/* the root is cluster 0 to a walker: FAT16's fixed area is flagged root16, FAT32's
 * root cluster stands in for it (see fat_dir_next). Any other cluster must be
 * inside the data area. */
int fat_dir_open_clus(fat_t *fs, fat_dir *d, uint32_t clus)
{
    memset(d, 0, sizeof *d);
    d->fs = fs;
    if (clus < 2) {
        if (fs->type == FAT_TYPE_32) {
            d->clus = fs->root_clus;
        } else {
            d->root16 = 1;
            d->clus = 0;
        }
        return 0;
    }
    if (clus >= fs->clusters + 2) return -1;
    d->clus = clus;
    return 0;
}

int fat_dir_open(fat_t *fs, fat_dir *d, const char *path)
{
    memset(d, 0, sizeof *d);
    d->fs = fs;

    while (*path == '/') path++;
    if (!*path)                                     /* root */
        return fat_dir_open_clus(fs, d, 0);

    /* walk down: each segment must be a directory */
    uint32_t clus = fs->type == FAT_TYPE_32 ? fs->root_clus : 0;
    char seg[FAT_NAME_MAX];

    while (*path) {
        uint32_t n = 0;
        while (*path == '/') path++;
        while (*path && *path != '/') { if (n + 1u < sizeof seg) seg[n++] = *path; path++; }
        seg[n] = 0;
        if (!n) continue;

        fat_dir walk;
        memset(&walk, 0, sizeof walk);
        walk.fs = fs;
        walk.root16 = (clus == 0 && fs->type == FAT_TYPE_16);
        walk.clus = clus;

        fat_dirent e;
        int found = 0, r;
        while ((r = fat_dir_next(&walk, &e)) == 1) {
            if (!(e.attr & 0x10)) continue;
            if (strcasecmp(e.name, seg) == 0) { clus = e.cluster; found = 1; break; }
        }
        if (!found) return -1;
    }

    d->clus = clus;
    return 0;
}

int fat_dir_next(fat_dir *d, fat_dirent *e)
{
    fat_t *fs = d->fs;
    uint8_t sec[FAT_SECTOR];

    if (d->done) return 0;

    for (;;) {
        uint32_t lba;
        uint32_t in_cluster_limit = fs->spc * FAT_SECTOR;

        if ((uint32_t)d->idx >= FAT_DIR_ENTRIES) { d->done = 1; return 0; }   /* a chain that loops */

        if (d->root16) {
            if (d->off >= fs->root_entries * 32u) { d->done = 1; return 0; }
            lba = fs->root_lba + d->off / FAT_SECTOR;
        } else {
            if (d->clus < 2) { d->done = 1; return 0; }
            if (d->off >= in_cluster_limit) {                 /* next cluster of the dir */
                int nc = next_cluster(fs, d->clus);
                if (nc < 0) { d->done = 1; return 0; }
                d->clus = (uint32_t)nc;
                d->off = 0;
            }
            lba = clus_lba(fs, d->clus) + d->off / FAT_SECTOR;
        }

        if (sector(fs, lba, sec)) return -1;

        uint32_t at = d->off % FAT_SECTOR;
        for (; at + 32u <= FAT_SECTOR; at += 32u) {
            const uint8_t *p = sec + at;
            d->off += 32u;
            d->idx++;

            if (p[0] == 0x00) { d->done = 1; return 0; }       /* end of directory */
            if (p[0] == 0xE5) { d->lfn_len = 0; continue; }    /* deleted */
            if (p[11] == 0x0F) { lfn_take(d, p); continue; }   /* long-name fragment */
            if (p[11] & 0x08) { d->lfn_len = 0; continue; }    /* volume label */

            e->attr = p[11];
            e->cluster = (uint32_t)rd16(p + 26) | ((uint32_t)rd16(p + 20) << 16);
            e->size = rd32(p + 28);
            if (d->lfn_len > 0) {
                memcpy(e->name, d->lfn, sizeof e->name);
                e->name[sizeof e->name - 1] = 0;
            } else {
                short_name(p, e->name);
            }
            d->lfn_len = 0;
            return 1;
        }
    }
}

static int stat_walk(fat_t *fs, const char *path, uint32_t *size, uint32_t *cluster)
{
    const char *slash = strrchr(path, '/');
    char dirpath[FAT_NAME_MAX];
    const char *name = path;

    if (slash) {
        uint32_t n = (uint32_t)(slash - path);
        if (n >= sizeof dirpath) return -1;
        if (n == 0) { dirpath[0] = '/'; dirpath[1] = 0; } else { memcpy(dirpath, path, n); dirpath[n] = 0; }
        name = slash + 1;
    } else {
        dirpath[0] = '/'; dirpath[1] = 0;
    }

    fat_dir d;
    if (fat_dir_open(fs, &d, dirpath)) return -1;
    fat_dirent e;
    int r;
    while ((r = fat_dir_next(&d, &e)) == 1) {
        if (strcasecmp(e.name, name) == 0) {
            if (e.attr & 0x10) return -1;
            if (size) *size = e.size;
            if (cluster) *cluster = e.cluster;
            return 0;
        }
    }
    return -1;
}

int fat_stat(fat_t *fs, const char *path, uint32_t *size, uint32_t *cluster)
{
    const uint8_t *p = (const uint8_t *)path;
    int r;

    while (*p && *p < 0x80u) p++;
    fs->exact = *p != 0;
    r = stat_walk(fs, path, size, cluster);
    fs->exact = 0;
    return r;
}

int fat_read(fat_t *fs, uint32_t first, uint32_t size, uint32_t offset, void *buf, uint32_t len)
{
    return fat_read_h(fs, first, size, offset, buf, len, 0);
}

#define HINT_BACK (8u * FAT_SECTOR)

int fat_read_h(fat_t *fs, uint32_t first, uint32_t size, uint32_t offset, void *buf, uint32_t len, fat_hint *h)
{
    uint32_t clus = first;
    uint32_t csize = (uint32_t)fs->spc * FAT_SECTOR;
    uint8_t *out = buf;
    uint32_t done = 0;
    uint32_t idx = 0, want;

    if (!len) return 0;
    if (first < 2) return -1;
    if (offset >= size) return 0;                    /* at or past the end: nothing, not garbage */
    if (len > size - offset) len = size - offset;    /* the cluster chain has slack; never cross it */

    /* skip whole clusters up to the offset - from the hint when it is at or before the target */
    want = offset / csize;
    if (h && h->clus >= 2 && h->idx <= want) {
        clus = h->clus;
        idx = h->idx;
    }
    while (idx < want) {
        int nc = next_cluster(fs, clus);
        if (nc < 0) return -1;
        clus = (uint32_t)nc;
        idx++;
    }
    offset -= want * csize;
    if (h) {
        h->clus = clus;
        h->idx = idx;
    }

    while (done < len) {
        uint32_t lba = clus_lba(fs, clus) + offset / FAT_SECTOR;
        uint32_t at = offset % FAT_SECTOR;
        uint32_t n = FAT_SECTOR - at;
        uint8_t sec[FAT_SECTOR];

        if (fat_multi_ok && at == 0 && len - done >= 2u * FAT_SECTOR) {
            /* aligned and 2+ sectors still wanted: as many as the cluster has left, one transfer */
            uint32_t k = (len - done) / FAT_SECTOR, left = (csize - offset) / FAT_SECTOR;
            if (k > left) k = left;
            if (k > 16u) k = 16u;
            if (fs->med->read(fs->med->ctx, fs->base_lba + lba, k, out + done) == 0) {
                done += k * FAT_SECTOR;
                offset += k * FAT_SECTOR;
                goto next_clus;
            }
            fat_multi_ok = 0;                        /* the medium would not: one sector at a time from here on */
        }
        if (n > len - done) n = len - done;
        if (sector(fs, lba, sec)) return done ? (int)done : -1;
        memcpy(out + done, sec + at, n);
        done += n;
        offset += n;
next_clus:
        if (offset >= csize) {
            offset = 0;
            if (done >= len) break;
            {
                int nc = next_cluster(fs, clus);
                if (nc < 0) break;                    /* end of chain = short read */
                clus = (uint32_t)nc;
                idx++;
                if (h && len - done >= HINT_BACK) {   /* only a cluster that starts well before this call's end: */
                    h->clus = clus;                   /* the next window begins up to ~2 KB behind it */
                    h->idx = idx;
                }
            }
        }
    }
    return (int)done;
}
#endif /* FAT_RO_C_INCLUDED */
