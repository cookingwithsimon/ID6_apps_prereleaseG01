/* A picture of our own in BMW's junction-view window on the G01 head-up display and cluster.
 *
 * The cluster shows that window from the head unit's second display (800 x 480). hudpic opens a
 * window there and asks the head unit's layer manager to show it; hudpic_ric.h makes the cluster
 * open the window that looks at it. docs/HUD-PICTURE-G01.md has the whole route and the car tests.
 *
 * Draw into hudpic_buffer() and call hudpic_post(). Run only parked until this has been proven
 * while driving; the factory nav draws on the same display when it shows a junction view. */
#ifndef HUDPIC_API_H
#define HUDPIC_API_H

#include <stddef.h>
#include <stdint.h>

#define HUDPIC_W 800
#define HUDPIC_H 480

/* A pixel is 0xAARRGGBB; alpha 0xFF is solid. */
#define HUDPIC_RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

/* Opens the window (w x h must be 800 x 480 on the car) and puts it on the cluster's feed.
 * 0 = showing, -1 = failed and everything is put back; hudpic_error() says why. */
int hudpic_open(int w, int h);

/* w * h pixels, row 0 at the top, solid black after hudpic_open. It keeps its contents between
 * posts and stays valid until hudpic_close. NULL when not open. */
uint32_t *hudpic_buffer(void);

/* Pixels from one row of hudpic_buffer() to the next: always w. */
unsigned hudpic_stride(void);

/* Shows what is in the buffer now. 0 = shown, -1 = failed. */
int hudpic_post(void);

/* Hides the window, removes our layer and closes. Safe to call twice and when not open. */
void hudpic_close(void);

/* Hides surface and layer and removes our layer, for after a run that was killed before it could
 * close. Harmless when there is nothing to remove. */
void hudpic_cleanup(void);

/* For car tests: what the display system and the layer manager say about our window, as text. */
void hudpic_state(char *out, size_t max);

/* Why the last call failed, in plain words. */
const char *hudpic_error(void);

/* Optional, before hudpic_open. surface: a window id from the layer manager's own list for the
 * second display (default 1025). layer: the layer id we create (default 0x83000000). */
void hudpic_ids(unsigned surface, unsigned layer);

#endif
