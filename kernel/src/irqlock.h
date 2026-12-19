/* irqlock.h — the kernel's one-CPU lock: mask interrupts for a short critical section.
 *
 * Helix runs on a single CPU, so the only things that can interleave with a running kernel
 * path are interrupts, and the timer interrupt can switch to another thread. Masking
 * interrupts therefore makes a section atomic. It is not a spinlock and does not work on SMP.
 *
 * Nesting is safe: irqlock_save returns the old flags and irqlock_restore turns interrupts back
 * on only if they were on at the matching save. Keep sections short, never block or yield
 * inside one, and never call code that might (printing is fine only if it cannot sleep).
 *
 * Shared by the x86_64 and i686 kernels (both are x86, `pushf` is the right width on each). */
#ifndef HELIX_IRQLOCK_H
#define HELIX_IRQLOCK_H

#define IRQLOCK_IF 0x200ul

static inline unsigned long irqlock_save(void) {
    unsigned long flags;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irqlock_restore(unsigned long flags) {
    if (flags & IRQLOCK_IF) {
        __asm__ volatile("sti" : : : "memory");
    }
}

#endif /* HELIX_IRQLOCK_H */
