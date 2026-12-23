/* fb.c — linear framebuffer text renderer with colour and a block cursor.
 *
 * Everything here is "dumb but correct": we compute the byte address of each
 * pixel from the framebuffer's pitch (bytes per scanline) and bit depth, then
 * write it directly. That is how every pre-3D OS console worked.
 *
 * The cursor is drawn as an underscore under the next character cell. Every
 * character write erases the cursor first, draws the glyph, then redraws the
 * cursor, so the cursor never smears.
 */
#include "fb.h"

#include <limine.h>

#include "font8x8.h" /* public-domain 8x8 font, const unsigned char [128][8] */
#include "virtio_gpu.h"

#define GLYPH_W 8u
#define GLYPH_H 8u
#define LINE_H  12u /* glyph height + 4px leading, so lines do not touch */
#define MARGIN_X 16u
#define MARGIN_Y 16u

static struct limine_framebuffer *g_fb;     /* where drawing goes: the screen, or a render target */
static struct limine_framebuffer *g_screen; /* the screen: the firmware framebuffer or g_virt */
static struct limine_framebuffer g_tgt;     /* an off-screen surface, described like a framebuffer */
static int64_t g_org_x, g_org_y;            /* screen position of the target's pixel (0, 0) */
static uint32_t g_alpha_bits;               /* OR-ed into pixels written to a target: opaque alpha */
static struct limine_framebuffer g_virt;    /* the virtio-gpu backing memory, described like a framebuffer */
static bool g_on_virtio;
static bool g_dirty;                        /* something changed since the last fb_present */
static size_t g_dx0, g_dy0, g_dx1, g_dy1;   /* the changed rectangle: [x0,x1) x [y0,y1) */
static size_t g_cursor_x;
static size_t g_cursor_y;
static uint32_t g_fg;
static uint32_t g_bg;
static bool g_cursor_drawn;
static bool g_graphics_mode;

void fb_init(struct limine_framebuffer *fb) {
    g_fb = fb;
    g_screen = fb;
    g_cursor_x = MARGIN_X;
    g_cursor_y = MARGIN_Y;
    g_cursor_drawn = false;
    g_fg = 0x00E0E0u;
    g_bg = 0x000000u;
    if (fb_ready()) {
        g_fg = fb_rgb(0xE0, 0xE0, 0xE0);
        g_bg = fb_rgb(0x00, 0x00, 0x00);
        fb_clear(g_bg);
    }
}

bool fb_ready(void) {
    return g_fb != NULL && g_fb->address != NULL;
}

void fb_set_colors(uint32_t fg, uint32_t bg) {
    g_fg = fg;
    g_bg = bg;
}

/* Scale one 8-bit channel into a field of `size` bits starting at `shift`.
 * The firmware describes channels with a bit width and a bit offset; we
 * respect both so we work on 32-bit XRGB, BGRX and 24-bit RGB alike. */
static uint32_t scale_channel(uint8_t value, uint8_t size, uint8_t shift) {
    if (size == 0) {
        return 0;
    }
    uint32_t max = (1u << size) - 1u;
    return (uint32_t)(((uint32_t)value * max) / 255u) << shift;
}

uint32_t fb_rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (!g_fb) {
        return 0;
    }
    return scale_channel(r, g_fb->red_mask_size, g_fb->red_mask_shift)
         | scale_channel(g, g_fb->green_mask_size, g_fb->green_mask_shift)
         | scale_channel(b, g_fb->blue_mask_size, g_fb->blue_mask_shift);
}

static void mark_dirty(size_t x, size_t y) {
    if (!g_dirty) {
        g_dx0 = x;
        g_dy0 = y;
        g_dx1 = x + 1;
        g_dy1 = y + 1;
        g_dirty = true;
        return;
    }
    if (x < g_dx0) g_dx0 = x;
    if (y < g_dy0) g_dy0 = y;
    if (x + 1 > g_dx1) g_dx1 = x + 1;
    if (y + 1 > g_dy1) g_dy1 = y + 1;
}

/* True while drawing goes to the screen itself (not a render target) and the screen is the
 * virtio-gpu backing, so changes must be recorded for fb_present. */
