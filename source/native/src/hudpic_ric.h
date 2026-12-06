/* Opens BMW's junction-view window on the G01 head-up display and cluster and keeps it open.
 * It sends the frames in hudpic_ric_frames.h to the cluster's guidance service, exactly as
 * ric-jv3.py did on the car. The window is empty: the picture comes from the head unit's second
 * display, which hudpic.h draws on. Run only parked, with no route guidance. */
#ifndef HUDPIC_RIC_H
#define HUDPIC_RIC_H

#define HUDPIC_RIC_IP "160.48.199.96"
#define HUDPIC_RIC_PORT 30502

/* Connects (ip NULL = the cluster's address) and shows the window with `label` on the text line.
 * 0 = shown, -1 = no link, otherwise the cluster refused a frame: (message type << 8) | return code.
 * On any failure the factory clear has been sent and the link is closed. */
int hudpic_ric_open(const char *ip, unsigned port, const char *label);

/* The picture position the cluster is told (the factory sent x 137-155, y 81-139). */
void hudpic_ric_position(unsigned x, unsigned y);

/* Call at least ten times a second. Every 0.3 s it re-sends the picture record and the position,
 * which is what keeps the window open. Returns like hudpic_ric_open; after a failure call
 * hudpic_ric_close. */
int hudpic_ric_tick(void);

/* Sends the factory clear and closes the link. Safe to call twice. */
void hudpic_ric_close(void);

#endif
