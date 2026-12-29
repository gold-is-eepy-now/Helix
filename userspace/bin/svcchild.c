/* svcchild.c: /bin/svcchild — the child half of /bin/svctest (docs/43). Helix glue.
 * It inherits one handle (a control channel it never uses) and nothing else: the channel it
 * talks on is reached only through the registry. Exit 0 only if every step went as expected. */
#include <stdio.h>

#include "libhelix.h"

#define RW (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE)

static int g_failed;

static void check(int ok, const char *label)
{
    if (!ok) { printf("  svcchild: %s: FAILED\n", label); g_failed = 1; }
}

int main(void)
{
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