static bool track_dirty(void) {
    return g_on_virtio && g_fb == g_screen;
}

static void put_pixel(size_t x, size_t y, uint32_t color) {
    /* Callers pass screen coordinates; a render target sits at (g_org_x, g_org_y). A point left
     * of or above the target wraps to a huge value and is rejected like any off-target point. */
    x -= (size_t)g_org_x;
    y -= (size_t)g_org_y;
    if (x >= g_fb->width || y >= g_fb->height) {
        return;
    }
    color |= g_alpha_bits;
    if (track_dirty()) mark_dirty(x, y);
    size_t bytes_per_pixel = g_fb->bpp / 8u;
    uint8_t *pixel = (uint8_t *)g_fb->address
                   + y * g_fb->pitch
                   + x * bytes_per_pixel;
    for (size_t i = 0; i < bytes_per_pixel; i++) {
        pixel[i] = (uint8_t)(color >> (8u * i));
    }
}

/* Read a pixel back in the same packing put_pixel writes. Off-screen reads
 * return 0. The desktop uses this to save what is under the pointer. */
uint32_t fb_get_pixel(uint32_t x, uint32_t y) {
    size_t tx = (size_t)x - (size_t)g_org_x, ty = (size_t)y - (size_t)g_org_y;
    if (!fb_ready() || tx >= g_fb->width || ty >= g_fb->height) {
        return 0;
    }
    x = (uint32_t)tx;
    y = (uint32_t)ty;
    size_t bytes_per_pixel = g_fb->bpp / 8u;
    const uint8_t *pixel = (const uint8_t *)g_fb->address
                         + (size_t)y * g_fb->pitch
                         + (size_t)x * bytes_per_pixel;
    uint32_t color = 0;
    for (size_t i = 0; i < bytes_per_pixel; i++) {
        color |= (uint32_t)pixel[i] << (8u * i);
    }
    return color;
}

/* One colour channel of a packed framebuffer pixel, scaled to 0..255. */
static uint32_t channel8(uint32_t color, uint8_t size, uint8_t shift) {
    if (size == 0 || size > 16) return 0;
    uint32_t max = (1u << size) - 1u;
    return ((color >> shift) & max) * 255u / max;
}

/* Draws a w x h picture of straight-alpha B,G,R,A pixels at (x, y), blended over
 * what is already on screen. Transparent pixels leave the screen alone. */
void fb_blit_bgra(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t *px) {
    if (!fb_ready() || px == NULL) return;
    for (uint32_t j = 0; j < h; j++) {
        for (uint32_t i = 0; i < w; i++) {
            const uint8_t *s = px + 4u * (j * w + i);
            uint32_t a = s[3];
            if (a == 0) continue;
            uint32_t under = fb_get_pixel(x + i, y + j);
            uint32_t ur = channel8(under, g_fb->red_mask_size, g_fb->red_mask_shift);
            uint32_t ug = channel8(under, g_fb->green_mask_size, g_fb->green_mask_shift);
            uint32_t ub = channel8(under, g_fb->blue_mask_size, g_fb->blue_mask_shift);
            uint32_t r = (s[2] * a + ur * (255u - a)) / 255u;
            uint32_t g = (s[1] * a + ug * (255u - a)) / 255u;
            uint32_t b = (s[0] * a + ub * (255u - a)) / 255u;
            put_pixel(x + i, y + j, fb_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b));
        }
    }
}

void fb_clear(uint32_t color) {
    if (!fb_ready()) {
        return;
    }
    fb_fill_rect(0, 0, (uint32_t)g_fb->width, (uint32_t)g_fb->height, color);
    g_cursor_x = MARGIN_X;
    g_cursor_y = MARGIN_Y;
    g_cursor_drawn = false;
}

