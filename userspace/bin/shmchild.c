/* shmchild.c: /bin/shmchild — the child half of /bin/shmtest.
 *
 * It inherits one shared-memory handle with the rights the parent chose (argv[1] says which
 * case). It maps the region, checks what the parent wrote before spawning it, writes its own
 * reply, and exits with 0 only if everything matched. The parent reads the reply after wait. */
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "rw";
    handle_t shm = HELIX_INHERITED_HANDLE;
    volatile uint64_t *w = (volatile uint64_t *)HELIX_DEVICE_WINDOW_BASE;

    if (strcmp(mode, "ro") == 0) {
        /* READ only: a writable mapping must be refused, a read-only one must work. */
        if (helix_device_map(shm, (void *)w, 1, 1) != -1) return 10;
        if (helix_device_map(shm, (void *)w, 1, 0) != 0) return 11;
        return w[0] == 0x1122334455667788ULL ? 0 : 12;
    }
    if (strcmp(mode, "noinspect") == 0) {
        uint64_t info[2];
        return helix_device_info(shm, info) == -1 ? 0 : 20;
    }
    /* "rw": see the parent's data, answer in the same memory. */
    if (helix_device_map(shm, (void *)w, 2, 1) != 0) return 30;
    if (w[0] != 0x1122334455667788ULL) return 31;
    if (w[512 + 3] != 0xA5A5A5A5DEADBEEFULL) return 32;   /* second page too */
    w[1] = 0xCAFEF00D00000001ULL;
    w[512 + 4] = 0x0123456789ABCDEFULL;
    return 0;
}
