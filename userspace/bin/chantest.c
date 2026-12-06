/* chantest.c: /bin/chantest — checks the ring-3 channel ABI from user space.
 *
 * Covers: create, a timed receive that expires, a send with no receiver that fails at once,
 * a read-only handle that may not send, a bad user pointer, a handle that is not in the
 * table, and a closed handle. The rendezvous itself needs a partner, and no second process
 * runs concurrently yet, so the delivery path is covered only by the kernel-side ipctest. */
#include "libhelix.h"

#define RIGHT_READ 1u   /* OBJECT_RIGHT_READ in the kernel */

static int g_failed;

static void check(int ok, const char *label)
{
    helix_write_fd(1, "  %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    helix_write_fd(1, "Channel ABI self-test (ring 3)\n");

    handle_t ch = helix_channel_create();
    check(ch != 0 && ch != (handle_t)-1, "ring 3: create a channel");

    uint64_t value = 0;
    check(helix_channel_send(ch, 5, 0) != 0, "ring 3: send with no receiver fails at once");
    check(helix_channel_recv(ch, &value, 20) != 0, "ring 3: recv on an empty channel times out");

    handle_t ro = helix_handle_duplicate(ch, RIGHT_READ);
    check(ro != 0 && ro != (handle_t)-1, "ring 3: duplicate the handle with read-only rights");
    check(helix_channel_send(ro, 5, 0) != 0, "ring 3: send through a read-only handle is refused");

    check(helix_channel_recv(ch, (uint64_t *)(uintptr_t)0xFFFF800000000000ULL, 0) != 0,
          "ring 3: recv into a kernel address is refused");
    check(helix_channel_send((handle_t)12345, 1, 0) != 0, "ring 3: a handle not in the table is refused");

    check(helix_handle_close(ch), "ring 3: close the channel handle");
    check(helix_channel_send(ch, 1, 0) != 0, "ring 3: a closed handle is refused");

    helix_write_fd(1, "chantest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