bool fb_present_rgb(const uint32_t *pixels, uint32_t width, uint32_t height) {
    if (!fb_ready() || pixels == NULL || width == 0 || height == 0 ||
        g_fb->bpp < 24) return false;

    /* Fit the image without distortion, then center it to produce black bars. */
    uint64_t out_w = g_fb->width;
    uint64_t out_h = (out_w * height) / width;
    if (out_h > g_fb->height) {
        out_h = g_fb->height;
        out_w = (out_h * width) / height;
    }
    if (out_w == 0 || out_h == 0) return false;
    uint64_t x0 = (g_fb->width - out_w) / 2;
    uint64_t y0 = (g_fb->height - out_h) / 2;

    /* Clear bars first, honoring firmware channel layout for the pixels. */
    uint32_t black = fb_rgb(0, 0, 0);
    for (uint64_t y = 0; y < g_fb->height; y++) {
        for (uint64_t x = 0; x < g_fb->width; x++) put_pixel(x, y, black);
    }
    for (uint64_t y = 0; y < out_h; y++) {
        uint32_t sy = (uint32_t)((y * height) / out_h);
        for (uint64_t x = 0; x < out_w; x++) {
            uint32_t sx = (uint32_t)((x * width) / out_w);
            uint32_t rgb = pixels[(size_t)sy * width + sx];
            uint32_t packed = fb_rgb((uint8_t)(rgb >> 16),
                                     (uint8_t)(rgb >> 8), (uint8_t)rgb);
            put_pixel(x0 + x, y0 + y, packed);
        }
    }
    g_graphics_mode = true;
    g_cursor_drawn = false;
    return true;
}

void fb_graphics_end(void) {
    g_graphics_mode = false;
    g_cursor_drawn = false;
    if (fb_ready()) fb_clear(g_bg);
}

/* Move the whole image up by one text row and blank the new bottom row. */
static void scroll_up(void) {
    size_t row_bytes = g_fb->pitch;
    size_t shift = LINE_H * row_bytes;
    size_t total = row_bytes * g_fb->height;
    uint8_t *base = (uint8_t *)g_fb->address;

    for (size_t i = 0; i + shift < total; i++) {
        base[i] = base[i + shift];
    }
    for (size_t i = total - shift; i < total; i++) {
        base[i] = 0;
    }
    if (g_on_virtio) {                    /* the whole screen moved */
        mark_dirty(0, 0);
        g_dx1 = g_fb->width;
        g_dy1 = g_fb->height;
    }
}

bool fb_use_virtio(void *pixels, uint32_t width, uint32_t height) {
    if (!fb_ready() || pixels == NULL || width == 0 || height == 0) return false;
    /* The backing uses 32-bit B8G8R8X8. Colours are already packed for the firmware
     * framebuffer, so the layouts must agree or every colour would change. */
    if (g_fb->bpp != 32 || g_fb->red_mask_size != 8 || g_fb->red_mask_shift != 16 ||
        g_fb->green_mask_size != 8 || g_fb->green_mask_shift != 8 ||
        g_fb->blue_mask_size != 8 || g_fb->blue_mask_shift != 0) {
        return false;
    }
    size_t cw = width < g_fb->width ? width : g_fb->width;
    size_t ch = height < g_fb->height ? height : g_fb->height;
    g_virt = *g_fb;
    g_virt.address = pixels;
    g_virt.width = width;
    g_virt.height = height;
    g_virt.pitch = (uint64_t)width * 4u;
    /* Keep what is on screen: copy the firmware framebuffer's rows across. */
    for (size_t y = 0; y < ch; y++) {
        const uint8_t *src = (const uint8_t *)g_fb->address + y * g_fb->pitch;
        uint8_t *dst = (uint8_t *)pixels + y * g_virt.pitch;
        for (size_t i = 0; i < cw * 4u; i++) dst[i] = src[i];
    }
    g_fb = &g_virt;
    g_screen = &g_virt;
    g_on_virtio = true;
    g_dirty = true;
    g_dx0 = 0;
    g_dy0 = 0;
    g_dx1 = width;
    g_dy1 = height;
    return true;
}

