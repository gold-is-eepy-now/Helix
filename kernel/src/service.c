/* service.c — a fixed table of names, each bound to one capability and a rights ceiling.
 * Helix glue code, hand-written (no suitable permissively licensed code found for this size of
 * problem). The table is tiny and guarded by a short interrupt-off section, like the other
 * kernel lists. */
#include "service.h"

#include "kstring.h"
#include "thread.h"
#include "usermode.h"

typedef struct {
    char name[SERVICE_NAME_MAX];
    object_t *obj;           /* NULL = free slot */
    uint32_t rights;
    uint32_t owner;          /* pid of the registering async process, 0 = none */
} service_entry_t;

static service_entry_t g_services[SERVICE_MAX];

#ifdef HELIX_RUST
/* The name rule lives in Rust (rust/helix-rs/src/lib.rs, docs/44-rust.md). */
extern bool helix_service_name_ok(const char *name);
static bool name_ok(const char *name) { return helix_service_name_ok(name); }
#else
/* 1..SERVICE_NAME_MAX-1 characters from [a-z0-9._-]: no spaces or control bytes in a name. */
static bool name_ok(const char *name) {
    if (name == NULL) return false;
    size_t n = 0;
    for (; name[n] != '\0'; n++) {
        char c = name[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok || n + 1 >= SERVICE_NAME_MAX) return false;
    }
    return n > 0;
}
#endif

static service_entry_t *find(const char *name) {
    for (int i = 0; i < SERVICE_MAX; i++)
        if (g_services[i].obj != NULL && strcmp(g_services[i].name, name) == 0) return &g_services[i];
    return NULL;
}

bool service_register(const char *name, object_t *obj, uint32_t rights) {
    if (!name_ok(name) || obj == NULL || rights == 0 || (rights & ~(uint32_t)OBJECT_RIGHT_ALL) != 0) return false;
    uint64_t f = thread_critical_enter();
    service_entry_t *slot = NULL;
    bool ok = false;
    if (find(name) == NULL) {
        for (int i = 0; i < SERVICE_MAX && slot == NULL; i++)
            if (g_services[i].obj == NULL) slot = &g_services[i];
        if (slot != NULL && object_retain(obj)) {
            strcpy(slot->name, name);
            slot->rights = rights;
            slot->owner = usermode_current_pid();
            slot->obj = obj;
            ok = true;
        }
    }
    thread_critical_exit(f);
    return ok;
}

object_t *service_lookup(const char *name, uint32_t *rights) {
    if (!name_ok(name)) return NULL;
    uint64_t f = thread_critical_enter();
    service_entry_t *e = find(name);
    object_t *o = NULL;
    if (e != NULL && object_retain(e->obj)) {
        o = e->obj;
        if (rights != NULL) *rights = e->rights;
    }
    thread_critical_exit(f);
    return o;
}

bool service_unregister(const char *name) {
    if (!name_ok(name)) return false;
    uint64_t f = thread_critical_enter();
    service_entry_t *e = find(name);
    object_t *o = NULL;
    if (e != NULL) { o = e->obj; e->obj = NULL; e->name[0] = '\0'; e->rights = 0; e->owner = 0; }
    thread_critical_exit(f);
    if (o == NULL) return false;
    object_release(o);       /* outside the critical section: release may run a destructor */
    return true;
}

uint32_t service_count(void) {
    uint32_t n = 0;
    uint64_t f = thread_critical_enter();
    for (int i = 0; i < SERVICE_MAX; i++) if (g_services[i].obj != NULL) n++;
    thread_critical_exit(f);
    return n;
}

void service_release_owner(uint32_t pid) {
    if (pid == 0) return;
    object_t *drop[SERVICE_MAX];
    int n = 0;
    uint64_t f = thread_critical_enter();
    for (int i = 0; i < SERVICE_MAX; i++) {
        if (g_services[i].obj != NULL && g_services[i].owner == pid) {
            drop[n++] = g_services[i].obj;
            g_services[i].obj = NULL;
            g_services[i].name[0] = '\0';
            g_services[i].rights = 0;
            g_services[i].owner = 0;
        }
    }
    thread_critical_exit(f);
    for (int i = 0; i < n; i++) object_release(drop[i]);   /* outside the critical section */
}
