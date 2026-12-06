/* Host stand-in for hudpic.c: keeps the buffer in memory and, when HUDPIC_DUMP names a folder,
 * writes it there as hudpic-NNN.ppm on every post that changed it (at most 200 files). */
#include "hudpic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t *buf, *last;
static int W, H, dumps, opens;

int hudpic_open(int w, int h) {
#ifndef __linux__
    (void)w; (void)h;
    fprintf(stderr, "This build has no picture core (src/hudpic.c), so --picture cannot run here.\n");
    return -1;
#endif
    if (getenv("HUDPIC_FAIL")) return -1;
    W = w; H = h;
    buf = calloc((size_t)w * h, 4);
    last = calloc((size_t)w * h, 4);
    printf("hudpic: open %dx%d (%d)\n", w, h, ++opens);
    return buf && last ? 0 : -1;
}
uint32_t *hudpic_buffer(void) { return buf; }
unsigned hudpic_stride(void) { return (unsigned)W; }
int hudpic_post(void) {
    const char *dir = getenv("HUDPIC_DUMP");
    char path[512];
    FILE *f;
    int k;
    if (!dir || dumps >= 200 || !memcmp(buf, last, (size_t)W * H * 4)) return 0;
    memcpy(last, buf, (size_t)W * H * 4);
    snprintf(path, sizeof path, "%s/hudpic-%03d.ppm", dir, dumps++);
    if (!(f = fopen(path, "wb"))) return 0;
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (k = 0; k < W * H; ++k) {
        unsigned char p[3] = {(unsigned char)(buf[k] >> 16), (unsigned char)(buf[k] >> 8), (unsigned char)buf[k]};
        fwrite(p, 1, 3, f);
    }
    fclose(f);
    return 0;
}
void hudpic_close(void) {
    if (buf) printf("hudpic: close\n");
    free(buf); free(last);
    buf = last = 0;
}