void fb_present(void) {
    /* Never re-enter: logging from here would draw text, which would present again. */
    static bool in_present;
    if (in_present || !g_on_virtio || !g_dirty) return;
    in_present = true;
    size_t x1 = g_dx1 > g_screen->width ? g_screen->width : g_dx1;
    size_t y1 = g_dy1 > g_screen->height ? g_screen->height : g_dy1;
    g_dirty = false;
    if (x1 > g_dx0 && y1 > g_dy0) {
        /* A failed flush leaves the rest of the picture as it was; the next change retries. */
        (void)virtio_gpu_present((uint32_t)g_dx0, (uint32_t)g_dy0,
                                 (uint32_t)(x1 - g_dx0), (uint32_t)(y1 - g_dy0));
    }
    in_present = false;
}

static void draw_cursor(void) {
    if (!fb_ready() || g_cursor_drawn) {
        return;
    }
    size_t y = g_cursor_y + GLYPH_H - 1;
    for (size_t x = 0; x < GLYPH_W; x++) {
        put_pixel(g_cursor_x + x, y, g_fg);
    }
    g_cursor_drawn = true;
}

static void erase_cursor(void) {
    if (!fb_ready() || !g_cursor_drawn) {
        return;
    }
    size_t y = g_cursor_y + GLYPH_H - 1;
    for (size_t x = 0; x < GLYPH_W; x++) {
        put_pixel(g_cursor_x + x, y, g_bg);
    }
    g_cursor_drawn = false;
}

static void newline(void) {
    erase_cursor();
    g_cursor_x = MARGIN_X;
    g_cursor_y += LINE_H;
    if (g_cursor_y + GLYPH_H > g_fb->height) {
        scroll_up();
        g_cursor_y -= LINE_H;
    }
}

static void putchar_raw(char c) {
    if (!fb_ready() || g_graphics_mode) {
        return;
    }

    erase_cursor();

    if (c == '\n') {
        newline();
        draw_cursor();
        return;
    }
    if (c == '\r') {
        g_cursor_x = MARGIN_X;
        draw_cursor();
        return;
    }
    if (c == '\b') {
        /* Like a terminal: move left, erase nothing. Programs that want to
         * delete a character send "\b \b", and the space does the erasing. */
        if (g_cursor_x > MARGIN_X) {
            g_cursor_x -= GLYPH_W;
        }
        draw_cursor();
        return;
    }

    if (g_cursor_x + GLYPH_W > g_fb->width) {
        newline();
    }

    unsigned char glyph = (unsigned char)c;
    if (glyph < 128) {
        for (size_t row = 0; row < GLYPH_H; row++) {
            unsigned char bits = font8x8_basic[glyph][row];
            for (size_t col = 0; col < GLYPH_W; col++) {
                uint32_t color = (bits & (1u << col)) ? g_fg : g_bg;
                put_pixel(g_cursor_x + col, g_cursor_y + row, color);
            }
        }
    }
    g_cursor_x += GLYPH_W;
    draw_cursor();
}

/* -- A small ANSI / VT100 subset (Helix glue, written for this tree) ---------------------------
 * Ring-3 programs write raw bytes through SYS_DEBUG_WRITE, and line editors such as linenoise move
 * the cursor and colour hints with escape sequences. A serial terminal understands them already;
 * this makes the framebuffer console do the same for the few that matter:
 *   ESC [ n C   cursor forward n     ESC [ n D   cursor back n     ESC [ K / ESC [ 0 K  erase to end of line
 *   ESC [ 2 K   erase the line       ESC [ ... m colours: 0 reset, 30-37 / 90-97 foreground,
 *                                    40-47 / 100-107 background, 39 / 49 default; 1 and 22 ignored.
 * Every other sequence is swallowed, so nothing ever prints as junk. The state machine follows the
 * parser diagram published for DEC ANSI terminals (https://vt100.net/emu/dec_ansi_parser); no code
 * was copied. Only the framebuffer sees this: kernel-shell colours reach it through fb_set_colors. */
#define CSI_MAX_PARAMS 8u
static unsigned g_esc_state;                  /* 0 plain, 1 after ESC, 2 inside "ESC [" */
static unsigned g_csi_param[CSI_MAX_PARAMS];
static unsigned g_csi_count;
static bool g_csi_digits;                     /* the current parameter has at least one digit */
static bool g_sgr_active;                     /* a colour was set: g_sgr_fg/bg hold the originals */
static uint32_t g_sgr_fg, g_sgr_bg;

