/* Host preview of the big HUD boost gauge: writes one PPM per value.
 *   hud-gauge-preview OUTDIR W H AREA_X AREA_Y AREA_W AREA_H MIN MAX value[:peak|:--] ... */
#include "hud_gauge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int W, H, i;
    struct hud_gauge *g;
    uint32_t *buf;
    if (argc < 11) { fprintf(stderr, "usage: see source\n"); return 2; }
    W = atoi(argv[2]); H = atoi(argv[3]);
    g = hud_gauge_new(atoi(argv[4]), atoi(argv[5]), atoi(argv[6]), atoi(argv[7]), atoi(argv[8]), atoi(argv[9]));
    if (!g) { fprintf(stderr, "bad layout\n"); return 1; }
    buf = malloc((size_t)W * H * 4);
    for (i = 10; i < argc; ++i) {
        char path[512], *c = strchr(argv[i], ':');
        int v = atoi(argv[i]), peak = -2000, ok = strcmp(argv[i], "--") != 0, k;
        FILE *f;
        if (c) peak = atoi(c + 1);
        hud_gauge_clear(buf, (unsigned)W, (unsigned)W, (unsigned)H);
        hud_gauge_draw(g, buf, (unsigned)W, v, peak, ok);
        snprintf(path, sizeof path, "%s/gauge-%02d.ppm", argv[1], i - 10);
        f = fopen(path, "wb");
        fprintf(f, "P6 %d %d 255\n", W, H);
        for (k = 0; k < W * H; ++k) { unsigned char p[3] = {(unsigned char)(buf[k] >> 16), (unsigned char)(buf[k] >> 8), (unsigned char)buf[k]}; fwrite(p, 1, 3, f); }
        fclose(f);
    }
    hud_gauge_free(g);
    free(buf);
    return 0;
}
