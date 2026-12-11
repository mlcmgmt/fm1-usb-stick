/* SPDX-License-Identifier: MIT */
/* stick_libc.h - the few C library calls msc.c and fat_ro.c make.
 *
 * On a PC: the real headers. On the FM-1 (pi32v2) there is no libc to include: felucca-bsp's chip/libc.c has
 * memset / memcpy / memcmp, and the string calls fat_ro.c needs are here. If your app already declares these
 * (its own string.h on the include path), replace this file with that include. */
#ifndef STICK_LIBC_H
#define STICK_LIBC_H

#ifdef __PI32V2__

extern void *memset(void *, int, unsigned);
extern void *memcpy(void *, const void *, unsigned);
extern int memcmp(const void *, const void *, unsigned);

static inline int stick_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static inline int stick_strcasecmp(const char *a, const char *b)
{
    int ca, cb;
    do {
        ca = stick_lower((unsigned char)*a++);
        cb = stick_lower((unsigned char)*b++);
    } while (ca && ca == cb);
    return ca - cb;
}
static inline char *stick_strrchr(const char *s, int c)
{
    const char *r = 0;
    for (; *s; s++)
        if (*s == (char)c) r = s;
    return (char *)(r ? r : (*s == (char)c ? s : 0));
}
#define strcasecmp stick_strcasecmp
#define strrchr stick_strrchr

#else

#include <string.h>
#include <strings.h>        /* strcasecmp */

#endif
#endif
