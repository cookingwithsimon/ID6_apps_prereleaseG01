/* hud-pic: shows a picture of our own in BMW's junction-view window on the G01 head-up display
 * and cluster. Runs on the head unit. With no picture named it shows a lettered grid, which tells
 * us which part of the 800 x 480 feed the window shows and whether the colours arrive in order.
 *
 * Run only parked, with no route guidance: the factory nav draws on the same display when it shows
 * a junction view. docs/HUD-PICTURE-G01.md has the route and the car steps. */
#define _POSIX_C_SOURCE 200809L
#include "hudpic.h"
#include "hudpic_ric.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COLS 8
#define ROWS 5
#define CELL_W (HUDPIC_W / COLS)
#define CELL_H (HUDPIC_H / ROWS)
#define SWEEP_HOLD_MS 8000

static volatile sig_atomic_t stop_now;
static void on_signal(int sig) { (void)sig; stop_now = 1; }

/* 5 x 7 glyphs, one byte per row, bit 4 = left column: A-H then 1-5 */
static const unsigned char GLYPHS[13][7] = {
    {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}, {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e},
    {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e}, {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e},
    {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}, {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10},
    {0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f}, {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},
    {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}, {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f},
    {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}, {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02},
    {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}
};

static void fill(uint32_t *px, int x0, int y0, int w, int h, uint32_t colour) {
    int x, y;
    for (y = y0; y < y0 + h; ++y)
        for (x = x0; x < x0 + w; ++x)
            if (x >= 0 && y >= 0 && x < HUDPIC_W && y < HUDPIC_H) px[y * HUDPIC_W + x] = colour;
}

static void glyph(uint32_t *px, int x0, int y0, int index, int scale, uint32_t colour) {
    int col, row;
    for (row = 0; row < 7; ++row)
        for (col = 0; col < 5; ++col)
            if (GLYPHS[index][row] & (0x10 >> col)) fill(px, x0 + col * scale, y0 + row * scale, scale, scale, colour);
}

/* Columns A-H, rows 1-5, each cell 100 x 96 with its name in the middle. A1 is red, B1 green and
 * C1 blue; the rest alternate two greys. A white line runs round the edge of the whole picture. */
static void draw_grid(uint32_t *px) {
    const uint32_t white = HUDPIC_RGB(255, 255, 255);
    int c, r;
    for (r = 0; r < ROWS; ++r)
        for (c = 0; c < COLS; ++c) {
            int x0 = c * CELL_W, y0 = r * CELL_H;
            uint32_t back = (c + r) & 1 ? HUDPIC_RGB(70, 70, 70) : HUDPIC_RGB(25, 25, 25);
            if (r == 0 && c == 0) back = HUDPIC_RGB(210, 0, 0);
            if (r == 0 && c == 1) back = HUDPIC_RGB(0, 160, 0);
            if (r == 0 && c == 2) back = HUDPIC_RGB(0, 0, 220);
            fill(px, x0, y0, CELL_W, CELL_H, back);
            glyph(px, x0 + 17, y0 + 27, c, 6, white);
            glyph(px, x0 + 53, y0 + 27, 8 + r, 6, white);
        }
    fill(px, 0, 0, HUDPIC_W, 4, white);
    fill(px, 0, HUDPIC_H - 4, HUDPIC_W, 4, white);
    fill(px, 0, 0, 4, HUDPIC_H, white);
    fill(px, HUDPIC_W - 4, 0, 4, HUDPIC_H, white);
}

static unsigned le(const unsigned char *p, int n) {
    unsigned v = 0;
    while (n--) v = (v << 8) | p[n];
    return v;
}

/* An uncompressed 24 or 32 bit BMP of exactly 800 x 480. NULL = loaded, else what is wrong. */
static const char *load_bmp(const char *path, uint32_t *px) {
    unsigned char head[54], row[HUDPIC_W * 4];
    unsigned offset, bits, bytes, padded;
    int w, h, y, x, top_down;
    const char *bad = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return "cannot open the picture file";
    if (fread(head, 1, sizeof head, f) != sizeof head || head[0] != 'B' || head[1] != 'M') bad = "not a BMP file";
    offset = le(head + 10, 4); bits = le(head + 28, 2);
    w = (int)le(head + 18, 4); h = (int)le(head + 22, 4);
    top_down = h < 0;
    if (top_down) h = -h;
    if (!bad && (w != HUDPIC_W || h != HUDPIC_H)) bad = "the picture must be 800 x 480";
    if (!bad && (bits != 24 && bits != 32)) bad = "the picture must be a 24 or 32 bit BMP";
    if (!bad && le(head + 30, 4) != 0 && le(head + 30, 4) != 3) bad = "the picture must not be compressed";
    if (!bad && offset < sizeof head) bad = "not a BMP file";
    for (y = (int)sizeof head; !bad && (unsigned)y < offset; ++y)        /* skip to the pixels */
        if (fread(row, 1, 1, f) != 1) bad = "the picture file is cut short";
    bytes = bits / 8; padded = (HUDPIC_W * bytes + 3u) & ~3u;
    for (y = 0; !bad && y < HUDPIC_H; ++y) {
        uint32_t *out = px + (top_down ? y : HUDPIC_H - 1 - y) * HUDPIC_W;
        if (fread(row, 1, padded, f) != padded) { bad = "the picture file is cut short"; break; }
        for (x = 0; x < HUDPIC_W; ++x) {
            const unsigned char *p = row + (unsigned)x * bytes;
            out[x] = HUDPIC_RGB(p[2], p[1], p[0]);
        }
    }
    fclose(f);
    return bad;
}

