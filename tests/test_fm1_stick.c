/* SPDX-License-Identifier: MIT */
/* test_fm1_stick.c - fm1_stick.c over a stand-in for the USB host: its msc_host_* calls answered by the fake stick.
 *
 *   ./test_fm1_stick images/f32.img
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "fake_stick.h"
#include "fm1_stick.h"

static fake_stick fake;
static msc_xport wire;
static int plugged;

int msc_host_connected(void) { return plugged; }
uint8_t msc_host_ep_in(void) { return 1; }
uint8_t msc_host_ep_out(void) { return 2; }
int msc_host_bulk_in(uint8_t ep, void *buf, uint16_t len, uint16_t *got)
{
    uint32_t n = 0;
    int r;
    assert(ep == 1);
    r = wire.bulk_in(wire.ctx, buf, len, &n);
    *got = (uint16_t)n;
    return r ? -1 : 0;
}
int msc_host_bulk_out(uint8_t ep, const void *buf, uint16_t len, uint16_t *got)
{
    assert(ep == 2);
    if (wire.bulk_out(wire.ctx, buf, len)) return -1;
    *got = len;
    return 0;
}
int msc_host_reset(void) { wire.reset_recovery(wire.ctx); return 0; }

int main(int argc, char **argv)
{
    static fm1_stick s;
    static uint8_t buf[70000];
    uint32_t size = 0, clus = 0, i;
    FILE *f;
    long n;
    uint8_t *img;

    assert(argc > 1 && (f = fopen(argv[1], "rb")));
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    img = malloc((size_t)n);
    assert(img && fread(img, 1, (size_t)n, f) == (size_t)n);
    fclose(f);
    fake_stick_init(&fake, img, (uint32_t)(n / FAT_SECTOR));
    fake_stick_xport(&wire, &fake);

    assert(fm1_stick_mount(&s) == FM1_STICK_NONE);
    plugged = 1;
    assert(fm1_stick_mount(&s) == FM1_STICK_OK && fm1_stick_present());
    assert(fat_stat(&s.fat, "/TRACKS/Track One 130bpm.wav", &size, &clus) == 0 && size == sizeof buf);
    assert(fat_read(&s.fat, clus, size, 0, buf, size) == (int)size);
    for (i = 0; i < size; i++)
        assert(buf[i] == (uint8_t)((i * 7u + (i >> 8)) & 0xFFu));
    plugged = 0;
    assert(!fm1_stick_present());
    free(img);
    puts("fm1_stick: mount and read through the host calls: OK");
    return 0;
}
