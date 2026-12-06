/* hud_gauge.h - the big boost gauge for the G01 HUD junction-view window.
 *
 * A pure software renderer: it draws a 270-degree boost arc, ticks, a peak marker and the boost
 * number into a plain 32-bit pixel buffer (0xAARRGGBB, opaque). It knows nothing about QNX Screen,
 * the layer manager or the cluster link; hudpic.c (the picture core) owns those.
 *
 * The background is opaque black on purpose: the HUD shows black as see-through, and an opaque
 * picture covers the nav's own junction-view window that sits on the same display.
 *
 * No floating point and no run-time integer division (shifts, products and a shift-subtract
 * helper only), the same rule as hud_boost.c. */
#ifndef HUD_GAUGE_H
#define HUD_GAUGE_H

#include <stdint.h>

struct hud_gauge;

/* Lay the gauge out in the rectangle x, y, w, h of a buffer. min/max in tenths of a psi
 * (for example -100 and 200: vacuum to 20 psi). Returns 0 on a bad rectangle or no memory. */
struct hud_gauge *hud_gauge_new(int x, int y, int w, int h, int min_tenths, int max_tenths);
void hud_gauge_free(struct hud_gauge *g);

/* Draw one frame. stride in pixels. ok = 0 draws "--" and an empty arc.
 * peak_tenths below min hides the peak marker. */
void hud_gauge_draw(const struct hud_gauge *g, uint32_t *buf, unsigned stride,
                    int tenths, int peak_tenths, int ok);

/* Fill the whole buffer (w x h pixels) with opaque black. */
void hud_gauge_clear(uint32_t *buf, unsigned stride, unsigned w, unsigned h);

#endif
