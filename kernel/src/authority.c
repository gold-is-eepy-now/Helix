/* authority.c — denial counter for authority.h (Helix glue). */
#include "authority.h"
#include "irqlock.h"

static uint64_t g_denials;

void authority_note_denial(void) {
    unsigned long f = irqlock_save();
    g_denials++;
    irqlock_restore(f);
}

uint64_t authority_denials(void) {
    return g_denials;
}
