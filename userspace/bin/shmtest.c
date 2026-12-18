/* shmtest.c: /bin/shmtest — checks user-created shared memory (SYS_SHM_CREATE, docs/33).
 *
 * One process checks size limits, zero-fill, aliasing and rights; then it shares memory with
 * children through spawn and verifies data moves both ways and that a child's rights are limited
 * by what the parent passes. The kernel shell's `shm` command reports live shared pages, so the
 * harness can check the memory is freed afterwards. */
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

static int g_failed;

static void check(int ok, const char *label)
{
    printf("  shmtest %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

#define BAD ((handle_t)-1)

/* `shmtest solo`: create, map, write and close 16 pages without spawning anything. The harness runs
 * it twice and compares the allocator's frame count: spawning a child costs a kernel stack that is
 * not reclaimed yet (docs/28), which would hide a shared-memory leak, so this run has no children. */
static int solo(void)
{
    handle_t h = helix_shm_create(16);
    volatile uint64_t *a = (volatile uint64_t *)HELIX_DEVICE_WINDOW_BASE;
    if (h == BAD || helix_device_map(h, (void *)a, 16, 1) != 0) return 1;
    a[0] = 1;
    a[16 * 512 - 1] = 2;
    int ok = a[0] == 1 && a[16 * 512 - 1] == 2 && helix_handle_close(h);
    printf("shmtest solo: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "solo") == 0) return solo();
    volatile uint64_t *a = (volatile uint64_t *)HELIX_DEVICE_WINDOW_BASE;
    volatile uint64_t *b = (volatile uint64_t *)(HELIX_DEVICE_WINDOW_BASE + 0x100000);

    check(helix_shm_create(0) == BAD, "zero pages is refused");
    check(helix_shm_create(257) == BAD, "more than 256 pages is refused");

    handle_t shm = helix_shm_create(2);
    check(shm != BAD && shm != 0, "create 2 shared pages");
    uint64_t info[2] = {0, 0};
    check(helix_device_info(shm, info) == 0 && info[1] == 8192 && (info[0] & 0xFFF) == 0,
          "the region is 8192 bytes at a page-aligned physical address");
    check(helix_device_map(shm, (void *)a, 2, 1) == 0, "map it writable");
    int zero = 1;
    for (int i = 0; i < 1024; i++) if (a[i] != 0) zero = 0;
    check(zero, "a new region reads as zeros");
    check(helix_device_map(shm, (void *)b, 3, 1) == -1, "mapping more pages than it has is refused");
    check(helix_device_map(shm, (void *)b, 2, 1) == 0, "map the same region at a second address");
    a[7] = 0x0BADCAFE12345678ULL;
    check(b[7] == 0x0BADCAFE12345678ULL, "a write through one mapping shows in the other");

    /* Parent -> child -> parent over shared memory. */
    a[0] = 0x1122334455667788ULL;
    a[512 + 3] = 0xA5A5A5A5DEADBEEFULL;
    const char *argv_rw[] = { "/bin/shmchild", "rw", NULL };
    int64_t pid = helix_spawn_async("/bin/shmchild", argv_rw, NULL, shm, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE);
    check(pid > 0, "spawn a child that inherits the shared memory");
    check(helix_wait(pid) == 0, "the child saw the parent's data in both pages");
    check(a[1] == 0xCAFEF00D00000001ULL && a[512 + 4] == 0x0123456789ABCDEFULL,
          "the parent sees what the child wrote");

    /* The child gets exactly the rights the parent chooses. */
    const char *argv_ro[] = { "/bin/shmchild", "ro", NULL };
    pid = helix_spawn_async("/bin/shmchild", argv_ro, NULL, shm, HELIX_RIGHT_READ);
    check(pid > 0 && helix_wait(pid) == 0, "a READ-only child cannot map writable but can read");
    const char *argv_ni[] = { "/bin/shmchild", "noinspect", NULL };
    pid = helix_spawn_async("/bin/shmchild", argv_ni, NULL, shm, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE);
    check(pid > 0 && helix_wait(pid) == 0, "a child without INSPECT cannot learn the physical address");

    /* A handle without DUPLICATE cannot be passed on. */
    handle_t nodup = helix_handle_duplicate(shm, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE);
    check(nodup != BAD && helix_spawn_async("/bin/shmchild", argv_rw, NULL, nodup, HELIX_RIGHT_READ) == -1,
          "shared memory without DUPLICATE cannot be passed to a child");

    /* A mapping is not a handle: closing every handle must not free memory this process maps. */
    check(helix_handle_close(nodup), "close the duplicate");
    check(helix_handle_close(shm), "close the creating handle while the memory is still mapped");
    a[9] = 0x7777777777777777ULL;
    check(b[9] == 0x7777777777777777ULL && a[7] == 0x0BADCAFE12345678ULL,
          "the mapping still works after the last handle is closed");

    printf("shmtest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
