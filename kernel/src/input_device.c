/* input_device.c — input device objects and the device registry (see input_device.h). */
#include "input_device.h"

#include <stddef.h>

#include "kstring.h"
#include "thread.h"
#include "time.h"

typedef struct {
    input_device_info_t info;
    input_queue_t queue;
    uint32_t buttons;
    uint32_t rejected;
    uint64_t published;
    bool registered;
} input_state_t;

static object_t *g_devices[INPUT_MAX_DEVICES];

static input_state_t *state_of(object_t *device) {
    if (device == NULL || object_type(device) != OBJECT_TYPE_INPUT_DEVICE) return NULL;
    return object_payload(device);
}

static bool type_valid(input_device_type_t t) {
    return t == INPUT_DEVICE_KEYBOARD || t == INPUT_DEVICE_MOUSE ||
           t == INPUT_DEVICE_TOUCHPAD || t == INPUT_DEVICE_GAMEPAD;
}

object_t *input_device_create(const input_device_info_t *info) {
    if (info == NULL || !type_valid(info->type)) return NULL;
    if (info->bus > INPUT_BUS_SPI) return NULL;
    if ((info->caps & (INPUT_CAP_KEYS | INPUT_CAP_REL | INPUT_CAP_BUTTONS)) == 0) return NULL;
    if (info->name[0] == '\0') return NULL;

    object_t *object = object_create(OBJECT_TYPE_INPUT_DEVICE, sizeof(input_state_t), NULL);
    if (object == NULL) return NULL;
    input_state_t *s = object_payload(object);
    s->info = *info;
    s->info.name[INPUT_DEVICE_NAME_MAX - 1u] = '\0';     /* the caller's array may be unterminated */
    input_queue_init(&s->queue);

    uint64_t irq = thread_critical_enter();
    unsigned slot = INPUT_MAX_DEVICES;
    for (unsigned i = 0; i < INPUT_MAX_DEVICES; i++) {
        if (g_devices[i] == NULL) { slot = i; break; }
    }
    if (slot == INPUT_MAX_DEVICES || !object_retain(object)) {
        thread_critical_exit(irq);
        object_release(object);                          /* nothing was registered: free it */
        return NULL;
    }
    s->registered = true;
    g_devices[slot] = object;                            /* the registry's own reference */
    thread_critical_exit(irq);
    return object;
}

bool input_device_remove(object_t *device) {
    input_state_t *s = state_of(device);
    if (s == NULL) return false;
    object_t *drop = NULL;
    uint64_t irq = thread_critical_enter();
    if (s->registered) {
        s->registered = false;
        input_queue_clear(&s->queue);
        for (unsigned i = 0; i < INPUT_MAX_DEVICES; i++) {
            if (g_devices[i] == device) { g_devices[i] = NULL; drop = device; break; }
        }
    }
    thread_critical_exit(irq);
    if (drop == NULL) return false;
    object_release(drop);                                /* the registry's reference */
    return true;
}

static bool kind_declared(const input_state_t *s, input_event_type_t type) {
    switch (type) {
    case INPUT_EV_KEY:    return (s->info.caps & INPUT_CAP_KEYS) != 0;
    case INPUT_EV_REL:    return (s->info.caps & INPUT_CAP_REL) != 0;
    case INPUT_EV_BUTTON: return (s->info.caps & INPUT_CAP_BUTTONS) != 0;
    }
    return false;
}

bool input_device_push(object_t *device, input_event_type_t type, uint16_t code, int32_t value) {
    input_state_t *s = state_of(device);
    if (s == NULL) return false;
    input_event_t ev = { .timestamp_ms = time_uptime_ms(), .type = (uint16_t)type, .code = code, .value = value };

    uint64_t irq = thread_critical_enter();
    bool ok = false;
    if (!s->registered || !kind_declared(s, type) || (type == INPUT_EV_BUTTON && code > 31u)) {
        s->rejected++;
    } else {
        if (type == INPUT_EV_BUTTON) {
            if (value) s->buttons |= 1u << code; else s->buttons &= ~(1u << code);
        }
        ok = input_queue_push(&s->queue, &ev);
        if (ok) s->published++;
    }
    thread_critical_exit(irq);
    return ok;
}

bool input_device_read(object_t *device, input_event_t *event) {
    input_state_t *s = state_of(device);
    if (s == NULL || event == NULL) return false;
    uint64_t irq = thread_critical_enter();
    bool ok = s->registered && input_queue_pop(&s->queue, event);
    thread_critical_exit(irq);
    return ok;
}

bool input_device_read_handle(handle_table_t *table, handle_t handle, input_event_t *event) {
    object_t *obj = handle_get(table, handle, OBJECT_RIGHT_READ, OBJECT_TYPE_INPUT_DEVICE);
    if (obj == NULL) return false;
    bool ok = input_device_read(obj, event);
    object_release(obj);
    return ok;
}

bool input_device_push_handle(handle_table_t *table, handle_t handle, input_event_type_t type,
                              uint16_t code, int32_t value) {
    object_t *obj = handle_get(table, handle, OBJECT_RIGHT_WRITE, OBJECT_TYPE_INPUT_DEVICE);
    if (obj == NULL) return false;
    bool ok = input_device_push(obj, type, code, value);
    object_release(obj);
    return ok;
}

unsigned input_device_count(void) {
    unsigned n = 0;
    uint64_t irq = thread_critical_enter();
    for (unsigned i = 0; i < INPUT_MAX_DEVICES; i++) if (g_devices[i] != NULL) n++;
    thread_critical_exit(irq);
    return n;
}

object_t *input_device_at(unsigned index) {
    object_t *found = NULL;
    uint64_t irq = thread_critical_enter();
    unsigned n = 0;
    for (unsigned i = 0; i < INPUT_MAX_DEVICES; i++) {
        if (g_devices[i] == NULL) continue;
        if (n++ == index) {
            if (object_retain(g_devices[i])) found = g_devices[i];
            break;
        }
    }
    thread_critical_exit(irq);
    return found;
}

bool input_device_status(object_t *device, input_device_status_t *out) {
    input_state_t *s = state_of(device);
    if (s == NULL || out == NULL) return false;
    uint64_t irq = thread_critical_enter();
    out->info = s->info;
    out->pending = input_queue_count(&s->queue);
    out->dropped = s->queue.dropped;
    out->rejected = s->rejected;
    out->published = s->published;
    out->buttons = s->buttons;
    out->registered = s->registered;
    thread_critical_exit(irq);
    return true;
}
