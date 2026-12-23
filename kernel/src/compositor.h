/* compositor.h — blends off-screen layers into a back buffer and presents the changed parts.
 *
 * The desktop draws each window, the taskbar, the menus and the pointer into its own
 * off-screen surface (fb_target in fb.h). The compositor stacks those surfaces back to
 * front (the painter's algorithm), with per-pixel alpha, a per-layer opacity, a translucent
 * "glass" frame and a soft drop shadow, into a screen-sized back buffer, and copies only the
 * rectangles that changed (the damage list) to the framebuffer. The screen therefore never
 * shows a half-drawn frame, and moving a window or the pointer touches only the pixels it
 * covered before and covers now.
 *
 * Pixels are 0xAARRGGBB with straight (not premultiplied) alpha. The back buffer is opaque.
 * Integer arithmetic only: the kernel uses no floating point.
 */
#ifndef HELIX_COMPOSITOR_H
#define HELIX_COMPOSITOR_H

#include <stdbool.h>
#include <stdint.h>

#include "fb.h"

#define COMP_MAX_LAYERS 16
#define COMP_MAX_DAMAGE 16

typedef struct {
    int32_t x0, y0, x1, y1;          /* [x0, x1) x [y0, y1), screen pixels */
} comp_rect_t;

typedef struct {
    fb_surface_t surf;               /* the layer's pixels; only w x h of it are shown */
    int32_t x, y;                    /* screen position of the surface's top-left pixel */
    uint32_t w, h;                   /* shown size (at most surf.w x surf.h) */
    bool visible;
    bool opaque;                     /* every shown pixel has alpha 255: copied, not blended */
    uint8_t opacity;                 /* the whole layer, 255 = solid */
    uint8_t frame_alpha;             /* alpha for pixels outside the inner rectangle, 255 = solid */
    int32_t in_x, in_y;              /* the inner rectangle, relative to the layer (the */
    uint32_t in_w, in_h;             /*   window's client area, which stays solid) */
    uint8_t shadow_alpha;            /* darkest shadow, 0 = no shadow */
    uint8_t shadow_r;                /* blur radius in pixels */
    int8_t shadow_dy;                /* the shadow's offset downwards */
} comp_layer_t;

/* Start compositing a w x h screen: allocates the back buffer. False when the screen is not
 * 32-bit X8R8G8B8 or memory is short; the caller then draws straight to the screen. */
bool comp_init(uint32_t w, uint32_t h);
void comp_shutdown(void);
bool comp_active(void);

/* A surface of w x h pixels from the kernel heap, cleared to transparent. */
bool comp_surface_alloc(fb_surface_t *s, uint32_t w, uint32_t h);
void comp_surface_free(fb_surface_t *s);
/* Make the top-left w x h of a surface transparent (alpha 0). */
void comp_surface_clear(fb_surface_t *s, uint32_t w, uint32_t h);

/* The stack, bottom first. The compositor keeps the pointers, not copies: the caller owns
 * the layers and may move or change them, damaging what changed. */
void comp_set_stack(comp_layer_t *const *layers, int n);

/* Mark screen pixels as changed. comp_damage_layer marks everything the layer paints,
 * shadow included, as it is now: call it before and after moving or resizing a layer. */
void comp_damage(int32_t x, int32_t y, int32_t w, int32_t h);
void comp_damage_layer(const comp_layer_t *l);
void comp_damage_all(void);

/* The screen rectangle a layer paints, shadow included (empty when hidden). */
comp_rect_t comp_layer_extent(const comp_layer_t *l);

/* Compose every damaged rectangle into the back buffer and copy it to the screen, then clear
 * the damage list. Returns how many pixels were composed (0 when nothing had changed). */
uint64_t comp_render(void);

/* For the unit test and the `comp` statistics. */
int comp_damage_count(void);
comp_rect_t comp_damage_rect(int i);
const fb_surface_t *comp_back_buffer(void);

/* Straight-alpha "source over" for one pixel onto an opaque one, alpha 0..255. */
uint32_t comp_blend(uint32_t dst, uint32_t src, uint32_t alpha);

#endif /* HELIX_COMPOSITOR_H */
