/* compositor.c — back-to-front layer composition with damage tracking (see compositor.h).
 *
 * How a frame is made:
 *  1. Whoever changes something on screen calls comp_damage*() with the screen rectangle
 *     that changed. Rectangles that overlap or touch are merged into one, and when the
 *     list is full the pair whose union grows the least is merged (a bounded damage list,
 *     the scheme X11's Damage extension and most toolkits use in some form).
 *  2. comp_render() rebuilds each damaged rectangle in the back buffer from scratch: for
 *     every layer, bottom first, it darkens the pixels under the layer's drop shadow, then
 *     blends the layer's own pixels over the result ("source over", Porter and Duff 1984).
 *  3. The finished rectangle is copied to the framebuffer in whole rows. The screen never
 *     sees an unfinished frame, so nothing flickers while windows move.
 *
 * The drop shadow is a box-blurred rectangle. Blurring a rectangle with a box filter is
 * separable: the shadow's strength at a pixel is the product of how much of the filter's
 * width overlaps the rectangle horizontally and vertically. That gives a soft edge with no
 * blur pass and no extra memory.
 */
#include "compositor.h"

#include <stddef.h>

#include "heap.h"

static fb_surface_t g_back;                    /* the screen as composed so far */
static bool g_active;
static comp_layer_t *const *g_stack;
static int g_stack_n;
static comp_layer_t *g_stack_copy[COMP_MAX_LAYERS];
static comp_rect_t g_damage[COMP_MAX_DAMAGE];
static int g_damage_n;

/* ------------------------------------------------------------------ */
/* Pixel arithmetic                                                    */
/* ------------------------------------------------------------------ */

/* a * b / 255, rounded, for a and b in 0..255. The add-and-shift form of the division by 255
 * is exact over this range (Jim Blinn, "Three Wrongs Make a Right", 1995). */
static uint32_t mul255(uint32_t a, uint32_t b) {
    uint32_t t = a * b + 128u;
    return (t + (t >> 8)) >> 8;
}

uint32_t comp_blend(uint32_t dst, uint32_t src, uint32_t alpha) {
    if (alpha == 0) return dst | 0xFF000000u;
    if (alpha >= 255) return src | 0xFF000000u;
    /* Red and blue are blended together in one 32-bit multiply, green in another: each channel
     * times at most 256 fits in 16 bits, so the channels do not run into each other. */
    uint32_t a = alpha + (alpha >> 7);         /* 0..255 -> 0..256, so 255 stays exact */
    uint32_t na = 256u - a;
    uint32_t rb = (((src & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * na) >> 8) & 0x00FF00FFu;
    uint32_t g = (((src & 0x0000FF00u) * a + (dst & 0x0000FF00u) * na) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}

/* ------------------------------------------------------------------ */
/* Rectangles and the damage list                                      */
/* ------------------------------------------------------------------ */

static bool rect_empty(comp_rect_t r) { return r.x0 >= r.x1 || r.y0 >= r.y1; }

static comp_rect_t rect_isect(comp_rect_t a, comp_rect_t b) {
    comp_rect_t r = {
        a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0,
        a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1,
    };
    return r;
}

static comp_rect_t rect_union(comp_rect_t a, comp_rect_t b) {
    comp_rect_t r = {
        a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
        a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1,
    };
    return r;
}

static int64_t rect_area(comp_rect_t r) {
    return rect_empty(r) ? 0 : (int64_t)(r.x1 - r.x0) * (r.y1 - r.y0);
}

/* Overlapping or sharing an edge: merging such a pair never composes a pixel twice. */
static bool rect_touch(comp_rect_t a, comp_rect_t b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

static void damage_add(comp_rect_t r) {
    comp_rect_t screen = { 0, 0, (int32_t)g_back.w, (int32_t)g_back.h };
    r = rect_isect(r, screen);
    if (rect_empty(r)) return;
    /* Fold in every rectangle the new one touches; a union can touch more, so start over. */
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < g_damage_n; i++) {
            if (!rect_touch(g_damage[i], r)) continue;
            r = rect_union(g_damage[i], r);
            g_damage[i] = g_damage[--g_damage_n];
            merged = true;
            break;
        }
    }
    if (g_damage_n == COMP_MAX_DAMAGE) {
        /* Full: merge with the rectangle whose union with it wastes the fewest pixels. */
        int best = 0;
        int64_t best_cost = -1;
        for (int i = 0; i < g_damage_n; i++) {
            comp_rect_t u = rect_union(g_damage[i], r);
            int64_t cost = rect_area(u) - rect_area(g_damage[i]) - rect_area(r);
            if (best_cost < 0 || cost < best_cost) {
                best_cost = cost;
                best = i;
            }
        }
        r = rect_union(g_damage[best], r);
        g_damage[best] = g_damage[--g_damage_n];
        damage_add(r);                         /* the bigger union may touch others now */
        return;
    }
    g_damage[g_damage_n++] = r;
}

void comp_damage(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_active || w <= 0 || h <= 0) return;
    comp_rect_t r = { x, y, x + w, y + h };
    damage_add(r);
}

