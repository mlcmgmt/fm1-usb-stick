/* SPDX-License-Identifier: MIT */
/* test_msc.c - the BOT/SCSI layer alone, against the shared fake stick.
 * See test_stick.c for the same fake driving the filesystem too.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fake_stick.h"
#include "msc.h"

#define NSEC 64u
#define SEC  512u

static uint8_t image[NSEC * SEC];

int main(void)
{
    fake_stick f;
    msc_t m;
    msc_xport x;

    memset(image, 0, sizeof image);
    image[510] = 0x55; image[511] = 0xAA;
    for (uint32_t s = 1; s < NSEC; s++)
        for (uint32_t i = 0; i < SEC; i++)
            image[s * SEC + i] = (uint8_t)(s + i);

    fake_stick_init(&f, image, NSEC);
    fake_stick_xport(&x, &f);

    /* 1. probe: TUR, INQUIRY, READ CAPACITY */
    assert(msc_probe(&m, &x, 0) == 0);
    assert(m.block_size == SEC);
    assert(m.blocks == NSEC);

    /* 2. INQUIRY carries a product string */
    uint8_t inq[36];
    assert(msc_inquiry(&m, inq) == 0);
    assert(memcmp(inq + 16, "TEST STICK ", 11) == 0);

    /* 3. sector 0: the MBR signature where a partition scan looks */
    uint8_t sec0[SEC];
    assert(msc_read(&m, 0, 1, sec0) == 0);
    assert(sec0[510] == 0x55 && sec0[511] == 0xAA);

    /* 4. multi-sector read matches the medium exactly */
    uint8_t three[SEC * 3];
    assert(msc_read(&m, 5, 3, three) == 0);
    assert(memcmp(three, image + 5 * SEC, sizeof three) == 0);

    /* 5. past the end is refused before it reaches the wire */
    assert(msc_read(&m, NSEC - 1, 2, sec0) == -1);

    /* 6. one transport stall is survived by reset recovery, and counted */
    uint32_t before = m.recovered;
    uint32_t resets = f.resets;
    f.fail_next_in = 1;
    assert(msc_read(&m, 7, 1, sec0) == 0);
    assert(m.recovered == before + 1);
    assert(f.resets == resets + 1);
    assert(memcmp(sec0, image + 7 * SEC, SEC) == 0);

    /* 7. a failed CSW status is a failure, not silent corruption */
    uint8_t cdb_ok[10]   = { 0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0 };   /* lba 0 */
    uint8_t cdb_past[10] = { 0x28, 0, 0, 0, 1, 0, 0, 0, 1, 0 };   /* lba 0x100, past the end */
    assert(msc_command_in(&m, cdb_ok, 10, sec0, SEC) == 0);
    assert(msc_command_in(&m, cdb_past, 10, sec0, SEC) == -1);

    printf("msc: probe/inquiry/read/multi-sector/bounds/stall-recovery/csw-status: OK\n");
    printf("     blocks=%u block_size=%u ok=%u failed=%u recovered=%u commands=%u\n",
           m.blocks, m.block_size, m.ok, m.failed, m.recovered, f.commands);
    return 0;
}
