/* socktest.c: /bin/socktest <port> [slots] — ring-3 TCP sockets (docs/47). Helix glue, hand-written.
 * The peer is the small server in tests/shell-test.py on the host (10.0.2.2 from the guest). */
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

#define HOST_IP 0x0A000202u   /* 10.0.2.2 */

static uint8_t g_buf[4096];

/* Read one '\n'-terminated reply into line. */
static int read_line(handle_t s, char *line, int cap)
{
    int n = 0;
    while (n < cap - 1) {
        int64_t r = helix_sock_recv(s, line + n, 1, 10000);
        if (r != 1) break;
        if (line[n++] == '\n') break;
    }
    line[n] = 0;
    return n;
}

static int send_text(handle_t s, const char *t)
{
    return helix_sock_send(s, t, strlen(t), 10000) == (int64_t)strlen(t);
}

/* Fill every connection slot the kernel has, then exit without closing any of them. */
static int slots(uint16_t port)
{
    int n = 0;
    for (int i = 0; i < 20; i++) {
        handle_t s = helix_sock_create();
        if (s == 0) break;
        if (helix_sock_connect(s, HOST_IP, port, 10000) != 0) break;
        n++;
    }
    printf("  open connections before the kernel refused: %d\n", n);
    return n;
}

int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: socktest <port> [slots]\n"); return 2; }
    uint16_t port = (uint16_t)strtoul(argv[1], NULL, 10);
    printf("sockets (ring 3)\n");
    if (argc > 2) return slots(port) == 16 ? 0 : 1;

    char line[64];
    handle_t dead = helix_sock_create();
    check(dead != 0, "create a socket");
    check(helix_sock_send(dead, "x", 1, 100) == -1, "send before connect is refused");
    check(helix_sock_connect(dead, HOST_IP, 0, 100) == -1, "port 0 is refused");
    check(helix_sock_connect(dead, HOST_IP, 9, 10000) == -1, "connect to a closed port fails");
    check(helix_sock_connect(dead, HOST_IP, port, 100) == -1, "a failed socket stays failed");
    helix_handle_close(dead);

    /* Three connections at once, none of them waited for one by one. */
    handle_t s[3];
    int started = 1;
    for (int i = 0; i < 3; i++) {
        s[i] = helix_sock_create();
        int64_t r = helix_sock_connect(s[i], HOST_IP, port, 0);
        started &= r == 0 || r == -2;
    }
    check(started, "start three connects without waiting");
    helix_sock_poll_t p[3];
    int up = 0;
    for (int round = 0; round < 50 && up != 7; round++) {
        for (int i = 0; i < 3; i++) { p[i].handle = s[i]; p[i].events = HELIX_POLL_OUT; p[i].revents = 0; }
        helix_sock_poll(p, 3, 200);
        for (int i = 0; i < 3; i++) if (p[i].revents & HELIX_POLL_OUT) up |= 1 << i;
    }
    check(up == 7, "poll reports all three writable");
    check(helix_sock_recv(s[0], g_buf, sizeof g_buf, 0) == -2, "a receive with no data and no wait says try again");
    uint64_t t0 = helix_uptime_ms();
    check(helix_sock_recv(s[0], g_buf, sizeof g_buf, 300) == -2 && helix_uptime_ms() - t0 >= 300,
          "a timed receive waits its time out");

    /* The server answers connection 2 first and connection 0 last. */
    int sent = send_text(s[0], "order 0\n") && send_text(s[1], "order 1\n") && send_text(s[2], "order 2\n");
    check(sent, "send a request on each");
    char got[4] = { 0 };
    int n = 0;
    for (int round = 0; round < 100 && n < 3; round++) {
        for (int i = 0; i < 3; i++) { p[i].handle = s[i]; p[i].events = got[i] ? 0 : HELIX_POLL_IN; p[i].revents = 0; }
        helix_sock_poll(p, 3, 500);
        for (int i = 0; i < 3; i++) {
            if (!got[i] && (p[i].revents & HELIX_POLL_IN)) {
                char want[16];
                read_line(s[i], line, sizeof line);
                snprintf(want, sizeof want, "reply %d\n", i);
                got[i] = strcmp(line, want) == 0 ? (char)(3 - n) : (char)9;
                n++;
            }
        }
    }
    check(got[2] == 3 && got[1] == 2 && got[0] == 1, "poll delivers the replies in the order they arrive");

    /* Large download, then the peer closes. */
    check(send_text(s[0], "bulk\n"), "ask for a large download");
    uint32_t total = 0, sum = 0;
    int64_t r;
    while ((r = helix_sock_recv(s[0], g_buf, sizeof g_buf, 10000)) > 0) {
        for (int64_t i = 0; i < r; i++) sum = sum * 31 + g_buf[i];
        total += (uint32_t)r;
    }
    uint32_t want = 0;
    for (uint32_t i = 0; i < 262144u; i++) want = want * 31 + (uint8_t)(i * 7 + 3);
    printf("  downloaded %u bytes\n", (unsigned)total);
    check(total == 262144u && sum == want, "every byte arrives in order");
    check(r == 0, "a closed peer reads as 0");
    p[0].handle = s[0]; p[0].events = HELIX_POLL_IN; p[0].revents = 0;
    check(helix_sock_poll(p, 1, 1000) == 1 && (p[0].revents & HELIX_POLL_HUP), "poll reports the hang up");

    /* Upload. */
    check(send_text(s[1], "sink\n"), "announce an upload");
    static uint8_t out[16384];
    uint32_t usum = 0, off = 0;
    int all = 1;
    for (int chunk = 0; chunk < 4; chunk++) {
        for (uint32_t i = 0; i < sizeof out; i++, off++) { out[i] = (uint8_t)(off * 13 + 1); usum = usum * 31 + out[i]; }
        all &= helix_sock_send(s[1], out, sizeof out, 20000) == (int64_t)sizeof out;
    }
    check(all, "send 64 KiB");
    char expect[32];
    snprintf(expect, sizeof expect, "sum %u\n", (unsigned)usum);
    read_line(s[1], line, sizeof line);
    check(strcmp(line, expect) == 0, "the host received the same bytes");

    /* Rights and bad arguments. */
    handle_t ro = helix_handle_duplicate(s[2], HELIX_RIGHT_READ);
    check(ro != 0 && helix_sock_send(ro, "x", 1, 100) == -1, "a read-only handle cannot send");
    handle_t wo = helix_handle_duplicate(s[2], HELIX_RIGHT_WRITE);
    check(wo != 0 && helix_sock_recv(wo, g_buf, 16, 0) == -1, "a write-only handle cannot receive");
    p[0].handle = wo; p[0].events = HELIX_POLL_IN; p[0].revents = 0;
    check(helix_sock_poll(p, 1, 0) == 1 && p[0].revents == HELIX_POLL_ERR, "a write-only handle cannot be polled");
    check(helix_sock_recv(s[2], (void *)0xFFFFFFFF80000000ULL, 16, 0) == -1, "a kernel address is refused for receive");
    check(helix_sock_send(s[2], (const void *)0xFFFFFFFF80000000ULL, 16, 100) == -1, "a kernel address is refused for send");
    handle_t ch = helix_channel_create();
    check(helix_sock_recv(ch, g_buf, 16, 0) == -1, "a channel is not a socket");

    helix_handle_close(ro);
    helix_handle_close(wo);
    for (int i = 0; i < 3; i++) helix_handle_close(s[i]);

    check(helix_pledge(HELIX_AUTH_RPATH) == 0 && helix_sock_create() == 0, "without AUTH_INET no socket can be made");

    printf("socktest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
