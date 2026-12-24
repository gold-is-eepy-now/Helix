/* preempttest.c: /bin/preempttest — does the timer take the CPU from a ring-3 process that never
 * blocks? (docs/28-processes.md, "Preemption".)
 *
 * Run with no argument it starts a copy of itself as "spin", which burns CPU for 600 ms of uptime
 * without a single blocking call, then sleeps 50 ms and measures how long the sleep really took.
 * If processes are only cooperative the spinner keeps the CPU until it exits, so the sleep takes
 * about 600 ms; with preemption the sleeper is woken on time. The limit is 300 ms. Exit status 0
 * on success, else the number of the first check that failed. */
#include <stdint.h>
#include <string.h>

#include "libhelix.h"

#define SPIN_MS   600u
#define LIMIT_MS  300u

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "spin") == 0) {
        uint64_t t0 = helix_uptime_ms();
        while (helix_uptime_ms() - t0 < SPIN_MS) {
            /* A stretch of pure ring-3 work between the (rare) clock reads. */
            for (volatile uint32_t i = 0; i < 200000u; i++) { }
        }
        return 0;
    }

    const char *cargv[] = { "/bin/preempttest", "spin", NULL };
    int64_t pid = helix_spawn_async("/bin/preempttest", cargv, NULL, 0, 0);
    if (pid <= 0) return 1;

    uint64_t t0 = helix_uptime_ms();
    helix_sleep_ms(50);
    uint64_t elapsed = helix_uptime_ms() - t0;

    int64_t st = helix_wait(pid);
    if (st != 0) return 2;                       /* the spinner must still finish normally */
    if (elapsed >= LIMIT_MS) return 3;           /* the sleeper was starved */
    return 0;
}
