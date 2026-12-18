/* input_device.h — input devices as kernel objects (OBJECT_TYPE_INPUT_DEVICE).
 *
 * Every keyboard, mouse or touchpad, whatever bus it is on, is one input device object. The
 * driver that owns the hardware creates it, publishes events into it, and removes it when the
 * hardware goes away. Consumers (the shell, the desktop) never talk to drivers: they read events
 * from the registered devices, either directly (kernel code) or through a handle with the READ
 * right. See docs/34-input-subsystem.md.
 *
 *   driver:   obj = input_device_create(&info);  input_device_push(obj, ...);  input_device_remove(obj);
 *   consumer: input_device_read(obj, &event)  or  input_device_read_handle(table, handle, &event)
 *
 * Lifetime: the registry keeps its own reference to each device. input_device_create returns a
 * second one to the driver, who releases it (object_release) after calling input_device_remove.
 * A removed device refuses pushes and reads and leaves the registry at once; the object itself
 * is freed when the last reference or handle to it is gone.
 */
#ifndef HELIX_INPUT_DEVICE_H
#define HELIX_INPUT_DEVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "input_queue.h"
#include "object.h"

typedef enum {
    INPUT_DEVICE_KEYBOARD,
    INPUT_DEVICE_MOUSE,
    INPUT_DEVICE_TOUCHPAD,
    INPUT_DEVICE_GAMEPAD,
} input_device_type_t;

typedef enum {
    INPUT_BUS_VIRTUAL,
    INPUT_BUS_PS2,
    INPUT_BUS_USB,
    INPUT_BUS_SPI,
} input_bus_t;

/* What a device can report. A push of an event kind the device did not declare is refused. */
#define INPUT_CAP_KEYS     (1u << 0)
#define INPUT_CAP_REL      (1u << 1)
#define INPUT_CAP_BUTTONS  (1u << 2)

#define INPUT_DEVICE_NAME_MAX 32u

typedef struct {
    input_device_type_t type;
    input_bus_t bus;
    uint16_t vendor;         /* USB idVendor, 0 when there is none */
    uint16_t product;
    uint32_t caps;           /* INPUT_CAP_* */
    char name[INPUT_DEVICE_NAME_MAX];
} input_device_info_t;

#define INPUT_MAX_DEVICES 16u

/* Create and register a device. Returns the driver's reference, or NULL when `info` is invalid
 * (no capabilities, unknown type, empty name), the registry is full or memory ran out. */
object_t *input_device_create(const input_device_info_t *info);

/* Unregister the device and refuse further events. False if it was not registered. The caller
 * still holds its own reference and must release it. */
bool input_device_remove(object_t *device);

/* Publish an event. False (and counted as rejected) when the device is removed, `type` is not one
 * the device declared, or the queue was full (counted as dropped). */
bool input_device_push(object_t *device, input_event_type_t type, uint16_t code, int32_t value);

/* Take the oldest event. False when none is queued or the device was removed or is not an input device. */
bool input_device_read(object_t *device, input_event_t *event);

/* Same, through a handle: needs OBJECT_RIGHT_READ (and pushing needs OBJECT_RIGHT_WRITE). */
bool input_device_read_handle(handle_table_t *table, handle_t handle, input_event_t *event);
bool input_device_push_handle(handle_table_t *table, handle_t handle, input_event_type_t type,
                              uint16_t code, int32_t value);

/* Registry walk: number of registered devices, and a retained reference to device i (release it). */
unsigned input_device_count(void);
object_t *input_device_at(unsigned index);

typedef struct {
    input_device_info_t info;
    uint32_t pending;        /* events waiting to be read */
    uint32_t dropped;        /* events lost to a full queue */
    uint32_t rejected;       /* pushes refused (removed device or undeclared event kind) */
    uint64_t published;      /* events accepted since creation */
    uint32_t buttons;        /* current button state, bit per button */
    bool registered;
} input_device_status_t;

bool input_device_status(object_t *device, input_device_status_t *out);

#endif /* HELIX_INPUT_DEVICE_H */
