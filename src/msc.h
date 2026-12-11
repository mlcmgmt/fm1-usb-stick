/* SPDX-License-Identifier: MIT */
/* msc.h - USB Mass Storage Class, Bulk-Only Transport: the protocol half.
 *
 * Deliberately transport-agnostic. It never touches a USB register: the caller
 * supplies bulk IN/OUT primitives (felucca-bsp's host endpoints on the device, a
 * fake stick in the host tests). That is what makes the whole storage stack
 * testable without an FM-1.
 *
 * Scope for v1: read-only. READ(10), READ CAPACITY(10), INQUIRY, TEST UNIT READY,
 * REQUEST SENSE. No WRITE, no MULTIPLE LUN, no scattered pages.
 *
 * Wire formats (USB MSC BOT 1.0):
 *   CBW 31 bytes: 'USBC' tag(4) data_len(4) flags(1) lun(1) cb_len(1) cb[16]
 *   CSW 13 bytes: 'USBS' tag(4) residue(4) status(1)
 * All multi-byte fields little-endian.
 */
#ifndef MSC_H
#define MSC_H

#include <stdint.h>

#define MSC_CBW_LEN 31
#define MSC_CSW_LEN 13
#define MSC_BLOCK   512u

/* CSW status */
enum { MSC_OK = 0, MSC_FAILED = 1, MSC_PHASE = 2 };

typedef struct {
    void *ctx;
    /* Send one bulk OUT packet (CBW, or the data phase of a write). 0 on success. */
    int (*bulk_out)(void *ctx, const void *buf, uint32_t len);
    /* Receive up to `len` bytes; *got = bytes actually received. 0 on success.
     * A short packet ends the transfer. Negative = transport error (stall/timeout). */
    int (*bulk_in)(void *ctx, void *buf, uint32_t len, uint32_t *got);
    /* CLEAR_FEATURE(ENDPOINT_HALT) on the bulk endpoints. */
    void (*clear_halt)(void *ctx);
    /* BOT "Reset Recovery": BULK-ONLY MASS STORAGE RESET, then clear both halts.
     * The spec requires two of these before a failed transfer is retried. */
    void (*reset_recovery)(void *ctx);
    /* GET_MAX_LUN is a class request on the control pipe; 0 LUN when absent. */
    int (*get_max_lun)(void *ctx);
} msc_xport;

typedef struct {
    const msc_xport *x;
    uint32_t tag;           /* bumps per command, echoed by the CSW */
    uint8_t  lun;
    uint32_t block_size;    /* from READ CAPACITY, or MSC_BLOCK if unknown */
    uint32_t blocks;
    uint32_t ok, failed, recovered;   /* counters, for the UI and the tests */
} msc_t;

/* Probe: TEST UNIT READY, INQUIRY, READ CAPACITY. Fills block_size/blocks.
 * Returns 0 on success, -1 if the device does not behave like a stick. */
int msc_probe(msc_t *m, const msc_xport *x, uint8_t lun);

/* Read `count` blocks starting at `lba` into buf (count * block_size bytes).
 * Returns 0, or -1 (after one reset-recovery attempt). */
int msc_read(msc_t *m, uint32_t lba, uint16_t count, void *buf);

/* One SCSI command with an IN data phase. cdb_len is 6/10/12/16.
 * Returns 0, or -1 on a failed CSW or a transport error. */
int msc_command_in(msc_t *m, const uint8_t *cdb, uint8_t cdb_len, void *buf, uint32_t len);

/* INQUIRY: 36 bytes of standard inquiry data (vendor/product/revision ASCII). */
int msc_inquiry(msc_t *m, uint8_t out[36]);

#endif /* MSC_H */
