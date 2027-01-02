/* authority.h — per-process authority mask for ring-3 system calls.
 *
 * ADAPTED FROM: OpenBSD pledge(2)
 *   original files: sys/kern/kern_pledge.c (sys_pledge) and sys/sys/pledge.h
 *   copyright:      (c) 2015 Nicholas Marriott <nicm@openbsd.org>
 *                   (c) 2015 Theo de Raadt <deraadt@openbsd.org>
 *   licence:        ISC (full text in third-party/NOTICE)
 *
 * What is taken from the original: the idea of one bit per class of ambient authority held in
 * the process, inherited by children, and the "only permit reductions" rule: a request is
 * refused when (requested | current) != current. The bit names follow pledge's (RPATH, WPATH,
 * CPATH, INET, PROC).
 *
 * What is Helix glue, written for this tree (not from OpenBSD): the bit set, the dispatcher
 * table in syscall.c, the denial counter, and SYS_PLEDGE. Helix has no promise strings and no
 * kill-on-violation; a denied call just returns -1.
 *
 * This is the interim answer to docs/37-syscall-audit.md. The long-term model is handle-based
 * capabilities; this mask only stops ambient calls from being ambient. */
#ifndef HELIX_AUTHORITY_H
#define HELIX_AUTHORITY_H

#include <stdbool.h>
#include <stdint.h>

#define AUTH_RPATH  0x01ULL   /* open for read, stat, listdir */
#define AUTH_WPATH  0x02ULL   /* open for write/create/truncate, truncate */
#define AUTH_CPATH  0x04ULL   /* mkdir, unlink, rmdir */
#define AUTH_INET   0x08ULL   /* net_ping, net_resolve, socket */
#define AUTH_INPUT  0x10ULL   /* read_input: the console keyboard */
#define AUTH_PROC   0x20ULL   /* spawn, execve, wait */
#define AUTH_INFO   0x40ULL   /* object_count */
#define AUTH_SVCREG 0x80ULL   /* service_register, service_unregister (docs/43) */
#define AUTH_SVCUSE 0x100ULL  /* service_lookup */
#define AUTH_ALL    0x1ffULL

/* A process holds `have`; does it hold every bit of `need`? */
static inline bool authority_allows(uint64_t have, uint64_t need) {
    return (have & need) == need;
}

/* The pledge rule. `want` is the mask the caller asks to keep. Returns false (and changes
 * nothing) if it asks for anything it does not hold now. */
static inline bool authority_narrow(uint64_t have, uint64_t want, uint64_t *out) {
    if ((want | have) != have) return false;     /* only permit reductions (kern_pledge.c) */
    *out = want;
    return true;
}

/* Denials since boot; tests read it because a denied call and a call that finds nothing both
 * return -1 and cannot be told apart from ring 3. */
void authority_note_denial(void);
uint64_t authority_denials(void);

#endif