static void pause_ms(unsigned ms) {
    struct timespec t;
    t.tv_sec = ms / 1000; t.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&t, NULL);                                 /* a signal ends the pause early; that is wanted */
}

static unsigned long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000u + (unsigned long long)((unsigned long)t.tv_nsec / 1000000ul);
}

static int usage(void) {
    fprintf(stderr,
            "usage: hud-pic [--seconds N] [--bmp FILE] [--pos X,Y] [--sweep] [--label TEXT]\n"
            "               [--no-ric] [--kombi IP[:PORT]] [--undo]\n"
            "  --seconds N   how long to show it, 0-3600 (default 60; 0 = draw once and stop)\n"
            "  --bmp FILE    show this 800 x 480 BMP (24 or 32 bit) instead of the lettered grid\n"
            "  --pos X,Y     the picture position told to the cluster (default 155,139)\n"
            "  --sweep       step through five positions, 8 seconds each\n"
            "  --label TEXT  the text line above the window (default GRID or PICTURE)\n"
            "  --no-ric      draw on the second display only; do not open the window on the cluster\n"
            "  --kombi A     the cluster's address, for the simulator\n"
            "  --undo        remove a layer left behind by a run that was killed, then stop\n");
    return 2;
}

int main(int argc, char **argv) {
    static const unsigned SWEEP[5][2] = {{155, 139}, {0, 0}, {320, 139}, {155, 300}, {155, 139}};
    const char *bmp = NULL, *label = NULL, *kombi = NULL, *bad;
    char ip[32] = "";
    unsigned port = 0, pos_x = 155, pos_y = 139, step = 0;
    int seconds = 60, ric = 1, sweep = 0, undo = 0, i, r, failed = 0;
    unsigned long long end, step_at;
    static char state[3072];
    struct sigaction sa;
    uint32_t *px;

    for (i = 1; i < argc; ++i) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--no-ric")) ric = 0;
        else if (!strcmp(a, "--sweep")) sweep = 1;
        else if (!strcmp(a, "--undo")) undo = 1;
        else if (!v) return usage();
        else if (!strcmp(a, "--seconds")) { seconds = atoi(v); ++i; if (seconds < 0 || seconds > 3600) return usage(); }
        else if (!strcmp(a, "--bmp")) { bmp = v; ++i; }
        else if (!strcmp(a, "--label")) { label = v; ++i; }
        else if (!strcmp(a, "--kombi")) { kombi = v; ++i; }
        else if (!strcmp(a, "--pos")) { if (sscanf(v, "%u,%u", &pos_x, &pos_y) != 2) return usage(); ++i; }
        else return usage();
    }
    if (kombi) {
        const char *colon = strchr(kombi, ':');
        size_t n = colon ? (size_t)(colon - kombi) : strlen(kombi);
        if (!n || n >= sizeof ip) return usage();
        memcpy(ip, kombi, n); ip[n] = 0;
        if (colon) port = (unsigned)atoi(colon + 1);
    }
    if (undo) {
        hudpic_cleanup();
        printf("removed our layer, if one was left\n");
        return 0;
    }

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if (hudpic_open(HUDPIC_W, HUDPIC_H)) {
        fprintf(stderr, "picture: %s\n", hudpic_error());
        return 1;
    }
    px = hudpic_buffer();
    if (bmp && (bad = load_bmp(bmp, px)) != NULL) {
        fprintf(stderr, "%s: %s\n", bmp, bad);
        hudpic_close();
        return 1;
    }
    if (!bmp) draw_grid(px);
    if (hudpic_post()) {
        fprintf(stderr, "picture: %s\n", hudpic_error());
        hudpic_close();
        return 1;
    }
    hudpic_state(state, sizeof state);
    printf("picture: showing\n%s", state);
    fflush(stdout);

    if (ric) {
        hudpic_ric_position(pos_x, pos_y);
        r = hudpic_ric_open(ip[0] ? ip : NULL, port, label ? label : bmp ? "PICTURE" : "GRID");
        if (r) {
            if (r < 0) fprintf(stderr, "cluster: no link\n");
            else fprintf(stderr, "cluster: refused a frame (type 0x%02x, code 0x%02x)\n", (unsigned)r >> 8, (unsigned)r & 0xff);
            hudpic_close();
            return 1;
        }
        printf("cluster: window open, position %u,%u\n", pos_x, pos_y);
        fflush(stdout);
    }

    end = now_ms() + (unsigned long long)seconds * 1000u;
    step_at = now_ms() + SWEEP_HOLD_MS;
    while (!stop_now && now_ms() < end) {
        if (ric && sweep && now_ms() >= step_at && step + 1 < 5) {
            ++step;
            hudpic_ric_position(SWEEP[step][0], SWEEP[step][1]);
            printf("cluster: position %u of 5: %u,%u\n", step + 1, SWEEP[step][0], SWEEP[step][1]);
            fflush(stdout);
            step_at = now_ms() + SWEEP_HOLD_MS;
        }
        if (ric && (r = hudpic_ric_tick()) != 0) {
            if (r < 0) fprintf(stderr, "cluster: link lost\n");
            else fprintf(stderr, "cluster: refused a frame (type 0x%02x, code 0x%02x)\n", (unsigned)r >> 8, (unsigned)r & 0xff);
            failed = 1;
            break;
        }
        pause_ms(50);
    }

    if (ric) hudpic_ric_close();
    hudpic_close();
    printf("closed: window cleared, layer removed\n");
    return failed;
}