comp_rect_t comp_layer_extent(const comp_layer_t *l) {
    comp_rect_t r = { 0, 0, 0, 0 };
    if (l == NULL || !l->visible || l->w == 0 || l->h == 0) return r;
    r.x0 = l->x;
    r.y0 = l->y;
    r.x1 = l->x + (int32_t)l->w;
    r.y1 = l->y + (int32_t)l->h;
    if (l->shadow_alpha != 0 && l->shadow_r != 0) {
        comp_rect_t s = { r.x0 - l->shadow_r, r.y0 + l->shadow_dy - l->shadow_r,
                          r.x1 + l->shadow_r, r.y1 + l->shadow_dy + l->shadow_r };
        r = rect_union(r, s);
    }
    return r;
}

void comp_damage_layer(const comp_layer_t *l) {
    if (!g_active) return;
    comp_rect_t r = comp_layer_extent(l);
    if (!rect_empty(r)) damage_add(r);
}

void comp_damage_all(void) {
    if (!g_active) return;
    g_damage_n = 0;
    comp_rect_t r = { 0, 0, (int32_t)g_back.w, (int32_t)g_back.h };
    damage_add(r);
}

int comp_damage_count(void) { return g_damage_n; }

comp_rect_t comp_damage_rect(int i) {
    comp_rect_t none = { 0, 0, 0, 0 };
    return (i >= 0 && i < g_damage_n) ? g_damage[i] : none;
}

const fb_surface_t *comp_back_buffer(void) { return g_active ? &g_back : NULL; }

/* ------------------------------------------------------------------ */
/* Surfaces                                                            */
/* ------------------------------------------------------------------ */

bool comp_surface_alloc(fb_surface_t *s, uint32_t w, uint32_t h) {
    s->px = NULL;
    s->w = s->h = s->stride = 0;
    if (w == 0 || h == 0) return false;
    uint32_t *px = kzalloc((size_t)w * h * 4u);
    if (px == NULL) return false;
    s->px = px;
    s->w = w;
    s->h = h;
    s->stride = w;
    return true;
}

void comp_surface_free(fb_surface_t *s) {
    if (s->px != NULL) kfree(s->px);
    s->px = NULL;
    s->w = s->h = s->stride = 0;
}

void comp_surface_clear(fb_surface_t *s, uint32_t w, uint32_t h) {
    if (s->px == NULL) return;
    if (w > s->w) w = s->w;
    if (h > s->h) h = s->h;
    for (uint32_t y = 0; y < h; y++) {
        __builtin_memset(s->px + (size_t)y * s->stride, 0, (size_t)w * 4u);
    }
}

/* ------------------------------------------------------------------ */
/* Composition                                                         */
/* ------------------------------------------------------------------ */

bool comp_init(uint32_t w, uint32_t h) {
    comp_shutdown();
    if (!fb_is_xrgb8888()) return false;
    if (!comp_surface_alloc(&g_back, w, h)) return false;
    g_active = true;
    g_damage_n = 0;
    g_stack = NULL;
    g_stack_n = 0;
    return true;
}

void comp_shutdown(void) {
    if (g_back.px != NULL) comp_surface_free(&g_back);
    g_active = false;
    g_damage_n = 0;
    g_stack_n = 0;
}

bool comp_active(void) { return g_active; }

void comp_set_stack(comp_layer_t *const *layers, int n) {
    if (n > COMP_MAX_LAYERS) n = COMP_MAX_LAYERS;
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) g_stack_copy[i] = layers[i];
    g_stack = g_stack_copy;
    g_stack_n = n;
}

/* How much of the span [c - r, c + r) overlaps [lo, hi): 0..2r. */
static uint32_t box_cover(int32_t c, int32_t r, int32_t lo, int32_t hi) {
    int32_t a = c - r > lo ? c - r : lo;
    int32_t b = c + r < hi ? c + r : hi;
    return b > a ? (uint32_t)(b - a) : 0u;
}

