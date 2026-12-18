/* usb_hid.c — decode USB HID boot-protocol reports into input events.
 *
 * Keyboards send the state of every key on each change, not press/release
 * events. So each report is compared with the previous one:
 *   a usage that is newly present is a press, one that disappeared is a release.
 * We remember what each usage produced when it was pressed, so the release
 * matches the press even if Shift was let go in between.
 *
 * Boot keyboards do not auto-repeat, so we repeat held keys in software, using
 * the same timing a PC BIOS uses (about 500 ms delay, then about 30 per second).
 *
 * All state lives in a usb_hid_kbd_t / usb_hid_mouse_t that the caller owns, one per interface,
 * so two keyboards cannot disturb each other's key state. (It used to be a set of file-scope
 * variables shared by every device.) The decoder has no kernel dependencies: events leave through
 * a usb_hid_sink_t and the clock comes in as an argument, so tests/usb-hid-unit.c can drive it.
 */
#include "usb_hid.h"

#define HID_KEY_ERROR_ROLLOVER 0x01u
#define REPEAT_DELAY_MS 500u
#define REPEAT_PERIOD_MS 33u

/* HID modifier byte bits. */
#define MOD_LCTRL 0x01u
#define MOD_LSHIFT 0x02u
#define MOD_LALT 0x04u
#define MOD_RCTRL 0x10u
#define MOD_RSHIFT 0x20u
#define MOD_RALT 0x40u

/* Printable keys follow the US layout, like the PS/2 driver. Letters honour
 * Caps Lock and Shift together; punctuation only honours Shift. */
static int usage_to_key(uint8_t usage, bool shift, bool caps) {
    if (usage >= 0x04 && usage <= 0x1D) {
        char c = (char)('a' + (usage - 0x04));
        bool upper = shift != caps;
        return upper ? c - ('a' - 'A') : c;
    }
    static const char digits_plain[] = "1234567890";
    static const char digits_shift[] = "!@#$%^&*()";
    if (usage >= 0x1E && usage <= 0x27) {
        return shift ? digits_shift[usage - 0x1E] : digits_plain[usage - 0x1E];
    }
    switch (usage) {
        case 0x28: return '\n';                 /* Enter: same as the PS/2 path */
        case 0x29: return KBD_KEY_ESCAPE;
        case 0x2A: return 0x7F;                 /* Backspace */
        case 0x2B: return '\t';
        case 0x2C: return ' ';
        case 0x2D: return shift ? '_' : '-';
        case 0x2E: return shift ? '+' : '=';
        case 0x2F: return shift ? '{' : '[';
        case 0x30: return shift ? '}' : ']';
        case 0x31: return shift ? '|' : '\\';
        case 0x33: return shift ? ':' : ';';
        case 0x34: return shift ? '"' : '\'';
        case 0x35: return shift ? '~' : '`';
        case 0x36: return shift ? '<' : ',';
        case 0x37: return shift ? '>' : '.';
        case 0x38: return shift ? '?' : '/';
        case 0x4A: return KBD_KEY_HOME;
        case 0x4B: return KBD_KEY_PAGE_UP;
        case 0x4C: return KBD_KEY_DELETE;
        case 0x4D: return KBD_KEY_END;
        case 0x4E: return KBD_KEY_PAGE_DOWN;
        case 0x4F: return KBD_KEY_RIGHT;
        case 0x50: return KBD_KEY_LEFT;
        case 0x51: return KBD_KEY_DOWN;
        case 0x52: return KBD_KEY_UP;
        default: return 0;                      /* function keys etc. not mapped yet */
    }
}

static bool contains(const uint8_t *list, uint8_t usage) {
    for (unsigned i = 0; i < 6; i++)
        if (list[i] == usage) return true;
    return false;
}

static void handle_modifiers(usb_hid_kbd_t *k, uint8_t mods, const usb_hid_sink_t *sink, void *ctx) {
    /* Announce a modifier only when the pair as a whole changes (left or right). */
    bool shift_before = (k->prev_mods & (MOD_LSHIFT | MOD_RSHIFT)) != 0;
    bool shift_now = (mods & (MOD_LSHIFT | MOD_RSHIFT)) != 0;
    bool ctrl_before = (k->prev_mods & (MOD_LCTRL | MOD_RCTRL)) != 0;
    bool ctrl_now = (mods & (MOD_LCTRL | MOD_RCTRL)) != 0;
    bool alt_before = (k->prev_mods & (MOD_LALT | MOD_RALT)) != 0;
    bool alt_now = (mods & (MOD_LALT | MOD_RALT)) != 0;
    if (shift_before != shift_now) sink->key(ctx, KBD_KEY_SHIFT, shift_now);
    if (ctrl_before != ctrl_now) sink->key(ctx, KBD_KEY_CTRL, ctrl_now);
    if (alt_before != alt_now) sink->key(ctx, KBD_KEY_ALT, alt_now);
    k->prev_mods = mods;
}

