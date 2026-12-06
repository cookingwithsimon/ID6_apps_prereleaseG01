/* hudpic.h - the picture core for the G01 HUD junction-view window (owned by the maps work).
 *
 * hudpic_open puts an opaque w x h picture of ours on the head unit's second display (the video
 * feed to the cluster), through a QNX Screen window with id string 1025 and the layer manager, and
 * opens the junction-view frame on the HUD over the cluster's guidance link. hudpic_post shows the
 * buffer and keeps the frame open, so call it at least every 300 ms. hudpic_close undoes all of it.
 * Pixels are 32-bit 0xAARRGGBB; hudpic_stride is in pixels. */
#ifndef HUDPIC_H
#define HUDPIC_H

#include <stdint.h>

int hudpic_open(int w, int h);          /* 0 ok, -1 failed (reason on stderr) */
uint32_t *hudpic_buffer(void);
unsigned hudpic_stride(void);
int hudpic_post(void);                  /* 0 ok, -1 the picture or the frame was lost */
void hudpic_close(void);

#endif
