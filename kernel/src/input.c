/* input.c — poll serial and PS/2 keyboard for a character. */
#include "input.h"

#include <stddef.h>

#include "input_device.h"
#include "keyboard.h"
#include "serial.h"

#define MAX_POLLERS 8u

static void (*g_pollers[MAX_POLLERS])(void);
static unsigned g_poller_count;
static bool g_pumping;                 /* a poller must not re-enter the pump */
static uint8_t g_last_buttons;
static unsigned g_key_start;           /* rotates so one busy keyboard cannot starve another */

bool input_register_poller(void (*poll)(void)) {
    if (poll == NULL || g_poller_count >= MAX_POLLERS) return false;
    for (unsigned i = 0; i < g_poller_count; i++) if (g_pollers[i] == poll) return false;
    g_pollers[g_poller_count++] = poll;
    return true;
}

void input_pump(void) {
    if (g_pumping) return;
    g_pumping = true;
    for (unsigned i = 0; i < g_poller_count; i++) g_pollers[i]();
    g_pumping = false;
}

void input_init(void) {
    keyboard_register_input();
}

bool input_next_key(keyboard_event_t *event) {
    if (event == NULL) return false;
    input_pump();
    unsigned count = input_device_count();
    for (unsigned n = 0; n < count; n++) {
        object_t *dev = input_device_at((g_key_start + n) % count);
        if (dev == NULL) continue;
        input_device_status_t st;
        bool is_kbd = input_device_status(dev, &st) && (st.info.caps & INPUT_CAP_KEYS) != 0;
        input_event_t ev;
        bool got = false;
        while (is_kbd && input_device_read(dev, &ev)) {
            if (ev.type == INPUT_EV_KEY) { got = true; break; }
        }
        object_release(dev);
        if (got) {
            event->key = (int)ev.code;
            event->pressed = ev.value != 0;
            g_key_start = (g_key_start + n + 1u) % count;
            return true;
        }
    }
    return false;
}

bool input_next_pointer(input_pointer_t *pointer) {
    if (pointer == NULL) return false;
    input_pump();
    int32_t dx = 0, dy = 0;
    uint32_t buttons = 0;
    unsigned count = input_device_count();
    for (unsigned i = 0; i < count; i++) {
        object_t *dev = input_device_at(i);
        if (dev == NULL) continue;
        input_device_status_t st;
        if (input_device_status(dev, &st) && (st.info.caps & (INPUT_CAP_REL | INPUT_CAP_BUTTONS)) != 0) {
            input_event_t ev;
            while (input_device_read(dev, &ev)) {
                if (ev.type != INPUT_EV_REL) continue;
                if (ev.code == INPUT_REL_X) dx += ev.value;
                else if (ev.code == INPUT_REL_Y) dy += ev.value;
            }
            if (input_device_status(dev, &st)) buttons |= st.buttons;
        }
        object_release(dev);
    }
    pointer->dx = (int16_t)(dx > 32767 ? 32767 : dx < -32768 ? -32768 : dx);
    pointer->dy = (int16_t)(dy > 32767 ? 32767 : dy < -32768 ? -32768 : dy);
    pointer->buttons = (uint8_t)(buttons & 0x07u);
    bool changed = dx != 0 || dy != 0 || pointer->buttons != g_last_buttons;
    g_last_buttons = pointer->buttons;
    return changed;
}

/* Bounded wait for the next serial byte. A real terminal sends an arrow key as
 * one burst (ESC [ A), so the rest of it is already waiting; the budget only
 * stops a lone ESC from blocking the shell. */
static bool serial_wait(void) {
    for (int spin = 0; spin < 200000; spin++) {
        if (serial_rx_ready()) return true;
    }
    return false;
}

/* Read one serial key. The VT100/xterm sequences become the same SHELL_KEY_*
 * codes the PS/2 path produces: ESC [ A/B/C/D are the arrows, ESC [ H and ESC [ F
 * are Home and End, and ESC [ 3 ~ is Delete. Other sequences are dropped (-1); a
 * lone ESC is returned as 0x1b. */
static int serial_key(void) {
    int c = serial_read();
    if (c != 0x1b) return c;
    if (!serial_wait()) return 0x1b;
    if (serial_read() != '[') return -1;
    if (!serial_wait()) return -1;
    int final = serial_read();
    if (final == 'A') return SHELL_KEY_UP;
    if (final == 'B') return SHELL_KEY_DOWN;
    if (final == 'C') return SHELL_KEY_RIGHT;
    if (final == 'D') return SHELL_KEY_LEFT;
    if (final == 'H') return SHELL_KEY_HOME;
    if (final == 'F') return SHELL_KEY_END;
    if (final == '3') {                  /* ESC [ 3 ~: the '~' follows, so take it too */
        if (serial_wait()) serial_read();
        return SHELL_KEY_DELETE;
    }
    return -1;
}

int input_getchar(void) {
    if (serial_rx_ready()) {
        return serial_key();
    }
    return keyboard_read();
}
