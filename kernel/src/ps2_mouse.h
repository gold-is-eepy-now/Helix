/* ps2_mouse.h — the PS/2 mouse (the "aux" port of the i8042 controller).
 *
 * QEMU's default pointer, and the one a VNC or GUI window drives, is a PS/2
 * mouse, not USB. This driver reads its three-byte packets and publishes them as
 * events on an input device (input_device.h), the same way the USB mouse does, so
 * the desktop has one pointer path.
 */
#ifndef HELIX_PS2_MOUSE_H
#define HELIX_PS2_MOUSE_H

#include <stdbool.h>
#include <stdint.h>


/* Enable the aux port and turn on data reporting. Safe to call when no mouse is
 * attached: it then reports no mouse and the other functions do nothing. */
void ps2_mouse_init(void);

/* Whether a PS/2 mouse answered during init. */
bool ps2_mouse_present(void);

/* Register the mouse as an input device. Call after the object manager is up (ps2_mouse_init
 * runs earlier, before the heap exists). Does nothing when no mouse answered. */
void ps2_mouse_register(void);

/* Take one mouse byte that the keyboard path found on the controller (status bit
 * 5 set). Assembles packets and publishes motion and button changes. */
void ps2_mouse_feed(uint8_t byte);

/* Read the mouse bytes waiting in the controller and publish them (an input poller). */
void ps2_mouse_pump(void);

#endif /* HELIX_PS2_MOUSE_H */
