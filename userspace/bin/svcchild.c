/* svcchild.c: /bin/svcchild — the child half of /bin/svctest (docs/43). Helix glue.
 * It inherits one handle (a control channel it never uses) and nothing else: the channel it
 * talks on is reached only through the registry. Exit 0 only if every step went as expected. */
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

#define RW (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE)

static int g_failed;

static void check(int ok, const char *label)
{
    if (!ok) { printf("  svcchild: %s: FAILED\n", label); g_failed = 1; }
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "owner") == 0) {
        /* Register a name and exit WITHOUT unregistering: the kernel must drop it with the process. */
        handle_t c = helix_channel_create();
        check(c != 0 && c != (handle_t)-1 && helix_service_register("svc.owned", c, RW) == 0, "register svc.owned");
        check(helix_service_lookup("svc.owned", RW) != 0, "look it up while alive");
        return g_failed;
    }
    if (argc > 1 && strcmp(argv[1], "confined") == 0) {
        /* Drop the right to publish names; looking names up must still work. */
        handle_t c = helix_channel_create();
        check(helix_pledge(HELIX_AUTH_ALL & ~HELIX_AUTH_SVCREG) == 0, "drop the register authority");
        check(helix_service_register("svc.conf", c, RW) == -1, "register is refused without AUTH_SVCREG");
        check(helix_service_unregister("svc.test") == -1, "unregister is refused without AUTH_SVCREG");
        handle_t ok = helix_service_lookup("svc.test", RW);
        check(ok != 0, "lookup still works with only AUTH_SVCREG dropped");
        /* Now drop lookup too; the name still exists but this process may not use it. */
        check(helix_pledge(HELIX_AUTH_ALL & ~(HELIX_AUTH_SVCREG | HELIX_AUTH_SVCUSE)) == 0, "drop the lookup authority too");
        check(helix_service_lookup("svc.test", RW) == 0, "lookup is refused without AUTH_SVCUSE");
        return g_failed;
    }
    handle_t h = helix_service_lookup("svc.test", RW);
    check(h != 0, "look up svc.test with read and write");
    check(h != 0 && helix_channel_send(h, 0x5E7C, 3000) == 0, "send through the looked-up handle");
    handle_t ro = helix_service_lookup("svc.test", HELIX_RIGHT_READ);
    check(ro != 0 && helix_channel_send(ro, 1, 10) == -1, "a read-only lookup cannot send");
    check(helix_service_lookup("svc.test", RW | HELIX_RIGHT_DUPLICATE) == 0, "a lookup above the ceiling is refused");
    check(helix_service_lookup("svc.absent", RW) == 0, "an unknown name is refused");
    check(helix_service_lookup("Svc.Test", RW) == 0, "a badly spelt name is refused");
    return g_failed;
}
