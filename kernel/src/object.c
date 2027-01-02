/* object.c — global object registry and rights-bearing handle tables.
 *
 * The first implementation is deliberately single-CPU and non-concurrent.
 * Object and handle-table mutations must happen in ordinary kernel context;
 * interrupt handlers do not call this subsystem. M7 will add synchronization
 * before introducing concurrent callers.
 */
#include "object.h"
#include "irqlock.h"

#include "heap.h"
#include "kstring.h"

struct object {
    uint64_t id;
    object_type_t type;
    uint32_t references;
    size_t payload_size;
    void *payload;
    object_destroy_fn destroy;
    bool destroying;
    struct object *next;
};

static object_t *g_objects;
static uint64_t g_next_object_id;
static uint64_t g_object_count;
static handle_table_t g_kernel_handles;
static bool g_initialized;

/* Test-only (see heap.c): with -DOBJECT_RACE_PROBE the reference-count update spins between its
 * load and its store, so `objstress` can show that it fails without the interrupt-off section. */
#ifdef OBJECT_RACE_PROBE
static void object_race_probe(void) {
    for (volatile uint32_t i = 0; i < 60000; i++) { }
}
#else
#define object_race_probe() ((void)0)
#endif

void object_manager_init(void) {
    if (g_initialized) return;
    g_objects = NULL;
    g_next_object_id = 1;
    g_object_count = 0;
    handle_table_init(&g_kernel_handles);
    g_initialized = true;
}

object_t *object_create(object_type_t type, size_t payload_size,
                        object_destroy_fn destroy) {
    /* Only the first six types can be created. The later enum values (DEVICE, BLOCK_DEVICE, ...)
     * are refused here, which means device_create() and the other users of them get NULL today;
     * that was true before device regions existed and is left alone. DEVICE_REGION is allowed
     * because device.c needs it (docs/29-device-capabilities.md), and INPUT_DEVICE because
     * input_device.c does (docs/34-input-subsystem.md): before that, input_device_create()
     * could never have returned an object. */
    bool creatable = type > OBJECT_TYPE_NONE &&
                     (type <= OBJECT_TYPE_CAPABILITY || type == OBJECT_TYPE_DEVICE_REGION || type == OBJECT_TYPE_IRQ || type == OBJECT_TYPE_IOPORT ||
                      type == OBJECT_TYPE_INPUT_DEVICE || type == OBJECT_TYPE_SOCKET);
    if (!g_initialized || !creatable || g_next_object_id == 0) {
        return NULL;
    }
    object_t *object = kzalloc(sizeof(*object));
    if (object == NULL) return NULL;
    if (payload_size != 0) {
        object->payload = kzalloc(payload_size);
        if (object->payload == NULL) {
            kfree(object);
            return NULL;
        }
    }
    object->type = type;
    object->references = 1;
    object->payload_size = payload_size;
    object->destroy = destroy;
    /* The id counter, the list head and the count are shared: publish under the interrupt mask. */
    unsigned long flags = irqlock_save();
    object->id = g_next_object_id++;
    object->next = g_objects;
    g_objects = object;
    g_object_count++;
    irqlock_restore(flags);
    return object;
}

object_t *object_lookup(uint64_t id) {
    if (!g_initialized || id == 0) return NULL;
    unsigned long flags = irqlock_save();
    object_t *found = NULL;
    for (object_t *object = g_objects; object != NULL; object = object->next) {
        if (object->id == id) {
            found = object_retain(object) ? object : NULL;
            break;
        }
    }
    irqlock_restore(flags);
    return found;
}

bool object_retain(object_t *object) {
    if (object == NULL) return false;
    unsigned long flags = irqlock_save();
    bool ok = !object->destroying && object->references != 0 && object->references != UINT32_MAX;
    if (ok) {
#ifdef OBJECT_RACE_PROBE
        uint32_t r = object->references;
        object_race_probe();
        object->references = r + 1;
#else
        object->references++;
#endif
    }
    irqlock_restore(flags);
    return ok;
}

void object_release(object_t *object) {
    if (object == NULL) return;
    /* Drop the reference and, if it was the last, take the object off the list, all under the
     * mask. The destroy callback runs outside it: it may free memory or release other objects. */
    unsigned long flags = irqlock_save();
    if (object->references == 0) { irqlock_restore(flags); return; }
#ifdef OBJECT_RACE_PROBE
    uint32_t r = object->references;
    object_race_probe();
    object->references = r - 1;
    bool last = object->references == 0;
#else
    bool last = --object->references == 0;
#endif
    if (last) {
        object_t **link = &g_objects;
        while (*link != NULL && *link != object) link = &(*link)->next;
        if (*link == object) {
            *link = object->next;
            if (g_object_count != 0) g_object_count--;
        }
        object->destroying = true;
    }
    irqlock_restore(flags);
    if (!last) return;
    if (object->destroy != NULL) object->destroy(object, object->payload);
    kfree(object->payload);
    kfree(object);
}

void *object_payload(object_t *object) { return object ? object->payload : NULL; }
uint64_t object_id(const object_t *object) { return object ? object->id : 0; }
object_type_t object_type(const object_t *object) {
    return object ? object->type : OBJECT_TYPE_NONE;
}
uint32_t object_reference_count(const object_t *object) {
    return object ? object->references : 0;
}
uint64_t object_count(void) { return g_object_count; }

