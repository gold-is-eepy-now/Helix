/* conctest.c: /bin/conctest — ring-3 processes running concurrently.
 *
 * Starts /bin/conchild twice (two live processes at once), passes each one a channel handle, and
 * does a real rendezvous with each across processes: the parent receives while the child is still
 * asleep, then sends while the child waits. Also checks that waiting reaps a process, that a
 * handle without the DUPLICATE right cannot be passed on, and that a child cannot get more rights
 * than its parent passed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libhelix.h"

static int g_failed;

static void check(int ok, const char *label)
{
    printf("  %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

#define ALL_RIGHTS (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE | HELIX_RIGHT_DUPLICATE)

int main(void)
{
    printf("concurrent processes (ring 3)\n");
    const char *argv_a[] = { "/bin/conchild", "A", NULL };
    const char *argv_b[] = { "/bin/conchild", "B", NULL };

    handle_t ch_a = helix_channel_create();
    handle_t ch_b = helix_channel_create();
    check(ch_a != 0 && ch_b != 0 && ch_a != (handle_t)-1 && ch_b != (handle_t)-1, "create two channels");

    int64_t pid_a = helix_spawn_async("/bin/conchild", argv_a, NULL, ch_a, ALL_RIGHTS);
    int64_t pid_b = helix_spawn_async("/bin/conchild", argv_b, NULL, ch_b, ALL_RIGHTS);
    check(pid_a > 0 && pid_b > 0 && pid_a != pid_b, "spawn two children with distinct pids");

    uint64_t va = 0, vb = 0;
    /* Both children are still asleep, so these block and the children run. */
    check(helix_channel_recv(ch_a, &va, 2000) == 0 && va == 0x1234u, "receive from child A across processes");
    check(helix_channel_recv(ch_b, &vb, 2000) == 0 && vb == 0x1234u, "receive from child B across processes");
    check(helix_channel_send(ch_a, 0x5678u, 2000) == 0, "send to child A across processes");
    check(helix_channel_send(ch_b, 0x5678u, 2000) == 0, "send to child B across processes");

    check(helix_wait(pid_a) == 0, "child A exits 0, so it got the value the parent sent");
    check(helix_wait(pid_b) == 0, "child B exits 0, so it got the value the parent sent");
    check(helix_wait(pid_a) == -1, "a process that was waited for cannot be waited for again");
    check(helix_wait(99999) == -1, "waiting for an unknown pid fails");

    /* Capabilities across spawn. */
    handle_t no_dup = helix_handle_duplicate(ch_a, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE);
    check(no_dup != 0 && no_dup != (handle_t)-1, "duplicate a handle without the DUPLICATE right");
    check(helix_spawn_async("/bin/conchild", argv_a, NULL, no_dup, HELIX_RIGHT_READ) == -1,
          "a handle without DUPLICATE cannot be passed to a child");
    handle_t ro = helix_handle_duplicate(ch_a, HELIX_RIGHT_READ | HELIX_RIGHT_DUPLICATE);
    check(ro != 0 && ro != (handle_t)-1, "duplicate a read-only handle that can be passed on");
    check(helix_spawn_async("/bin/conchild", argv_a, NULL, ro, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE) == -1,
          "a child cannot be given more rights than the parent holds");
    check(helix_spawn_async("/bin/does-not-exist", argv_a, NULL, 0, 0) == -1, "spawning a missing program fails");

    printf("conctest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
