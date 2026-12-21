/* authtest.c: /bin/authtest — exercises the per-process authority mask (docs/37-syscall-audit.md).
 *
 * Run by the kernel shell's `authtest`, which also reads the kernel's denial counter: a denied
 * call and a call that simply finds nothing both return -1 here, so only the kernel can say
 * whether a refusal came from the mask. This program checks what it can see: calls that work
 * before the mask is narrowed and fail after, that a mask cannot be widened, and that a child
 * starts with the narrowed mask. The exit status is 0 on success, else the number of the first
 * check that failed. */
#include <stdint.h>
#include <string.h>

#include "libhelix.h"

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        /* Started by the parent after it dropped write and create authority. */
        if (helix_mkdir("/authtest_child") == 0) return 10;        /* must be refused */
        if (helix_pledge(HELIX_AUTH_ALL) == 0) return 11;          /* must not widen */
        return 0;
    }

    helix_rmdir("/authtest_dir");                                  /* clean up an earlier run */
    if (helix_mkdir("/authtest_dir") != 0) return 1;               /* allowed while unrestricted */
    if (helix_rmdir("/authtest_dir") != 0) return 2;

    if (helix_pledge(HELIX_AUTH_ALL & ~(HELIX_AUTH_WPATH | HELIX_AUTH_CPATH)) != 0) return 3;
    if (helix_mkdir("/authtest_dir") == 0) return 4;               /* denied 1 */
    if (helix_open("/authtest_file", 0x1 | 0x40) >= 0) return 5;   /* O_WRONLY|O_CREAT: denied 2 */
    int fd = helix_open("/bin/args", 0);                           /* read is still allowed */
    if (fd < 0) return 6;
    helix_close(fd);
    if (helix_pledge(HELIX_AUTH_ALL) == 0) return 7;               /* widening is refused */

    char *cargv[] = { "/bin/authtest", "child", NULL };
    if (helix_spawn("/bin/authtest", cargv) != 0) return 8;        /* child denied 3 (its mkdir) */

    if (helix_pledge(HELIX_AUTH_RPATH | HELIX_AUTH_PROC) != 0) return 9;
    (void)helix_net_ping(0x0a000202u, 1, 200);                     /* denied 4 */
    (void)helix_net_resolve("example.test");                       /* denied 5 */
    (void)helix_syscall(SYS_READ_INPUT, 0, 0, 0, 0, 0, 0, 0);      /* denied 6 */
    if (helix_object_count() != UINT64_MAX) return 12;             /* denied 7 */
    if (helix_pledge(HELIX_AUTH_RPATH) != 0) return 13;            /* give up spawn too */
    if (helix_spawn("/bin/true", (char *[]){ "/bin/true", NULL }) != -1) return 14;   /* denied 8 */
    return 0;
}
