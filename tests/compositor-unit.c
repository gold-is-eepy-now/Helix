/* compositor-unit.c — host checks for the window compositor (kernel/src/compositor.c).
 *
 * The compositor is arithmetic over memory: blend, damage merging, stacking order, shadows
 * and the copy to the screen. The kernel heap and the framebuffer copy are replaced here by
 * malloc and a screen array, so the same source is tested without a boot. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compositor.h"

/* ---- stand-ins for heap.h and fb.h ---- */
void *kzalloc(size_t n) { return calloc(1, n); }
void kfree(void *p) { free(p); }
bool fb_is_xrgb8888(void) { return true; }

#define SW 64
#define SH 48
static uint32_t g_screen[SW * SH];
static uint64_t g_copied;                 /* pixels copied to the screen */

void fb_copy_to_screen(const fb_surface_t *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    for (uint32_t j = y; j < y + h && j < SH; j++) {
        for (uint32_t i = x; i < x + w && i < SW; i++) {
            g_screen[j * SW + i] = s->px[j * s->stride + i];
            g_copied++;
        }
    }
}

static int failures = 0;

/* Every channel of a within 2 of b's: the 0..256 alpha scale rounds by up to a step. */
static bool near(uint32_t a, uint32_t b) {
    for (int sh = 0; sh < 24; sh += 8) {
        int d = (int)((a >> sh) & 0xFF) - (int)((b >> sh) & 0xFF);
        if (d < -2 || d > 2) return false;
    }
    return true;
}