static uint32_t ansi_rgb(unsigned idx, bool bright) {
    static const uint8_t normal[8][3] = {
        {0, 0, 0}, {205, 49, 49}, {13, 188, 121}, {229, 229, 16},
        {36, 114, 200}, {188, 63, 188}, {17, 168, 205}, {229, 229, 229}};
    static const uint8_t light[8][3] = {
        {102, 102, 102}, {241, 76, 76}, {35, 209, 139}, {245, 245, 67},
        {59, 142, 234}, {214, 112, 214}, {41, 184, 219}, {255, 255, 255}};
    const uint8_t *c = bright ? light[idx & 7u] : normal[idx & 7u];
    return fb_rgb(c[0], c[1], c[2]);
}

static void sgr_begin(void) {
    if (!g_sgr_active) {
        g_sgr_fg = g_fg;
        g_sgr_bg = g_bg;
        g_sgr_active = true;
    }
}

static void sgr_apply(unsigned code) {
    if (code == 0) {
        if (g_sgr_active) {
            g_fg = g_sgr_fg;
            g_bg = g_sgr_bg;
            g_sgr_active = false;
        }
    } else if (code >= 30 && code <= 37) {
        sgr_begin();
        g_fg = ansi_rgb(code - 30u, false);
    } else if (code >= 90 && code <= 97) {
        sgr_begin();
        g_fg = ansi_rgb(code - 90u, true);
    } else if (code >= 40 && code <= 47) {
        sgr_begin();
        g_bg = ansi_rgb(code - 40u, false);
    } else if (code >= 100 && code <= 107) {
        sgr_begin();
        g_bg = ansi_rgb(code - 100u, true);
    } else if (code == 39 && g_sgr_active) {
        g_fg = g_sgr_fg;
    } else if (code == 49 && g_sgr_active) {
        g_bg = g_sgr_bg;
    }                                         /* 1, 22 and the rest: ignored */
}

static void csi_finish(char final) {
    unsigned n = g_csi_count > 0 ? g_csi_param[0] : 0;
    erase_cursor();
    if (final == 'C' || final == 'D') {
        size_t cells = n == 0 ? 1u : n;
        size_t step = cells * GLYPH_W;
        if (final == 'C') {
            size_t room = g_fb->width > g_cursor_x + GLYPH_W ? g_fb->width - GLYPH_W - g_cursor_x : 0;
            g_cursor_x += step < room ? step : room;
        } else {
            size_t room = g_cursor_x > MARGIN_X ? g_cursor_x - MARGIN_X : 0;
            g_cursor_x -= step < room ? step : room;
        }
    } else if (final == 'K') {
        size_t x0 = n == 2 ? 0 : g_cursor_x;
        fb_fill_rect((uint32_t)x0, (uint32_t)g_cursor_y, (uint32_t)(g_fb->width - x0), LINE_H, g_bg);
    } else if (final == 'm') {
        if (g_csi_count == 0) sgr_apply(0);
        for (unsigned i = 0; i < g_csi_count; i++) sgr_apply(g_csi_param[i]);
    }
    draw_cursor();
}

/* True if `c` was part of an escape sequence and has been dealt with. */
static bool ansi_consume(char c) {
    if (g_esc_state == 0) {
        if (c != 0x1b) return false;
        g_esc_state = 1;
        return true;
    }
    if (g_esc_state == 1) {
        if (c == '[') {
            g_esc_state = 2;
            g_csi_count = 0;
            g_csi_digits = false;
            for (unsigned i = 0; i < CSI_MAX_PARAMS; i++) g_csi_param[i] = 0;
        } else {
            g_esc_state = 0;                  /* a bare ESC x: drop both */
        }
        return true;
    }
    if (c >= '0' && c <= '9') {
        if (g_csi_count == 0) g_csi_count = 1;
        if (!g_csi_digits) g_csi_digits = true;
        unsigned *v = &g_csi_param[g_csi_count - 1];
        if (*v < 1000u) *v = *v * 10u + (unsigned)(c - '0');
    } else if (c == ';') {
        if (g_csi_count == 0) g_csi_count = 1;     /* an empty first parameter counts */
        if (g_csi_count < CSI_MAX_PARAMS) g_csi_count++;
        g_csi_digits = false;
    } else if (c >= 0x40 && c <= 0x7e) {          /* the final byte ends the sequence */
        g_esc_state = 0;
        if (fb_ready() && !g_graphics_mode) csi_finish(c);
    } else if (c < 0x20 || c > 0x3f) {
        g_esc_state = 0;                          /* malformed: give up on it */
    }                                             /* '?', '<' etc. private markers: skipped */
    return true;
}

