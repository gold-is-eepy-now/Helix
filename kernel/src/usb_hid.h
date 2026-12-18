/* usb_hid.h — USB HID boot-protocol decoders (keyboard and mouse).
 *
 * The USB host driver (usb_host.c) collects 8-byte keyboard reports and 3-byte mouse reports
 * from interrupt endpoints and passes them here, together with the state for that interface.
 * The decoders turn them into key and pointer events and hand those to a sink; the host driver's
 * sink publishes them on an input device (input_device.h), the same place the PS/2 drivers
 * publish, so the shell cannot tell the two apart.
 *
 * Only the boot protocol is decoded. A device that does not offer it needs a report-descriptor
 * parser, which is not written yet; usb_host.c does not attach such interfaces.
 */
#ifndef HELIX_USB_HID_H
#define HELIX_USB_HID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "keyboard.h"

enum { USB_HID_REL_X = 0, USB_HID_REL_Y = 1, USB_HID_REL_WHEEL = 2 };

/* Where decoded events go. `ctx` is passed back unchanged. Unused members may be NULL
 * (a keyboard needs `key`; a mouse needs at least one of `rel` and `button`). */
typedef struct {
    void (*key)(void *ctx, int key, bool pressed);
    void (*rel)(void *ctx, int axis, int delta);
    void (*button)(void *ctx, unsigned button, bool down);
} usb_hid_sink_t;

/* Per-keyboard decoder state. One per interface; usb_hid_kbd_init() before first use. */
typedef struct {
    uint8_t prev_keys[6];
    uint8_t prev_mods;
    int produced[256];          /* key emitted for each usage at press time */
    bool caps_lock;
    uint8_t repeat_usage;       /* 0 = nothing repeating */
    int repeat_key;
    uint64_t repeat_at;
    uint32_t reports;
} usb_hid_kbd_t;

typedef struct {
    uint8_t buttons;            /* state after the previous report */
    uint32_t reports;
} usb_hid_mouse_t;

void usb_hid_kbd_init(usb_hid_kbd_t *k);
void usb_hid_mouse_init(usb_hid_mouse_t *m);

/* One boot keyboard report: [0] modifier bits, [1] reserved, [2..7] key usages. `now_ms` is the
 * current time, used to schedule auto-repeat. False for a report that is too short. */
bool usb_hid_kbd_report(usb_hid_kbd_t *k, const uint8_t *report, size_t length, uint64_t now_ms,
                        const usb_hid_sink_t *sink, void *ctx);

/* Emit a software auto-repeat if a held key is due one. Call regularly while the device is polled. */
void usb_hid_kbd_tick(usb_hid_kbd_t *k, uint64_t now_ms, const usb_hid_sink_t *sink, void *ctx);

/* One boot mouse report: [0] buttons, [1] dx, [2] dy (signed), optional [3] wheel. Emits motion
 * and button changes. False for a report that is too short. */
bool usb_hid_mouse_report(usb_hid_mouse_t *m, const uint8_t *report, size_t length,
                          const usb_hid_sink_t *sink, void *ctx);

#endif /* HELIX_USB_HID_H */