static void check(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static uint32_t px(int x, int y) { return g_screen[y * SW + x] & 0xFFFFFFu; }

static void fill(comp_layer_t *l, uint32_t argb) {
    for (uint32_t y = 0; y < l->surf.h; y++)
        for (uint32_t x = 0; x < l->surf.w; x++) l->surf.px[y * l->surf.stride + x] = argb;
}

static void layer(comp_layer_t *l, int x, int y, uint32_t w, uint32_t h, uint32_t argb) {
    memset(l, 0, sizeof *l);
    comp_surface_alloc(&l->surf, w, h);
    l->x = x;
    l->y = y;
    l->w = w;
    l->h = h;
    l->visible = true;
    l->opacity = 255;
    l->frame_alpha = 255;
    fill(l, argb);
}

static void test_blend(void) {
    check(comp_blend(0x000000, 0xFFFFFF, 0) == 0xFF000000u, "alpha 0 keeps the destination");
    check(comp_blend(0x123456, 0xABCDEF, 255) == 0xFFABCDEFu, "alpha 255 takes the source");
    uint32_t half = comp_blend(0x000000, 0xFFFFFF, 128) & 0xFFFFFFu;
    check(near(half, 0x808080u), "alpha 128 of white over black is mid grey");
    uint32_t mix = comp_blend(0xFF0000, 0x0000FF, 128) & 0xFFFFFFu;
    check(near(mix, 0x800080u), "channels blend separately (no carry between them)");
}

static void test_damage(void) {
    comp_init(SW, SH);
    comp_damage(0, 0, 10, 10);
    comp_damage(20, 20, 5, 5);
    check(comp_damage_count() == 2, "two apart rectangles stay two");
    comp_damage(8, 8, 14, 14);             /* bridges both */
    check(comp_damage_count() == 1, "a rectangle touching both merges all three");
    comp_rect_t r = comp_damage_rect(0);
    check(r.x0 == 0 && r.y0 == 0 && r.x1 == 25 && r.y1 == 25, "the merge is the bounding box");
    comp_damage(-5, -5, 3, 3);
    check(comp_damage_count() == 1, "off-screen damage is dropped");
    comp_damage(60, 40, 100, 100);
    r = comp_damage_rect(1);
    check(comp_damage_count() == 2 && r.x1 == SW && r.y1 == SH, "damage is clipped to the screen");
    comp_damage_all();
    for (int i = 0; i < 40; i++) comp_damage((i * 7) % SW, (i * 5) % SH, 1, 1);
    check(comp_damage_count() == 1, "damage inside a full-screen rectangle adds nothing");
    comp_shutdown();
    comp_init(SW, SH);
    for (int i = 0; i < 40; i++) comp_damage((i % 8) * 8, (i / 8) * 9, 2, 2);
    check(comp_damage_count() <= COMP_MAX_DAMAGE, "the list never grows past its bound");
    comp_shutdown();
}

static void test_stack(void) {
    comp_init(SW, SH);
    comp_layer_t bg, a, b;
    layer(&bg, 0, 0, SW, SH, 0xFF0000FFu);    /* blue */
    bg.opaque = true;
    layer(&a, 10, 10, 20, 20, 0xFFFF0000u);   /* red */
    layer(&b, 20, 20, 20, 20, 0xFF00FF00u);   /* green, above red */
    comp_layer_t *stack[3] = { &bg, &a, &b };
    comp_set_stack(stack, 3);
    comp_damage_all();
    uint64_t n = comp_render();
    check(n == (uint64_t)SW * SH, "a full frame composes every pixel once");
    check(px(0, 0) == 0x0000FFu, "the background shows where nothing covers it");
    check(px(15, 15) == 0xFF0000u, "a window covers the background");
    check(px(25, 25) == 0x00FF00u, "the upper window covers the lower one");
    check(comp_render() == 0, "no damage, no work");

    /* Raise a: swap the order and damage the overlap only. */
    comp_layer_t *raised[3] = { &bg, &b, &a };
    comp_set_stack(raised, 3);
    comp_damage(20, 20, 10, 10);
    g_copied = 0;
    n = comp_render();
    check(n == 100 && g_copied == 100, "only the damaged rectangle is composed and copied");
    check(px(25, 25) == 0xFF0000u, "raising a window puts it on top");

    /* Move b by damaging before and after: the old place must show what is underneath. */
    comp_damage_layer(&b);
    b.x = 40;
    b.y = 25;
    comp_damage_layer(&b);
    comp_render();
    check(px(35, 35) == 0x0000FFu, "a moved window leaves no trail");
    check(px(45, 30) == 0x00FF00u, "and is drawn at its new place");

    /* Translucency: a at half opacity over blue. */
    a.opacity = 128;
    comp_damage_layer(&a);
    comp_render();
    check(near(px(12, 12), 0x800080u), "a half-transparent window mixes with what is under it");

    /* Glass frame: the inner rectangle stays solid, the frame is see-through. */
    a.opacity = 255;
    a.frame_alpha = 0;
    a.in_x = 5; a.in_y = 5; a.in_w = 10; a.in_h = 10;
    comp_damage_layer(&a);
    comp_render();
    check(px(11, 11) == 0x0000FFu, "a clear frame shows the background");
    check(px(20, 20) == 0xFF0000u, "the client area stays solid");

    /* Per-pixel alpha: a transparent corner pixel. */
    a.frame_alpha = 255;
    a.surf.px[0] = 0x00FF0000u;
    comp_damage_layer(&a);
    comp_render();
    check(px(10, 10) == 0x0000FFu, "an alpha-0 pixel (round corner) is not drawn");

    /* Shadow: darker just outside the window, untouched far away and under the window. */
    a.surf.px[0] = 0xFFFF0000u;
    a.shadow_alpha = 200;
    a.shadow_r = 4;
    a.shadow_dy = 2;
    comp_damage_layer(&a);
    comp_render();
    uint32_t near = px(15, 31), far = px(15, 40);
    check((near & 0xFF) < 0xFF && (near & 0xFF) > 0, "a soft shadow darkens the edge below the window");
    check(far == 0x0000FFu, "the shadow ends at its radius");
    check(px(15, 15) == 0xFF0000u, "the shadow does not darken the window itself");
    comp_rect_t e = comp_layer_extent(&a);
    check(e.x0 == 6 && e.y0 == 8 && e.x1 == 34 && e.y1 == 36, "the extent includes the shadow");

    /* Hidden layers vanish. */
    comp_damage_layer(&a);
    a.visible = false;
    comp_render();
    check(px(15, 15) == 0x0000FFu, "a hidden window is not drawn");

    comp_surface_free(&bg.surf);
    comp_surface_free(&a.surf);
    comp_surface_free(&b.surf);
    comp_shutdown();
    check(!comp_active() && comp_back_buffer() == NULL, "shutdown frees the back buffer");
}

int main(void) {
    test_blend();
    test_damage();
    test_stack();
    if (failures) {
        printf("compositor-unit: %d FAILED\n", failures);
        return 1;
    }
    printf("compositor-unit: all checks passed\n");
    return 0;
}
