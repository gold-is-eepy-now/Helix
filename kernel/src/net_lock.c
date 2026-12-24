/* net_lock.c — see net_lock.h. */
#include "net_lock.h"

#include <stdbool.h>
#include <stddef.h>

#include "irqlock.h"
#include "thread.h"

static thread_t *g_owner;
static uint32_t g_depth;
static volatile uint32_t g_contended;

void net_lock(void) {
    thread_t *me = thread_current();
    bool counted = false;
    for (;;) {
        unsigned long f = irqlock_save();
        if (g_owner == NULL || (g_owner == me && me != NULL)) {
            g_owner = me;
            g_depth++;
            irqlock_restore(f);
            return;
        }
        irqlock_restore(f);
        if (!counted) {
            g_contended++;
            counted = true;
        }
        thread_yield();
    }
}

void net_unlock(void) {
    unsigned long f = irqlock_save();
    if (g_depth > 0 && --g_depth == 0) g_owner = NULL;
    irqlock_restore(f);
}

uint32_t net_lock_contended(void) { return g_contended; }
