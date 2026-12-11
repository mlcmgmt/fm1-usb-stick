/* SPDX-License-Identifier: MIT */
/* fake_stick.c - the model behind fake_stick.h. */
#include "fake_stick.h"

#include <string.h>

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

void fake_stick_init(fake_stick *f, const uint8_t *medium, uint32_t sectors)
{
    memset(f, 0, sizeof *f);
    f->medium = medium;
    f->sectors = sectors;
    f->stage = 2;
}

/* The data phase is always owed before the CSW. Getting that order wrong is the
 * mistake a real device punishes with a phase error, so the model derives the order
 * from data_n instead of assuming. */
static void build_csw(fake_stick *f, uint32_t residue, uint8_t status)
{
    put32(f->csw, 0x53425355u);            /* 'USBS' */
    put32(f->csw + 4, f->tag);
    put32(f->csw + 8, residue);
    f->csw[12] = status;
    f->stage = f->data_n ? 0u : 1u;
}

static int st_out(void *ctx, const void *buf, uint32_t len)
{
    fake_stick *f = ctx;
    const uint8_t *p = buf;

    if (len != MSC_CBW_LEN || get32(p) != 0x43425355u) return -1;   /* 'USBC' */

    f->commands++;
    f->tag = get32(p + 4);
    f->data_len = get32(p + 8);
    f->flags = p[12];
    f->cb_len = p[14];
    memcpy(f->cb, p + 15, sizeof f->cb);
    f->stage = 0;
    f->data_n = 0;

    switch (f->cb[0]) {
    case 0x00:                                  /* TEST UNIT READY */
        build_csw(f, 0, f->fail_next_csw ? (f->fail_next_csw = 0, 1) : 0);
        break;

    case 0x12:                                  /* INQUIRY */
        memset(f->data, 0, 36);
        f->data[4] = 31;
        memcpy(f->data + 8, "FM1     ", 8);
        memcpy(f->data + 16, "TEST STICK      ", 16);
        memcpy(f->data + 32, "1.0 ", 4);
        f->data_n = 36;
        build_csw(f, 0, 0);
        break;

    case 0x25:                                  /* READ CAPACITY(10) */
        f->data[0] = (uint8_t)((f->sectors - 1) >> 24); f->data[1] = (uint8_t)((f->sectors - 1) >> 16);
        f->data[2] = (uint8_t)((f->sectors - 1) >> 8);  f->data[3] = (uint8_t)(f->sectors - 1);
        f->data[4] = 0; f->data[5] = 0; f->data[6] = 2; f->data[7] = 0;   /* 512-byte blocks */
        f->data_n = 8;
        build_csw(f, 0, 0);
        break;

    case 0x28: {                                /* READ(10) */
        uint32_t lba = be32(f->cb + 2);
        uint32_t n = ((uint32_t)f->cb[7] << 8) | f->cb[8];
        uint32_t bytes = n * MSC_BLOCK;

        f->read_cmds++;
        if (f->fail_read_from && f->read_cmds >= f->fail_read_from) {
            build_csw(f, 0, 1);                 /* a persistent SCSI failure */
            break;
        }
        if (!n || lba + n > f->sectors || bytes > sizeof f->data || !f->medium) {
            build_csw(f, 0, 1);
            break;
        }
        memcpy(f->data, f->medium + (size_t)lba * MSC_BLOCK, bytes);
        if (f->corrupt_lba0 && lba == 0) {      /* shifted/garbage data for
                                                 * sector 0, different every read */
            uint32_t i;
            uint8_t k = (uint8_t)(0xA5u + f->read_cmds);
            for (i = 0; i < bytes; i++)
                f->data[i] = (uint8_t)(f->data[i] ^ k ^ (uint8_t)i);
        }
        f->data_n = bytes;
        f->data_sectors += n;
        build_csw(f, 0, 0);
        break;
    }

    default:
        build_csw(f, 0, 1);
        break;
    }
    return 0;
}

static int st_in(void *ctx, void *buf, uint32_t len, uint32_t *got)
{
    fake_stick *f = ctx;

    if (f->fail_next_in) { f->fail_next_in = 0; return -1; }

    if (f->stage == 0 && f->data_n) {           /* the data phase comes first */
        uint32_t n = len < f->data_n ? len : f->data_n;
        memcpy(buf, f->data, n);
        *got = n;
        f->data_n = 0;
        f->stage = 1;
        return 0;
    }

    if (f->stage != 1) return -1;               /* nothing owed: a stall, as the wire would do */

    memcpy(buf, f->csw, MSC_CSW_LEN);
    *got = MSC_CSW_LEN;
    f->stage = 2;
    return 0;
}

static void st_clear_halt(void *ctx) { ((fake_stick *)ctx)->clear_halts++; }
static void st_reset(void *ctx)      { ((fake_stick *)ctx)->resets++; }
static int  st_max_lun(void *ctx)    { (void)ctx; return 0; }

void fake_stick_xport(msc_xport *x, fake_stick *f)
{
    x->ctx = f;
    x->bulk_out = st_out;
    x->bulk_in = st_in;
    x->clear_halt = st_clear_halt;
    x->reset_recovery = st_reset;
    x->get_max_lun = st_max_lun;
}
