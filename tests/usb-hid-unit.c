/* usb-hid-unit.c — host-side tests for the HID boot-protocol decoder.
 *
 * usb_hid.c is pure logic (reports in, key events out), so it can be compiled
 * for the host and fed hand-made reports. The QEMU test (tests/usb-test.py) proves
 * the USB transport works; this file proves the decoding is right.
 * Built and run by `make test`.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "usb_hid.h"
/* The decoder has no kernel dependencies: events go to a sink, the clock is an argument. */
static uint64_t now_ms;

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* A sink that collects key events into the array the context points at. */
typedef struct { keyboard_event_t ev[64]; int n; int rel_x, rel_y, wheel; int btn_events; unsigned last_btn; bool last_down; } collect_t;
static void c_key(void *ctx, int key, bool pressed) { collect_t *c = ctx; if (c->n < 64) { c->ev[c->n].key = key; c->ev[c->n].pressed = pressed; } c->n++; }
static void c_rel(void *ctx, int axis, int d) { collect_t *c = ctx; if (axis == USB_HID_REL_X) c->rel_x += d; else if (axis == USB_HID_REL_Y) c->rel_y += d; else c->wheel += d; }
static void c_btn(void *ctx, unsigned b, bool down) { collect_t *c = ctx; c->btn_events++; c->last_btn = b; c->last_down = down; }
static const usb_hid_sink_t sink = { c_key, c_rel, c_btn };

static usb_hid_kbd_t K;
static collect_t C;

static void kb(uint8_t mods, uint8_t a, uint8_t b, uint8_t c) {
    uint8_t r[8] = {mods, 0, a, b, c, 0, 0, 0};
    usb_hid_kbd_report(&K, r, 8, now_ms, &sink, &C);
}
/* "Pop everything queued": return the events collected since the last drain, and clear them. */
static int drain(keyboard_event_t *out, int max) {
    usb_hid_kbd_tick(&K, now_ms, &sink, &C);
    int n = C.n;
    for (int i = 0; i < n && i < max && i < 64; i++) out[i] = C.ev[i];
    C.n = 0;
    return n;
}
static int last_key_pressed(int want_key, int want_pressed, keyboard_event_t *ev, int n) {
    for (int i = 0; i < n; i++) if (ev[i].key == want_key && ev[i].pressed == want_pressed) return 1;
    return 0;
}