void fb_putchar(char c) {
    if (ansi_consume(c)) {
        fb_present();
        return;
    }
    putchar_raw(c);
    fb_present();                   /* the shell echoes each key: show it now */
}

void fb_write(const char *s) {
    for (; *s != '\0'; s++) {
        fb_putchar(*s);
    }
}

void fb_backspace(void) {
    if (!fb_ready() || g_graphics_mode) {
        return;
    }
    erase_cursor();
    if (g_cursor_x > MARGIN_X) {
        g_cursor_x -= GLYPH_W;
        /* Blank the cell we just left. */
        for (size_t row = 0; row < GLYPH_H; row++) {
            for (size_t col = 0; col < GLYPH_W; col++) {
                put_pixel(g_cursor_x + col, g_cursor_y + row, g_bg);
            }
        }
    }
    draw_cursor();
    fb_present();                   /* like fb_putchar: show the change now */
}

bool fb_get_info(uint64_t *width, uint64_t *height, uint64_t *bpp) {
    if (!fb_ready()) {
        return false;
    }
    if (width) {
        *width = g_fb->width;
    }
    if (height) {
        *height = g_fb->height;
    }
    if (bpp) {
        *bpp = g_fb->bpp;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Graphics primitives for the desktop (desktop.c).                    */
/* ------------------------------------------------------------------ */

/* Stop the text console from drawing while a program owns the screen. */
void fb_graphics_begin(void) {
    g_graphics_mode = true;
    g_cursor_drawn = false;
}

/* The screen's size, also while a render target is selected: layout code asks for it. */
uint32_t fb_width(void) {
    return fb_ready() ? (uint32_t)g_screen->width : 0;
}

uint32_t fb_height(void) {
    return fb_ready() ? (uint32_t)g_screen->height : 0;
}

bool fb_is_xrgb8888(void) {
    return fb_ready() && g_screen->bpp == 32 &&
           g_screen->red_mask_size == 8 && g_screen->red_mask_shift == 16 &&
           g_screen->green_mask_size == 8 && g_screen->green_mask_shift == 8 &&
           g_screen->blue_mask_size == 8 && g_screen->blue_mask_shift == 0;
}

void fb_target(const fb_surface_t *s, int32_t ox, int32_t oy) {
    if (s == NULL || s->px == NULL || !fb_is_xrgb8888()) {
        g_fb = g_screen;
        g_org_x = 0;
        g_org_y = 0;
        g_alpha_bits = 0;
        return;
    }
    g_tgt = *g_screen;                   /* same pixel layout, so fb_rgb colours still apply */
    g_tgt.address = s->px;
    g_tgt.width = s->w;
    g_tgt.height = s->h;
    g_tgt.pitch = (uint64_t)s->stride * 4u;
    g_tgt.bpp = 32;
    g_fb = &g_tgt;
    g_org_x = ox;
    g_org_y = oy;
    g_alpha_bits = 0xFF000000u;          /* what is drawn is opaque; untouched pixels stay clear */
}

void fb_copy_to_screen(const fb_surface_t *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!fb_is_xrgb8888() || s == NULL || s->px == NULL) return;
    size_t sw = g_screen->width < s->w ? g_screen->width : s->w;
    size_t sh = g_screen->height < s->h ? g_screen->height : s->h;
    if (x >= sw || y >= sh || w == 0 || h == 0) return;
    size_t x1 = (size_t)x + w, y1 = (size_t)y + h;
    if (x1 > sw) x1 = sw;
    if (y1 > sh) y1 = sh;
    for (size_t j = y; j < y1; j++) {
        uint32_t *dst = (uint32_t *)((uint8_t *)g_screen->address + j * g_screen->pitch);
        const uint32_t *src = s->px + j * s->stride;
        /* Whole rows of 32-bit stores: the screen only ever sees finished pixels. */
        __builtin_memcpy(&dst[x], &src[x], (x1 - x) * 4u);
    }
    if (g_on_virtio) {
        mark_dirty(x, y);
        mark_dirty(x1 - 1, y1 - 1);
    }
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (!fb_ready() || w == 0 || h == 0) {
        return;
    }
    /* Clip in signed 64-bit target coordinates, so a box that starts left of or above a render
     * target still paints the part that lies on it. */
    int64_t fw = (int64_t)g_fb->width, fh = (int64_t)g_fb->height;
    int64_t sx0 = (int64_t)x - g_org_x, sy0 = (int64_t)y - g_org_y;
    int64_t sx1 = sx0 + w, sy1 = sy0 + h;
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 > fw) sx1 = fw;
    if (sy1 > fh) sy1 = fh;
    if (sx0 >= sx1 || sy0 >= sy1) {
        return;
    }
    x = (uint32_t)sx0;
    y = (uint32_t)sy0;
    size_t x1 = (size_t)sx1;
    size_t y1 = (size_t)sy1;
    color |= g_alpha_bits;
    if (track_dirty()) {                /* one rectangle, not one update per pixel */
        mark_dirty(x, y);
        mark_dirty(x1 - 1, y1 - 1);
    }
    size_t bytes_per_pixel = g_fb->bpp / 8u;
    for (size_t j = y; j < y1; j++) {
        uint8_t *row = (uint8_t *)g_fb->address + j * g_fb->pitch + (size_t)x * bytes_per_pixel;
        if (bytes_per_pixel == 4) {
            for (size_t i = x; i < x1; i++, row += 4) {
                __builtin_memcpy(row, &color, 4);
            }
        } else {
            for (size_t i = x; i < x1; i++) {
                for (size_t b = 0; b < bytes_per_pixel; b++) {
                    *row++ = (uint8_t)(color >> (8u * b));
                }
            }
        }
    }
}

