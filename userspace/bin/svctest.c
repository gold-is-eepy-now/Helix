/* svctest.c: /bin/svctest — the service registry (docs/43). Helix glue, hand-written.
 *
 * The parent registers a channel under a name, then starts /bin/svcchild, which has NO handle to
 * that channel and can only reach it by looking the name up. It also checks what must be refused:
 * bad and duplicate names, a handle without DUPLICATE, rights wider than the handle holds, a full
 * table, and a lookup after unregistering. Finally it checks no kernel object was leaked. */
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

static int g_failed;

static void check(int ok, const char *label)
{
    printf("  %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

#define RW  (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE)
#define ALL (HELIX_RIGHT_READ | HELIX_RIGHT_WRITE | HELIX_RIGHT_DUPLICATE)

int main(void)
{
    printf("service registry (ring 3)\n");
    uint64_t objects0 = helix_object_count();
    handle_t b = helix_channel_create();
    handle_t ctl = helix_channel_create();
    check(b != 0 && b != (handle_t)-1 && ctl != 0 && ctl != (handle_t)-1, "make two channels");

    check(helix_service_register("svc.test", b, RW) == 0, "register a channel as svc.test with read and write");
    check(helix_service_register("svc.test", b, RW) == -1, "a name that is taken is refused");
    check(helix_service_register("", b, RW) == -1, "an empty name is refused");
    check(helix_service_register("Svc.Upper", b, RW) == -1, "a name with upper-case letters is refused");
    check(helix_service_register("has space", b, RW) == -1, "a name with a space is refused");
    check(helix_service_register("this-name-is-far-too-long-for-it", b, RW) == -1, "an over-long name is refused");
    check(helix_service_register("svc.zero", b, 0) == -1, "an empty rights set is refused");
    check(helix_service_register("svc.bits", b, 0xFFFFFFFFu) == -1, "rights with unknown bits are refused");
    check(helix_service_register("svc.bad", 12345, RW) == -1, "an unknown handle is refused");
    handle_t nodup = helix_handle_duplicate(b, RW);
    check(nodup != 0 && nodup != (handle_t)-1 && helix_service_register("svc.nodup", nodup, HELIX_RIGHT_READ) == -1,
          "a handle without DUPLICATE cannot be registered");
    handle_t ro = helix_handle_duplicate(b, HELIX_RIGHT_READ | HELIX_RIGHT_DUPLICATE);
    check(ro != 0 && ro != (handle_t)-1 && helix_service_register("svc.wide", ro, RW) == -1,
          "rights wider than the handle holds are refused");

    const char *argv[] = { "/bin/svcchild", NULL };
    int64_t pid = helix_spawn_async("/bin/svcchild", argv, NULL, ctl, ALL);
    check(pid > 0, "start a child that holds no handle to the service");
    uint64_t v = 0;
    check(helix_channel_recv(b, &v, 4000) == 0 && v == 0x5E7C, "the child found the channel by name and sent on it");
    check(helix_wait(pid) == 0, "the child exits 0: its lookups, refusals and read-only check all went as expected");

    /* A child with the publish authority dropped, then the lookup authority dropped. */
    const char *cargv[] = { "/bin/svcchild", "confined", NULL };
    int64_t cpid = helix_spawn_async("/bin/svcchild", cargv, NULL, 0, 0);
    check(cpid > 0 && helix_wait(cpid) == 0, "a child confined by pledge cannot register or unregister, and loses lookup when that bit goes too");
    check(helix_service_lookup("svc.conf", HELIX_RIGHT_READ) == 0, "the confined child's refused register left no name behind");

    /* A child registers a name and exits without unregistering: the kernel must drop it. */
    const char *oargv[] = { "/bin/svcchild", "owner", NULL };
    int64_t opid = helix_spawn_async("/bin/svcchild", oargv, NULL, 0, 0);
    check(opid > 0 && helix_wait(opid) == 0, "a child registers svc.owned and exits");
    check(helix_service_lookup("svc.owned", HELIX_RIGHT_READ) == 0, "its name is gone after it exits (owner tracking)");

    check(helix_service_lookup("svc.nope", HELIX_RIGHT_READ) == 0, "looking up an unknown name fails");
    check(helix_service_lookup("svc.test", ALL) == 0, "a lookup wider than the registered ceiling fails");
    check(helix_service_lookup("svc.test", 0) == 0, "a lookup with no rights fails");

    /* Fill the table: svc.test is one entry, so seven more fit and the eighth does not. */
    char name[16];
    int made = 0;
    for (int i = 0; i < 7; i++) {
        memcpy(name, "svc.fill0", 10);
        name[8] = (char)('0' + i);
        if (helix_service_register(name, b, RW) == 0) made++;
    }
    check(made == 7, "seven more names fit (eight in all)");
    check(helix_service_register("svc.ninth", b, RW) == -1, "a ninth name is refused: the table is full");
    int gone = 0;
    for (int i = 0; i < 7; i++) {
        memcpy(name, "svc.fill0", 10);
        name[8] = (char)('0' + i);
        if (helix_service_unregister(name) == 0) gone++;
    }
    check(gone == 7, "unregister the seven");
    check(helix_service_unregister("svc.fill0") == -1, "unregistering a name that is gone fails");
    check(helix_service_register("svc.ninth", b, RW) == 0 && helix_service_unregister("svc.ninth") == 0,
          "a freed slot can be used again");

    check(helix_service_unregister("svc.test") == 0, "unregister svc.test");
    check(helix_service_lookup("svc.test", HELIX_RIGHT_READ) == 0, "a lookup after unregistering fails");

    helix_handle_close(b); helix_handle_close(ctl);
    if (nodup != 0 && nodup != (handle_t)-1) helix_handle_close(nodup);
    if (ro != 0 && ro != (handle_t)-1) helix_handle_close(ro);
    check(helix_object_count() == objects0, "no kernel object was leaked by any of this");

    printf("svctest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
