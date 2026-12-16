/* blksvctest.c: /bin/blksvctest — a client of the ring-3 block service /bin/blksvc. */
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

#define WORDS 64
#define TIMEOUT_MS 3000

static int g_failed;

static void check(int ok, const char *label)
{
    printf("  %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

static int request(handle_t ch, uint64_t op, uint64_t lba, uint64_t *status)
{
    if (helix_channel_send(ch, op << 60 | lba, TIMEOUT_MS) != 0) return -1;
    return (int)helix_channel_recv(ch, status, TIMEOUT_MS);
}

static int read_sector(handle_t ch, uint64_t lba, uint64_t *buf)
{
    uint64_t st = 9;
    if (request(ch, 1, lba, &st) != 0 || st != 0) return -1;
    for (int i = 0; i < WORDS; i++)
        if (helix_channel_recv(ch, &buf[i], TIMEOUT_MS) != 0) return -1;
    return 0;
}

static int write_sector(handle_t ch, uint64_t lba, const uint64_t *buf)
{
    uint64_t st = 9;
    if (request(ch, 2, lba, &st) != 0 || st != 0) return -1;
    for (int i = 0; i < WORDS; i++)
        if (helix_channel_send(ch, buf[i], TIMEOUT_MS) != 0) return -1;
    return helix_channel_recv(ch, &st, TIMEOUT_MS) == 0 && st == 0 ? 0 : -1;
}

int main(void)
{
    printf("ring-3 block service\n");
    handle_t ch = helix_channel_create();
    const char *argv[] = { "/bin/blksvc", NULL };
    int64_t pid = helix_spawn_async("/bin/blksvc", argv, NULL, ch,
                                    HELIX_RIGHT_READ | HELIX_RIGHT_WRITE | HELIX_RIGHT_DUPLICATE);
    check(pid > 0, "start the block service as its own process");

    uint64_t a[WORDS], b[WORDS], got[WORDS], zero[WORDS];
    for (int i = 0; i < WORDS; i++) { a[i] = 0xA000u + i; b[i] = 0xB000u * 3 + i; zero[i] = 0; }

    check(read_sector(ch, 3, got) == 0 && memcmp(got, zero, sizeof zero) == 0,
          "a fresh sector reads back as zeros");
    check(write_sector(ch, 3, a) == 0, "write sector 3");
    check(write_sector(ch, 7, b) == 0, "write sector 7");
    check(read_sector(ch, 3, got) == 0 && memcmp(got, a, sizeof a) == 0, "sector 3 reads back what was written");
    check(read_sector(ch, 7, got) == 0 && memcmp(got, b, sizeof b) == 0, "sector 7 reads back what was written");
    check(read_sector(ch, 4, got) == 0 && memcmp(got, zero, sizeof zero) == 0,
          "a neighbouring sector is untouched");

    uint64_t st = 9;
    check(request(ch, 1, 16, &st) == 0 && st == 1, "a read past the end of the disk is refused");
    st = 9;
    check(request(ch, 2, 1000, &st) == 0 && st == 1, "a write past the end of the disk is refused");
    st = 9;
    check(request(ch, 9, 0, &st) == 0 && st == 1, "an unknown operation is refused");
    check(read_sector(ch, 3, got) == 0 && memcmp(got, a, sizeof a) == 0,
          "the service still works after refusing bad requests");

    st = 9;
    check(request(ch, 3, 0, &st) == 0 && st == 0, "ask the service to quit");
    check(helix_wait(pid) == 0, "the service exits 0");

    printf("blksvctest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