/* Draw one 8x8 glyph per character, left to right. With `opaque` false only the
 * set pixels are drawn, so text can sit on a coloured background. */
/* A wallpaper drawn once and copied to the screen on each frame, so redrawing the desktop does
 * not recompute every pixel. The cache is rebuilt only when the screen size or the wallpaper
 * spec changes. */
#define WALL_CAP (1280u * 800u)
static uint32_t g_wall[WALL_CAP];
static bool g_wall_ready;
static const struct limine_framebuffer *g_wall_fb;   /* the screen whose pixel layout the cache uses */
static uint32_t g_wall_w, g_wall_h;
static fb_wall_t g_wall_spec;

/* Linear blend of two 0xRRGGBB-packed colours; t runs 0..n (n > 0), so t == n gives b. */
static uint32_t wall_mix(uint32_t a, uint32_t b, uint32_t t, uint32_t n) {
    if (n == 0) n = 1;
    int out[3];
    for (int i = 0; i < 3; i++) {
        int sa = (int)((a >> (16 - 8 * i)) & 0xFFu);
        int sb = (int)((b >> (16 - 8 * i)) & 0xFFu);
        out[i] = sa + (sb - sa) * (int)t / (int)n;
    }
    return fb_rgb((uint8_t)out[0], (uint8_t)out[1], (uint8_t)out[2]);
}

/* The colour at position t (0..255) along a gradient of 2 to 4 stops. The stops are spread
 * evenly: with three stops, 0 is the first, 128 the middle and 255 the last. */
static uint32_t wall_at(const fb_wall_t *w, uint32_t t) {
    uint32_t n = w->count;
    if (n < 2u) return fb_rgb((uint8_t)(w->stops[0] >> 16), (uint8_t)(w->stops[0] >> 8),
                              (uint8_t)w->stops[0]);
    uint32_t scaled = t * (n - 1u);              /* 0 .. 255 * (n - 1) */
    uint32_t i = scaled / 255u;
    if (i > n - 2u) i = n - 2u;                  /* t == 255 lands on the last segment's end */
    uint32_t frac = scaled - i * 255u;           /* 0 .. 255 within segment i */
    return wall_mix(w->stops[i], w->stops[i + 1u], frac, 255u);
}

