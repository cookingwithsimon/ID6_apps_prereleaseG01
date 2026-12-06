/* Opens, draws, closes and opens again in one process, the way a worker that hands the window
 * back to the factory nav and takes it again later does. Run by tests/test_hud_pic.py. */
#include "hudpic.h"

#include <stdio.h>

int main(void) {
    int round;
    for (round = 0; round < 2; ++round) {
        if (hudpic_open(HUDPIC_W, HUDPIC_H)) { fprintf(stderr, "open %d: %s\n", round, hudpic_error()); return 1; }
        if (hudpic_stride() != HUDPIC_W) return 2;
        hudpic_buffer()[0] = HUDPIC_RGB(1, 2, 3);
        if (hudpic_post()) { fprintf(stderr, "post %d: %s\n", round, hudpic_error()); return 1; }
        hudpic_close();
        hudpic_close();
        if (hudpic_buffer() || hudpic_post() != -1) return 3;
    }
    return 0;
}
