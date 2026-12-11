/* SPDX-License-Identifier: MIT */
/* fake_stick.h - a model of a USB stick on the wire, for host tests.
 *
 * Implements Bulk-Only Transport (CBW -> data -> CSW) and the SCSI commands a
 * read-only host needs, backed by any byte buffer. Shared by test_msc.c (protocol) and
 * test_stick.c (protocol + filesystem together), so both test the production code
 * against the same model - the approach felucca-bsp uses for its own host tests.
 */
#ifndef FAKE_STICK_H
#define FAKE_STICK_H

#include <stdint.h>

#include "msc.h"

typedef struct {
    const uint8_t *medium;      /* the "flash": sectors, 512 B each */
    uint32_t sectors;

    /* the current transaction */
    uint32_t tag;
    uint32_t data_len;
    uint8_t  flags;
    uint8_t  cb[16];
    uint8_t  cb_len;
    uint8_t  stage;             /* 0 = data owed, 1 = CSW owed, 2 = idle */
    uint8_t  csw[MSC_CSW_LEN];
    uint8_t  data[8 * 512];
    uint32_t data_n;

    /* fault injection */
    int      fail_next_in;      /* one transport error on the next IN */
    int      fail_next_csw;     /* one failed CSW (SCSI status FAILED) */

    /* content faults, for the FS-detection tests (test_app_stick.c) */
    uint32_t read_cmds;         /* READ(10) commands answered so far */
    uint32_t fail_read_from;    /* READ(10) #n and all later ones answer CSW FAILED (0 = off) */
    int      corrupt_lba0;      /* every READ(10) covering LBA 0 returns garbage,
                                 * a different pattern per read (shifted/short data) */

    /* counters, for assertions */
    uint32_t commands, resets, clear_halts, data_sectors;
} fake_stick;

void fake_stick_init(fake_stick *f, const uint8_t *medium, uint32_t sectors);
/* Fill `x` with the transport callbacks that talk to this stick. */
void fake_stick_xport(msc_xport *x, fake_stick *f);

#endif /* FAKE_STICK_H */