void usb_hid_kbd_init(usb_hid_kbd_t *k) {
    unsigned char *p = (unsigned char *)k;
    for (size_t i = 0; i < sizeof *k; i++) p[i] = 0;
}

bool usb_hid_kbd_report(usb_hid_kbd_t *k, const uint8_t *report, size_t length, uint64_t now_ms,
                        const usb_hid_sink_t *sink, void *ctx) {
    if (k == NULL || report == NULL || sink == NULL || sink->key == NULL) return false;
    if (length < 8) return false;
    k->reports++;
    /* All six key slots filled with 0x01 means the keyboard lost track of its
     * keys (rollover). Ignore the report; the next normal one resynchronises. */
    bool rollover = true;
    for (unsigned i = 2; i < 8; i++)
        if (report[i] != HID_KEY_ERROR_ROLLOVER) rollover = false;
    if (rollover) return true;

    uint8_t mods = report[0];
    handle_modifiers(k, mods, sink, ctx);
    bool shift = (mods & (MOD_LSHIFT | MOD_RSHIFT)) != 0;

    /* Releases: usages that were held and are gone now. */
    for (unsigned i = 0; i < 6; i++) {
        uint8_t usage = k->prev_keys[i];
        if (usage == 0 || contains(&report[2], usage)) continue;
        int key = k->produced[usage];
        k->produced[usage] = 0;
        if (key != 0) sink->key(ctx, key, false);
        if (k->repeat_usage == usage) k->repeat_usage = 0;
    }
    /* Presses: usages that are new. */
    for (unsigned i = 0; i < 6; i++) {
        uint8_t usage = report[2 + i];
        if (usage == 0 || contains(k->prev_keys, usage)) continue;
        if (usage == 0x39) {                       /* Caps Lock toggles on press */
            k->caps_lock = !k->caps_lock;
            continue;
        }
        int key = usage_to_key(usage, shift, k->caps_lock);
        if (key == 0) continue;
        k->produced[usage] = key;
        sink->key(ctx, key, true);
        k->repeat_usage = usage;
        k->repeat_key = key;
        k->repeat_at = now_ms + REPEAT_DELAY_MS;
    }
    for (unsigned i = 0; i < 6; i++) k->prev_keys[i] = report[2 + i];
    if (k->repeat_usage != 0 && !contains(report + 2, k->repeat_usage)) k->repeat_usage = 0;
    return true;
}

void usb_hid_kbd_tick(usb_hid_kbd_t *k, uint64_t now_ms, const usb_hid_sink_t *sink, void *ctx) {
    if (k == NULL || sink == NULL || sink->key == NULL) return;
    /* Repeat only while the key is still held in the latest report. */
    if (k->repeat_usage != 0 && now_ms >= k->repeat_at) {
        sink->key(ctx, k->repeat_key, true);
        k->repeat_at = now_ms + REPEAT_PERIOD_MS;
    }
}

void usb_hid_mouse_init(usb_hid_mouse_t *m) {
    m->buttons = 0;
    m->reports = 0;
}

bool usb_hid_mouse_report(usb_hid_mouse_t *m, const uint8_t *report, size_t length,
                          const usb_hid_sink_t *sink, void *ctx) {
    if (m == NULL || report == NULL || sink == NULL || length < 3) return false;
    m->reports++;
    uint8_t buttons = (uint8_t)(report[0] & 0x07u);
    int dx = (int8_t)report[1];
    int dy = (int8_t)report[2];
    int wheel = length >= 4 ? (int8_t)report[3] : 0;
    if (sink->rel != NULL) {
        if (dx != 0) sink->rel(ctx, USB_HID_REL_X, dx);
        if (dy != 0) sink->rel(ctx, USB_HID_REL_Y, dy);
        if (wheel != 0) sink->rel(ctx, USB_HID_REL_WHEEL, wheel);
    }
    uint8_t changed = (uint8_t)(buttons ^ m->buttons);
    for (unsigned b = 0; b < 3; b++) {
        if ((changed & (1u << b)) && sink->button != NULL) sink->button(ctx, b, (buttons >> b) & 1u);
    }
    m->buttons = buttons;
    return true;
}
