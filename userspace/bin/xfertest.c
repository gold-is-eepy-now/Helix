/* xfertest.c: /bin/xfertest — passing capabilities over a channel at run time (docs/41).
 *
 * Before this, a process could only give a child handles when it started it. Here the parent starts
 * /bin/xferchild with one channel, A, and then sends capabilities down A while both run: a channel
 * with read and write, the same channel with read only, and a shared-memory region. It also checks
 * what must be refused: a handle without DUPLICATE, rights wider than the handle holds, no rights,
 * an unknown handle, and a send with no receiver. */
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

#define RW   (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE)
#define ALL  (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE | HELIX_RIGHT_DUPLICATE)

int main(void)
{
    printf("handle transfer over channels (ring 3)\n");
    handle_t a = helix_channel_create();   /* parent <-> child control */
    handle_t b = helix_channel_create();   /* the capability that gets passed */
    const char *argv[] = { "/bin/xferchild", NULL };
    int64_t pid = helix_spawn_async("/bin/xferchild", argv, NULL, a, ALL);
    check(a != 0 && b != 0 && pid > 0, "start the child with one channel");

    /* 1. Pass B with read and write; the child sends on it and the parent receives. */
    uint64_t v = 0;
    check(helix_channel_send_handle(a, 1, 3000, b, RW) == 0, "send a word and a read-write channel handle");
    check(helix_channel_recv(b, &v, 3000) == 0 && v == 0x5EED, "the child used the handle it was sent");

    /* 2. Pass B read-only; a send through it must be refused in the child. */
    check(helix_channel_send_handle(a, 2, 3000, b, HELIX_RIGHT_READ) == 0, "send the same channel read-only");
    check(helix_channel_recv(a, &v, 3000) == 0 && v == 0xAA, "the child could not write through the read-only handle");

    /* 3. A message that carries a handle, received with the plain call: the handle is dropped. */
    check(helix_channel_send_handle(a, 3, 3000, b, RW) == 0, "send a handle to a receiver that does not ask for one");
    check(helix_channel_recv(a, &v, 3000) == 0 && v == 0xBB, "the plain receive got the word");

    /* 4. Pass a shared-memory region: the child maps it, reads what we wrote, writes back. */
    handle_t shm = helix_shm_create(1);
    volatile uint64_t *mem = (volatile uint64_t *)HELIX_DEVICE_WINDOW_BASE;
    check(shm != 0 && shm != (handle_t)-1 && helix_device_map(shm, (void *)mem, 1, 1) == 0, "make and map a shared region");
    mem[0] = 0xFEEDFACE12345678ULL;
    mem[1] = 0;
    check(helix_channel_send_handle(a, 4, 3000, shm, RW) == 0, "send the shared-memory handle");
    check(helix_channel_recv(a, &v, 3000) == 0 && v == 0xCC, "the child mapped it and saw our data");
    check(mem[1] == 0xC0DE, "we see what the child wrote into the shared region");

    /* Refusals. */
    handle_t nodup = helix_handle_duplicate(b, RW);
    check(nodup != 0 && nodup != (handle_t)-1 && helix_channel_send_handle(a, 7, 50, nodup, HELIX_RIGHT_READ) == -1,
          "a handle without DUPLICATE cannot be sent");
    handle_t ro = helix_handle_duplicate(b, HELIX_RIGHT_READ | HELIX_RIGHT_DUPLICATE);
    check(ro != 0 && ro != (handle_t)-1 && helix_channel_send_handle(a, 7, 50, ro, RW) == -1,
          "rights wider than the handle holds are refused");
    check(helix_channel_send_handle(a, 7, 50, b, 0) == -1, "an empty rights set is refused");
    check(helix_channel_send_handle(a, 7, 50, b, 0xFFFFFFFFu) == -1, "rights with unknown bits are refused");
    check(helix_channel_send_handle(a, 7, 50, 12345, RW) == -1, "an unknown handle is refused");
    check(helix_channel_send_handle(12345, 7, 50, b, RW) == -1, "an unknown channel is refused");
    handle_t rd_only_chan = helix_handle_duplicate(a, HELIX_RIGHT_READ);
    check(rd_only_chan != 0 && rd_only_chan != (handle_t)-1 && helix_channel_send_handle(rd_only_chan, 7, 50, b, RW) == -1,
          "sending needs WRITE on the channel");
    handle_t lonely = helix_channel_create();
    check(helix_channel_send_handle(lonely, 7, 50, b, RW) == -1, "a send with no receiver times out");
    check(helix_channel_send(b, 1, 20) == -1, "the sender's own handle still works after the failures (no receiver, so it times out cleanly)");
    uint32_t got = 99;
    check(helix_channel_recv_handle(lonely, &v, 20, &got) == -1, "a receive with nothing to receive times out");

    check(helix_channel_send(a, 99, 3000) == 0, "tell the child to quit");
    check(helix_wait(pid) == 0, "the child exits 0, so every step on its side went as expected");

    printf("xfertest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