static void draw_shadow(const comp_layer_t *l, comp_rect_t area) {
    comp_rect_t e = rect_isect(area, comp_layer_extent(l));
    if (rect_empty(e)) return;
    int32_t r = l->shadow_r;
    int32_t sx0 = l->x, sx1 = l->x + (int32_t)l->w;
    int32_t sy0 = l->y + l->shadow_dy, sy1 = sy0 + (int32_t)l->h;
    uint32_t peak = mul255(l->shadow_alpha, l->opacity);
    uint32_t norm = (uint32_t)(4 * r * r);
    for (int32_t y = e.y0; y < e.y1; y++) {
        uint32_t cy = box_cover(y, r, sy0, sy1);
        if (cy == 0) continue;
        uint32_t *dst = g_back.px + (size_t)y * g_back.stride;
        bool in_rows = y >= l->y && y < l->y + (int32_t)l->h;
        const uint32_t *src = in_rows ? l->surf.px + (size_t)(y - l->y) * l->surf.stride : NULL;
        for (int32_t x = e.x0; x < e.x1; x++) {
            /* No shadow where the layer itself paints: it would darken translucent glass. */
            if (src != NULL && x >= sx0 && x < sx1 && (src[x - l->x] >> 24) != 0) continue;
            uint32_t cx = box_cover(x, r, sx0, sx1);
            if (cx == 0) continue;
            uint32_t a = peak * cx * cy / norm;
            dst[x] = comp_blend(dst[x], 0, a);
        }
    }
}

static void draw_layer(const comp_layer_t *l, comp_rect_t area) {
    comp_rect_t box = { l->x, l->y, l->x + (int32_t)l->w, l->y + (int32_t)l->h };
    comp_rect_t e = rect_isect(area, box);
    if (rect_empty(e)) return;
    comp_rect_t inner = { l->x + l->in_x, l->y + l->in_y,
                          l->x + l->in_x + (int32_t)l->in_w, l->y + l->in_y + (int32_t)l->in_h };
    bool plain = l->opacity == 255 && l->frame_alpha == 255;
    for (int32_t y = e.y0; y < e.y1; y++) {
        uint32_t *dst = g_back.px + (size_t)y * g_back.stride;
        const uint32_t *src = l->surf.px + (size_t)(y - l->y) * l->surf.stride - l->x;
        if (plain && l->opaque) {
            __builtin_memcpy(&dst[e.x0], &src[e.x0], (size_t)(e.x1 - e.x0) * 4u);
            continue;
        }
        bool row_inner = y >= inner.y0 && y < inner.y1;
        for (int32_t x = e.x0; x < e.x1; x++) {
            uint32_t s = src[x];
            uint32_t a = s >> 24;
            if (a == 0) continue;
            if (!plain) {
                bool in = row_inner && x >= inner.x0 && x < inner.x1;
                if (!in && l->frame_alpha != 255) a = mul255(a, l->frame_alpha);
                if (l->opacity != 255) a = mul255(a, l->opacity);
            }
            dst[x] = comp_blend(dst[x], s, a);
        }
    }
}

static void compose(comp_rect_t area) {
    /* Start from black, so a screen with no opaque bottom layer is still defined. */
    for (int32_t y = area.y0; y < area.y1; y++) {
        __builtin_memset(g_back.px + (size_t)y * g_back.stride + area.x0, 0,
                         (size_t)(area.x1 - area.x0) * 4u);
    }
    for (int i = 0; i < g_stack_n; i++) {
        const comp_layer_t *l = g_stack[i];
        if (l == NULL || !l->visible || l->surf.px == NULL || l->w == 0 || l->h == 0) continue;
        if (l->shadow_alpha != 0 && l->shadow_r != 0) draw_shadow(l, area);
        draw_layer(l, area);
    }
}

uint64_t comp_render(void) {
    if (!g_active || g_damage_n == 0) return 0;
    uint64_t pixels = 0;
    /* Compose everything first, then copy: the screen changes in one short burst. */
    for (int i = 0; i < g_damage_n; i++) {
        compose(g_damage[i]);
        pixels += (uint64_t)rect_area(g_damage[i]);
    }
    for (int i = 0; i < g_damage_n; i++) {
        comp_rect_t r = g_damage[i];
        fb_copy_to_screen(&g_back, (uint32_t)r.x0, (uint32_t)r.y0,
                          (uint32_t)(r.x1 - r.x0), (uint32_t)(r.y1 - r.y0));
    }
    g_damage_n = 0;
    return pixels;
}
