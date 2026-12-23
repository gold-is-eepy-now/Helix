/* fb.h — linear framebuffer text console with colour and a cursor. */
#ifndef HELIX_FB_H
#define HELIX_FB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct limine_framebuffer;

/* Attach to a Limine framebuffer and reset the text cursor. */
void fb_init(struct limine_framebuffer *fb);

/* True once a usable framebuffer has been attached. */
bool fb_ready(void);

/* Pack 8-bit R/G/B into whatever pixel format the firmware gave us. */
uint32_t fb_rgb(uint8_t r, uint8_t g, uint8_t b);

/* Set the colours used by subsequent writes (packed with fb_rgb). */
void fb_set_colors(uint32_t fg, uint32_t bg);

/* Fill the whole screen with one packed colour and home the cursor. */
void fb_clear(uint32_t color);

/* Alpha-blended picture: w x h straight-alpha B,G,R,A pixels at (x, y). */
void fb_blit_bgra(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t *px);

/* Present packed 0x00RRGGBB pixels, scaling them to fit while preserving the
 * source aspect ratio. This switches the framebuffer into graphics mode and
 * disables text cursor updates until fb_graphics_end(). */
bool fb_present_rgb(const uint32_t *pixels, uint32_t width, uint32_t height);
void fb_graphics_end(void);

/* Draw into the virtio-gpu backing memory (pixels, width x height, 32-bit) instead of the
 * firmware framebuffer. The current contents are copied across. False when the firmware
 * framebuffer is not in the 32-bit B8G8R8 layout the backing uses. */
bool fb_use_virtio(void *pixels, uint32_t width, uint32_t height);

/* Send the changed part of the drawing to the screen. Does nothing unless fb_use_virtio
 * is in effect or nothing changed. Called after each batch of drawing. */
void fb_present(void);

/* Draw a NUL-terminated string / one character at the cursor. */
void fb_write(const char *s);
void fb_putchar(char c);

/* Rub out the previous character (does nothing at the start of a line). */
void fb_backspace(void);

/* Report the framebuffer geometry. Returns false if there is no framebuffer. */
bool fb_get_info(uint64_t *width, uint64_t *height, uint64_t *bpp);

/* Graphics for the desktop. fb_graphics_begin silences the text console; the
 * caller ends it with fb_graphics_end, which clears the screen for text again. */
void fb_graphics_begin(void);
uint32_t fb_width(void);
uint32_t fb_height(void);
void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
uint32_t fb_get_pixel(uint32_t x, uint32_t y);
void fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t fg, uint32_t bg, bool opaque);
/* Fill the screen with a vertical gradient (0xRRGGBB colours). The gradient is cached
 * and copied, so repeated calls are cheap. False if the screen cannot use the cache. */
bool fb_draw_wallpaper(uint32_t top_rgb, uint32_t bottom_rgb);

/* A wallpaper spec: 2 to 4 colour stops (0xRRGGBB), laid out vertically or diagonally. */
#define FB_WALL_MAX_STOPS 4u
typedef enum { FB_WALL_VERTICAL, FB_WALL_DIAGONAL } fb_wall_dir_t;
typedef struct {
    fb_wall_dir_t dir;
    uint32_t count;                    /* how many of stops[] are used */
    uint32_t stops[FB_WALL_MAX_STOPS];
} fb_wall_t;
/* Draw a wallpaper from a spec. The result is cached; false if the screen cannot use the cache. */
bool fb_draw_wallpaper_spec(const fb_wall_t *spec);

/* Render targets. An fb_surface_t is an off-screen 32-bit picture: px holds h rows of
 * `stride` pixels, w of each used, packed 0xAARRGGBB (alpha in the top byte). While a target
 * is selected with fb_target, every drawing call above (fill, text, blit, wallpaper,
 * get_pixel) goes to it instead of the screen. Callers keep using screen coordinates: the
 * target's pixel (0, 0) stands for screen point (ox, oy). Pixels drawn are given alpha 0xFF;
 * pixels not drawn keep whatever alpha they had, so a cleared surface stays transparent
 * outside what was painted (round window corners). fb_target(NULL, 0, 0) goes back to the
 * screen. fb_width/fb_height still report the screen. Targets need the screen in 32-bit
 * X8R8G8B8 (fb_is_xrgb8888); otherwise fb_target leaves drawing on the screen. */
typedef struct {
    uint32_t *px;
    uint32_t w, h;          /* the drawable size */
    uint32_t stride;        /* pixels from one row to the next */
} fb_surface_t;

bool fb_is_xrgb8888(void);
void fb_target(const fb_surface_t *s, int32_t ox, int32_t oy);
/* Copy the rectangle (x, y, w, h) of a screen-sized surface to the same place on the screen,
 * row by row. Used by the compositor to present its back buffer. */
void fb_copy_to_screen(const fb_surface_t *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h);

#endif /* HELIX_FB_H */
