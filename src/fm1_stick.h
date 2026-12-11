/* SPDX-License-Identifier: MIT */
/* fm1_stick.h - mount the stick in the FM-1's USB port: msc.c and fat_ro.c over felucca-bsp's USB host.
 *
 * Needs the patched platform (patches/) and, in fm1.toml, usb_host = true and usb_host_msc = true.
 * Everything here is MAIN LOOP only: the reads are synchronous. */
#ifndef FM1_STICK_H
#define FM1_STICK_H

#include <stdint.h>

#include "fat_ro.h"
#include "msc.h"

enum {
    FM1_STICK_OK = 0,
    FM1_STICK_NONE = 1,         /* nothing enumerated (yet) */
    FM1_STICK_UNUSABLE = 2      /* a device that does not answer as a stick, or not 512-byte sectors */
};                              /* a negative value: FAT_ERR_* (fat_ro.h), the stick has no FAT16/FAT32 volume */

typedef struct {
    msc_t msc;
    msc_xport xport;
    fat_medium medium;
    fat_t fat;                  /* after FM1_STICK_OK: pass &fat to the fat_* calls */
    uint8_t ep_in, ep_out;
} fm1_stick;

/* 1 while the stick is there. Once it reads 0, forget what you mounted. */
int fm1_stick_present(void);

/* Probe and mount. Blocks while it reads, so rate-limit retries after a failure. */
int fm1_stick_mount(fm1_stick *s);

#endif