void handle_table_init(handle_table_t *table) {
    if (table == NULL) return;
    memset(table, 0, sizeof(*table));
    for (size_t i = 0; i < HANDLE_TABLE_CAPACITY; i++) {
        table->entries[i].generation = 1;
    }
}

void handle_table_close_all(handle_table_t *table) {
    if (table == NULL) return;
    for (size_t i = 0; i < HANDLE_TABLE_CAPACITY; i++) {
        handle_entry_t *entry = &table->entries[i];
        unsigned long flags = irqlock_save();
        object_t *object = entry->object;
        if (object != NULL) {
            entry->object = NULL;
            entry->rights = 0;
            entry->generation++;
            if (entry->generation == 0) entry->generation = 1;
        }
        irqlock_restore(flags);
        if (object != NULL) object_release(object);   /* may run a destroy callback: unmasked */
    }
}

static handle_t encode_handle(size_t index, uint16_t generation) {
    return ((uint32_t)generation << 16) | (uint32_t)(index + 1);
}

static handle_entry_t *resolve_entry(handle_table_t *table, handle_t handle) {
    if (table == NULL || handle == 0) return NULL;
    uint32_t encoded_index = handle & 0xffffu;
    uint16_t generation = (uint16_t)(handle >> 16);
    if (encoded_index == 0 || encoded_index > HANDLE_TABLE_CAPACITY || generation == 0) {
        return NULL;
    }
    handle_entry_t *entry = &table->entries[encoded_index - 1];
    if (entry->object == NULL || entry->generation != generation) return NULL;
    return entry;
}

handle_t handle_create(handle_table_t *table, object_t *object, uint32_t rights) {
    if (table == NULL || object == NULL || rights == 0 ||
        (rights & ~OBJECT_RIGHT_ALL) != 0) return 0;
    /* Finding a free slot and filling it must be one step: two threads would otherwise take the
     * same slot. (Nested calls from duplicate/transfer are fine: the mask nests.) */
    unsigned long flags = irqlock_save();
    handle_t result = 0;
    for (size_t i = 0; i < HANDLE_TABLE_CAPACITY; i++) {
        handle_entry_t *entry = &table->entries[i];
        if (entry->object != NULL) continue;
        if (!object_retain(object)) break;
        entry->object = object;
        entry->rights = rights;
        result = encode_handle(i, entry->generation);
        break;
    }
    irqlock_restore(flags);
    return result;
}

object_t *handle_get(handle_table_t *table, handle_t handle,
                     uint32_t required_rights, object_type_t expected_type) {
    if (required_rights == 0 || (required_rights & ~OBJECT_RIGHT_ALL) != 0) return NULL;
    unsigned long flags = irqlock_save();
    object_t *result = NULL;
    handle_entry_t *entry = resolve_entry(table, handle);
    if (entry != NULL && (entry->rights & required_rights) == required_rights &&
        (expected_type == OBJECT_TYPE_NONE || entry->object->type == expected_type) &&
        object_retain(entry->object)) {
        result = entry->object;
    }
    irqlock_restore(flags);
    return result;
}

handle_t handle_duplicate(handle_table_t *table, handle_t source,
                          uint32_t reduced_rights) {
    unsigned long flags = irqlock_save();
    handle_t result = 0;
    handle_entry_t *entry = resolve_entry(table, source);
    if (entry != NULL && (entry->rights & OBJECT_RIGHT_DUPLICATE) &&
        reduced_rights != 0 && (reduced_rights & ~entry->rights) == 0) {
        result = handle_create(table, entry->object, reduced_rights);
    }
    irqlock_restore(flags);
    return result;
}

handle_t handle_transfer(handle_table_t *from, handle_t src, handle_table_t *to, uint32_t rights) {
    unsigned long flags = irqlock_save();
    handle_t result = 0;
    handle_entry_t *entry = resolve_entry(from, src);
    if (entry != NULL && to != NULL && (entry->rights & OBJECT_RIGHT_DUPLICATE) &&
        rights != 0 && (rights & ~entry->rights) == 0) {
        result = handle_create(to, entry->object, rights);
    }
    irqlock_restore(flags);
    return result;
}

bool handle_close(handle_table_t *table, handle_t handle) {
    unsigned long flags = irqlock_save();
    handle_entry_t *entry = resolve_entry(table, handle);
    object_t *object = entry != NULL ? entry->object : NULL;
    if (object != NULL) {
        entry->object = NULL;
        entry->rights = 0;
        entry->generation++;
        if (entry->generation == 0) entry->generation = 1;
    }
    irqlock_restore(flags);
    if (object == NULL) return false;
    object_release(object);   /* the destroy callback runs unmasked */
    return true;
}

bool handle_inspect(handle_table_t *table, handle_t handle, handle_info_t *info) {
    unsigned long flags = irqlock_save();
    handle_entry_t *entry = resolve_entry(table, handle);
    bool ok = entry != NULL && info != NULL && (entry->rights & OBJECT_RIGHT_INSPECT);
    if (ok) {
        info->object_id = entry->object->id;
        info->type = entry->object->type;
        info->reference_count = entry->object->references;
        info->rights = entry->rights;
    }
    irqlock_restore(flags);
    return ok;
}

uint64_t handle_count(const handle_table_t *table) {
    if (table == NULL) return 0;
    uint64_t count = 0;
    for (size_t i = 0; i < HANDLE_TABLE_CAPACITY; i++) {
        if (table->entries[i].object != NULL) count++;
    }
    return count;
}

handle_table_t *object_kernel_handles(void) { return &g_kernel_handles; }