int main(void) {
    keyboard_event_t ev[16]; int n;
    usb_hid_kbd_init(&K);
    /* 'a' press then release */
    kb(0, 0x04, 0, 0); n = drain(ev, 16);
    CHECK(n == 1 && ev[0].key == 'a' && ev[0].pressed, "press a (n=%d)", n);
    kb(0, 0, 0, 0); n = drain(ev, 16);
    CHECK(n == 1 && ev[0].key == 'a' && !ev[0].pressed, "release a (n=%d)", n);

    /* Shift + a -> 'A' */
    kb(0x02, 0x04, 0, 0); n = drain(ev, 16);
    CHECK(last_key_pressed('A', 1, ev, n), "shift+a gives A");
    kb(0x00, 0, 0, 0); n = drain(ev, 16);
    CHECK(last_key_pressed('A', 0, ev, n), "release of A matches its press even after shift lifted");

    /* Caps Lock toggles letters */
    kb(0, 0x39, 0, 0); drain(ev, 16); kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x05, 0, 0); n = drain(ev, 16);
    CHECK(last_key_pressed('B', 1, ev, n), "caps lock b gives B");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0x02, 0x05, 0, 0); n = drain(ev, 16);
    CHECK(last_key_pressed('b', 1, ev, n), "caps+shift b gives lowercase b");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x39, 0, 0); drain(ev, 16); kb(0, 0, 0, 0); drain(ev, 16);   /* caps off */

    /* digits and shifted digits */
    kb(0, 0x1E, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed('1', 1, ev, n), "1");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0x02, 0x1E, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed('!', 1, ev, n), "shift+1 = !");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x27, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed('0', 1, ev, n), "0");
    kb(0, 0, 0, 0); drain(ev, 16);

    /* Enter, Escape, Backspace, Tab, Space */
    kb(0, 0x28, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed('\n', 1, ev, n), "enter -> newline");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x29, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(KBD_KEY_ESCAPE, 1, ev, n), "escape");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x2A, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(0x7F, 1, ev, n), "backspace -> 0x7f");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x2C, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(' ', 1, ev, n), "space");
    kb(0, 0, 0, 0); drain(ev, 16);

    /* Arrows */
    kb(0, 0x50, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(KBD_KEY_LEFT, 1, ev, n), "left arrow");
    kb(0, 0, 0, 0); drain(ev, 16);
    kb(0, 0x52, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(KBD_KEY_UP, 1, ev, n), "up arrow");
    kb(0, 0, 0, 0); drain(ev, 16);

    /* Modifier events: Ctrl down and up */
    kb(0x01, 0, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(KBD_KEY_CTRL, 1, ev, n), "ctrl down");
    kb(0x00, 0, 0, 0); n = drain(ev, 16); CHECK(last_key_pressed(KBD_KEY_CTRL, 0, ev, n), "ctrl up");

    /* Rollover report is ignored (no events, no state change) */
    uint8_t roll[8] = {0, 0, 1, 1, 1, 1, 1, 1};
    usb_hid_kbd_report(&K, roll, 8, now_ms, &sink, &C); n = drain(ev, 16); CHECK(n == 0, "rollover ignored (n=%d)", n);

    /* Auto-repeat: hold 'x', wait past the delay, expect repeats; release stops them */
    now_ms = 1000;
    kb(0, 0x1B, 0, 0); n = drain(ev, 16); CHECK(n == 1 && ev[0].key == 'x', "x pressed");
    now_ms = 1400; n = drain(ev, 16); CHECK(n == 0, "no repeat before 500 ms (n=%d)", n);
    now_ms = 1600; n = drain(ev, 16); CHECK(n >= 1 && ev[0].key == 'x' && ev[0].pressed, "repeat after 500 ms (n=%d)", n);
    kb(0, 0, 0, 0); drain(ev, 16);
    now_ms = 5000; n = drain(ev, 16); CHECK(n == 0, "repeats stop after key up (n=%d)", n);

    /* Mouse boot report: buttons, dx, dy (signed), optional wheel. */
    usb_hid_mouse_t M; collect_t mc; usb_hid_mouse_init(&M); mc = (collect_t){0};
    uint8_t m1[3] = {0x01, 5, (uint8_t)-5};
    CHECK(usb_hid_mouse_report(&M, m1, 3, &sink, &mc), "a 3-byte mouse report is accepted");
    CHECK(mc.rel_x == 5 && mc.rel_y == -5 && mc.btn_events == 1 && mc.last_btn == 0 && mc.last_down, "left button down and motion (dx=%d dy=%d)", mc.rel_x, mc.rel_y);
    uint8_t m2[3] = {0x00, 3, 2};
    usb_hid_mouse_report(&M, m2, 3, &sink, &mc);
    CHECK(mc.rel_x == 8 && mc.rel_y == -3 && mc.btn_events == 2 && !mc.last_down, "left button up, motion adds (dx=%d dy=%d)", mc.rel_x, mc.rel_y);
    uint8_t m3[4] = {0x06, 0, 0, (uint8_t)-1};
    usb_hid_mouse_report(&M, m3, 4, &sink, &mc);
    CHECK(mc.wheel == -1 && mc.btn_events == 4, "wheel and two more buttons (wheel=%d events=%d)", mc.wheel, mc.btn_events);
    uint8_t m4[2] = {0, 0};
    CHECK(!usb_hid_mouse_report(&M, m4, 2, &sink, &mc) && M.reports == 3, "a short mouse report is refused and not counted");
    uint8_t k4[4] = {0, 0, 0x04, 0};
    CHECK(!usb_hid_kbd_report(&K, k4, 4, now_ms, &sink, &C), "a short keyboard report is refused");

    /* Two keyboards must not disturb each other (the decoder used to keep one global state). */
    usb_hid_kbd_t K2; collect_t C2 = {0}; usb_hid_kbd_init(&K2);
    uint8_t ra[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};            /* keyboard 1 holds 'a' */
    uint8_t rb[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};            /* keyboard 2 holds 'b' */
    uint8_t rz[8] = {0};
    usb_hid_kbd_t KA; collect_t CA = {0}; usb_hid_kbd_init(&KA);
    usb_hid_kbd_report(&KA, ra, 8, now_ms, &sink, &CA);
    usb_hid_kbd_report(&K2, rb, 8, now_ms, &sink, &C2);
    usb_hid_kbd_report(&KA, rz, 8, now_ms, &sink, &CA);      /* keyboard 1 releases */
    CHECK(CA.n == 2 && CA.ev[0].key == 'a' && CA.ev[0].pressed && CA.ev[1].key == 'a' && !CA.ev[1].pressed,
          "keyboard 1 saw only its own press and release (n=%d)", CA.n);
    CHECK(C2.n == 1 && C2.ev[0].key == 'b' && C2.ev[0].pressed, "keyboard 2 still holds b and saw no release (n=%d)", C2.n);
    usb_hid_kbd_report(&K2, rz, 8, now_ms, &sink, &C2);
    CHECK(C2.n == 2 && C2.ev[1].key == 'b' && !C2.ev[1].pressed, "keyboard 2's release is its own");

    printf("%s: %d failure(s)\n", fails ? "FAILED" : "all HID decoder checks passed", fails);
    return fails != 0;
}