/* Position of pixel (x, y) on the wallpaper, 0..255. Vertical runs top to bottom; diagonal runs
 * from the top-left corner to the bottom-right. Integer arithmetic only (no floating point). */
static uint32_t wall_pos(const fb_wall_t *w, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (w->dir == FB_WALL_DIAGONAL) {
        uint32_t span = (width - 1u) + (height - 1u);
        return span == 0u ? 0u : (x + y) * 255u / span;
    }
    return height <= 1u ? 0u : y * 255u / (height - 1u);
}

static bool wall_same(const fb_wall_t *a, const fb_wall_t *b) {
    if (a->dir != b->dir || a->count != b->count) return false;
    for (uint32_t i = 0; i < a->count; i++) {
        if (a->stops[i] != b->stops[i]) return false;
    }
    return true;
}

bool fb_draw_wallpaper_spec(const fb_wall_t *spec) {
    if (!fb_ready() || g_fb->bpp != 32 || spec == NULL) return false;
    if (spec->count < 1u || spec->count > FB_WALL_MAX_STOPS) return false;
    uint32_t w = (uint32_t)g_fb->width, h = (uint32_t)g_fb->height;
    if ((size_t)w * h > WALL_CAP) return false;
    if (!g_wall_ready || g_wall_fb != g_screen || g_wall_w != w || g_wall_h != h ||
        !wall_same(&g_wall_spec, spec)) {
        if (spec->dir == FB_WALL_VERTICAL) {
            /* A vertical gradient is the same along each row: compute the colour once per row,
             * not once per pixel. Under software emulation (no KVM) the per-pixel form is slow. */
            for (uint32_t y = 0; y < h; y++) {
                uint32_t c = wall_at(spec, wall_pos(spec, 0u, y, w, h));
                for (uint32_t x = 0; x < w; x++) g_wall[(size_t)y * w + x] = c;
            }
        } else {
            for (uint32_t y = 0; y < h; y++) {
                for (uint32_t x = 0; x < w; x++) {
                    g_wall[(size_t)y * w + x] = wall_at(spec, wall_pos(spec, x, y, w, h));
                }
            }
        }
        g_wall_ready = true;
        g_wall_fb = g_screen;
        g_wall_w = w;
        g_wall_h = h;
        g_wall_spec = *spec;
    }
    for (uint32_t y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)g_fb->address + (size_t)y * g_fb->pitch);
        const uint32_t *src = &g_wall[(size_t)y * w];
        for (uint32_t x = 0; x < w; x++) row[x] = src[x] | g_alpha_bits;
    }
    if (track_dirty()) {
        mark_dirty(0, 0);
        g_dx1 = w;
        g_dy1 = h;
    }
    return true;
}

/* The original two-colour vertical gradient, kept for callers that pass just two colours. */
bool fb_draw_wallpaper(uint32_t top_rgb, uint32_t bottom_rgb) {
    fb_wall_t spec = { FB_WALL_VERTICAL, 2u, { top_rgb, bottom_rgb, 0u, 0u } };
    return fb_draw_wallpaper_spec(&spec);
}

void fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t fg, uint32_t bg, bool opaque) {
    if (!fb_ready()) {
        return;
    }
    for (; *s != '\0'; s++, x += GLYPH_W) {
        unsigned char glyph = (unsigned char)*s;
        if (glyph >= 128) {
            glyph = '?';
        }
        for (uint32_t row = 0; row < GLYPH_H; row++) {
            unsigned char bits = font8x8_basic[glyph][row];
            for (uint32_t col = 0; col < GLYPH_W; col++) {
                if (bits & (1u << col)) {
                    put_pixel((size_t)x + col, (size_t)y + row, fg);
                } else if (opaque) {
                    put_pixel((size_t)x + col, (size_t)y + row, bg);
                }
            }
        }
    }
}
