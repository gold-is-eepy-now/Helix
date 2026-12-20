/* faultprog.c: /bin/faultprog — crashes on purpose, in the way named by argv[1].
 *
 * Used by the kernel shell's `faulttest` (docs/28-processes.md, "Ring-3 faults"): the kernel must
 * end only this process, leave every other process and the kernel itself running, and free what
 * the process held. "ok" exits normally and "survive" runs for a while without faulting, to prove
 * a healthy neighbour is unaffected. Each fault uses inline assembly so the compiler cannot treat
 * the undefined behaviour as an excuse to remove it. */
#include <stdint.h>
#include <string.h>

#include "libhelix.h"

/* The recursion is the point of this function. */
#pragma GCC diagnostic ignored "-Winfinite-recursion"

/* Not inlinable and not a tail call, so every level really uses stack. */
static int __attribute__((noinline)) recurse(int depth)
{
    volatile char pad[512];
    pad[0] = (char)depth;
    pad[511] = (char)(depth >> 8);
    return recurse(depth + 1) + pad[0] + pad[511];
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "ok";

    if (strcmp(mode, "null") == 0) {
        *(volatile int *)0 = 1;                        /* #PF: nothing is mapped at 0 */
    } else if (strcmp(mode, "kernelread") == 0) {
        return *(volatile int *)0xFFFFFFFF80000000ULL; /* #PF: kernel half, user mode */
    } else if (strcmp(mode, "ud2") == 0) {
        __asm__ volatile("ud2");                       /* #UD */
    } else if (strcmp(mode, "hlt") == 0) {
        __asm__ volatile("hlt");                       /* #GP: privileged */
    } else if (strcmp(mode, "io") == 0) {
        __asm__ volatile("outb %%al, %%dx" : : "a"(0), "d"(0x80));   /* #GP: no port I/O in ring 3 */
    } else if (strcmp(mode, "div0") == 0) {
        __asm__ volatile("xor %%edx, %%edx; mov $1, %%eax; xor %%ecx, %%ecx; idiv %%ecx"
                         : : : "eax", "edx", "ecx");   /* #DE */
    } else if (strcmp(mode, "stack") == 0) {
        return recurse(0);                             /* #PF: runs off the bottom of the stack */
    } else if (strcmp(mode, "survive") == 0) {
        uint64_t t0 = helix_uptime_ms();
        volatile uint64_t sum = 0;
        while (helix_uptime_ms() - t0 < 400) {
            for (int i = 0; i < 2000; i++) sum += (uint64_t)i;
            helix_sleep_ms(10);
        }
        return sum != 0 ? 0 : 1;
    }
    return 0;   /* "ok" */
}
