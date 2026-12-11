/* SPDX-License-Identifier: MIT */
/* fm1_stick.c - see fm1_stick.h. */
#include "fm1_stick.h"
#include "stick_libc.h"

/* felucca-bsp's USB host (chip/fm1_usb.h, from patches/felucca-bsp.patch). 0 is success. */
extern int msc_host_connected(void);
extern uint8_t msc_host_ep_in(void);
extern uint8_t msc_host_ep_out(void);
extern int msc_host_bulk_in(uint8_t ep, void *buf, uint16_t len, uint16_t *got);
extern int msc_host_bulk_out(uint8_t ep, const void *buf, uint16_t len, uint16_t *got);
extern int msc_host_reset(void);

#define MAX_SECTORS 16u         /* one READ(10): what fat_ro asks for at most */

static int bus_out(void *ctx, const void *buf, uint32_t len)
{
    fm1_stick *s = ctx;
    uint16_t got = 0;
    if (len > 0xFFFFu) return -1;
    return msc_host_bulk_out(s->ep_out, buf, (uint16_t)len, &got) == 0 && got == len ? 0 : -1;
}

/* A short packet is the stick breaking the protocol: a transport error, never data. */
static int bus_in(void *ctx, void *buf, uint32_t len, uint32_t *got)
{
    fm1_stick *s = ctx;
    uint16_t n = 0;
    int r;
    if (len > 0xFFFFu) return -1;
    r = msc_host_bulk_in(s->ep_in, buf, (uint16_t)len, &n);
    *got = n;
    return r == 0 && n == len ? 0 : -1;
}

static void bus_reset(void *ctx) { (void)ctx; msc_host_reset(); }
static int bus_max_lun(void *ctx) { (void)ctx; return 0; }

static int medium_read(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
    fm1_stick *s = ctx;
    if (count > MAX_SECTORS) return -1;
    return msc_read(&s->msc, lba, (uint16_t)count, buf);
}

int fm1_stick_present(void)
{
    return msc_host_connected();
}

int fm1_stick_mount(fm1_stick *s)
{
    memset(s, 0, sizeof *s);
    if (!msc_host_connected()) return FM1_STICK_NONE;
    s->ep_in = msc_host_ep_in();
    s->ep_out = msc_host_ep_out();
    if (!s->ep_in || !s->ep_out) return FM1_STICK_UNUSABLE;
    s->xport.ctx = s;
    s->xport.bulk_out = bus_out;
    s->xport.bulk_in = bus_in;
    s->xport.clear_halt = bus_reset;
    s->xport.reset_recovery = bus_reset;
    s->xport.get_max_lun = bus_max_lun;
    if (msc_probe(&s->msc, &s->xport, 0) != 0 || s->msc.block_size != FAT_SECTOR)
        return FM1_STICK_UNUSABLE;
    s->medium.ctx = s;
    s->medium.read = medium_read;
    return fat_mount(&s->fat, &s->medium);
}
