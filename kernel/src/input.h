/* input.h — the kernel's unified input source.
 *
 * Hardware drivers (PS/2, USB HID, Apple SPI) publish events on input devices
 * (input_device.h). This file is what the shell and the desktop call: they get characters, key
 * events and pointer movement from whichever devices exist, without naming a driver.
 *
 *   USB UHCI/EHCI/xHCI --\
 *   Apple SPI -----------+--> input devices --> input_getchar / input_next_key / input_next_pointer
 *   PS/2 ----------------/
 */
#ifndef HELIX_INPUT_H
#define HELIX_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#include "keyboard.h"

/* Poll every input device and return one character, or -1 if none is ready.
 * Never blocks. Serial is checked first so automated tests can drive the
 * shell; every registered keyboard serves the graphical console. */
int input_getchar(void);

/* Register the PS/2 devices. Call after the heap and object manager are up. */
void input_init(void);

/* Drivers that must be polled for hardware events (USB host controllers, the PS/2 controller)
 * register a function here; input_pump() runs them all. False when the table is full or `poll`
 * is already registered. */
bool input_register_poller(void (*poll)(void));
void input_pump(void);

/* The next key press/release from any keyboard device (pumps the pollers first). */
bool input_next_key(keyboard_event_t *event);

/* Pointer movement and button state gathered from every mouse and touchpad device since the last call. */
typedef struct {
    int16_t dx, dy;          /* summed relative movement */
    uint8_t buttons;         /* bit 0 left, bit 1 right, bit 2 middle: the current state of all devices OR-ed */
} input_pointer_t;

/* True when there was movement or a button changed. The desktop keeps its previous state on false. */
bool input_next_pointer(input_pointer_t *pointer);

#endif /* HELIX_INPUT_H */
