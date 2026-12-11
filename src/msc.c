/* SPDX-License-Identifier: MIT */
#ifndef MSC_C_INCLUDED
#define MSC_C_INCLUDED
/* msc.c - USB MSC Bulk-Only Transport over a caller-supplied transport.
 * See msc.h. No allocation, no globals, no libc beyond memcpy.
 */
#include "msc.h"

#include "stick_libc.h"

#define CBW_SIG 0x43425355u      /* 'USBC' little-endian */
#define CSW_SIG 0x53425355u      /* 'USBS' */
#define CBW_FLAG_IN 0x80u

/* SCSI opcodes we use */
#define SC_TEST_UNIT_READY 0x00
#define SC_REQUEST_SENSE   0x03
#define SC_INQUIRY         0x12
#define SC_READ_CAPACITY10 0x25
#define SC_READ10          0x28

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Run one command, handling CBW, the optional IN data phase, the CSW, and the
 * spec's reset-recovery on failure. `len` is the expected IN data length. */
static int run_in(msc_t *m, const uint8_t *cdb, uint8_t cdb_len, void *buf, uint32_t len, int *residue)
{
    const msc_xport *x = m->x;
    uint8_t cbw[MSC_CBW_LEN];
    uint8_t csw[MSC_CSW_LEN];

    for (int attempt = 0; attempt < 2; attempt++) {
        uint32_t tag = ++m->tag;

        memset(cbw, 0, sizeof cbw);
        put32(cbw + 0, CBW_SIG);
        put32(cbw + 4, tag);
        put32(cbw + 8, len);
        cbw[12] = (len || cdb[0] == SC_INQUIRY || cdb[0] == SC_READ_CAPACITY10 ||
                   cdb[0] == SC_READ10 || cdb[0] == SC_REQUEST_SENSE) ? CBW_FLAG_IN : 0;
        cbw[13] = m->lun;
        cbw[14] = cdb_len;
        memcpy(cbw + 15, cdb, cdb_len);

        if (x->bulk_out(x->ctx, cbw, sizeof cbw) != 0) {
            if (attempt == 0 && x->reset_recovery) { x->reset_recovery(x->ctx); m->recovered++; continue; }
            m->failed++;
            return -1;
        }

        uint32_t got = 0;
        if (len && buf) {
            if (x->bulk_in(x->ctx, buf, len, &got) != 0) {
                if (attempt == 0 && x->reset_recovery) { x->reset_recovery(x->ctx); m->recovered++; continue; }
                m->failed++;
                return -1;
            }
        }

        uint32_t cswn = 0;
        if (x->bulk_in(x->ctx, csw, MSC_CSW_LEN, &cswn) != 0 || cswn != MSC_CSW_LEN ||
            get32(csw) != CSW_SIG || get32(csw + 4) != tag) {
            /* A CSW that never arrives, or arrives for another tag: the transfer is
             * finished, so the spec says reset-recover once before giving up. */
            if (attempt == 0 && x->reset_recovery) { x->reset_recovery(x->ctx); m->recovered++; continue; }
            m->failed++;
            return -1;
        }

        uint8_t status = csw[12];
        if (status != MSC_OK) {
            m->failed++;
            return -1;
        }
        if (residue) *residue = (int)get32(csw + 8);
        m->ok++;
        return 0;
    }
    m->failed++;
    return -1;
}

int msc_command_in(msc_t *m, const uint8_t *cdb, uint8_t cdb_len, void *buf, uint32_t len)
{
    return run_in(m, cdb, cdb_len, buf, len, 0);
}

int msc_inquiry(msc_t *m, uint8_t out[36])
{
    uint8_t cdb[6] = { SC_INQUIRY, 0, 0, 0, (uint8_t)36, 0 };
    return run_in(m, cdb, sizeof cdb, out, 36, 0);
}

int msc_probe(msc_t *m, const msc_xport *x, uint8_t lun)
{
    uint8_t tur[6] = { SC_TEST_UNIT_READY, 0, 0, 0, 0, 0 };
    uint8_t cap[8];

    m->x = x;
    m->lun = lun;
    m->tag = 0;
    m->block_size = MSC_BLOCK;
    m->blocks = 0;
    m->ok = m->failed = m->recovered = 0;

    if (run_in(m, tur, sizeof tur, 0, 0, 0) != 0) {
        /* A stick still booting answers the first TUR with a failure; one retry is
         * the documented behaviour of real hardware. */
        if (run_in(m, tur, sizeof tur, 0, 0, 0) != 0) return -1;
    }

    uint8_t cdb[10] = { SC_READ_CAPACITY10, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (run_in(m, cdb, sizeof cdb, cap, 8, 0) != 0) return -1;

    uint32_t last = ((uint32_t)cap[0] << 24) | ((uint32_t)cap[1] << 16) | ((uint32_t)cap[2] << 8) | cap[3];
    uint32_t bsize = ((uint32_t)cap[4] << 24) | ((uint32_t)cap[5] << 16) | ((uint32_t)cap[6] << 8) | cap[7];
    if (bsize < 512u || bsize > 4096u || (bsize & (bsize - 1u)) != 0) return -1;   /* power of two, sane */

    m->block_size = bsize;
    m->blocks = last + 1u;      /* READ CAPACITY returns the last addressable LBA */
    return m->blocks ? 0 : -1;
}

int msc_read(msc_t *m, uint32_t lba, uint16_t count, void *buf)
{
    uint8_t cdb[10];

    if (!count) return 0;
    if (m->blocks && lba + count > m->blocks) return -1;

    cdb[0] = SC_READ10;
    cdb[1] = 0;
    cdb[2] = (uint8_t)((lba >> 24) & 0xFF);
    cdb[3] = (uint8_t)((lba >> 16) & 0xFF);
    cdb[4] = (uint8_t)((lba >> 8) & 0xFF);
    cdb[5] = (uint8_t)(lba & 0xFF);
    cdb[6] = 0;
    cdb[7] = (uint8_t)((count >> 8) & 0xFF);
    cdb[8] = (uint8_t)(count & 0xFF);
    cdb[9] = 0;

    return run_in(m, cdb, sizeof cdb, buf, (uint32_t)count * m->block_size, 0);
}
#endif /* MSC_C_INCLUDED */
