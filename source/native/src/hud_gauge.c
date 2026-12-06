/* hud_gauge.c - the big boost gauge for the G01 HUD junction-view window (see hud_gauge.h).
 *
 * Layout: a 270-degree arc open at the bottom (7:30 round to 4:30 o'clock), filled clockwise with
 * boost, ticks just inside it every 1 and 5 psi, a white peak marker across it, the boost number
 * in the middle with BOOST above and psi below, and PEAK x.x in the open bottom of the arc.
 *
 * Start-up does the expensive part once: every pixel of the arc and tick band gets its angle
 * (integer CORDIC), radius and edge coverage, and the glyphs are decoded and box-scaled to the
 * layout. A frame is then a clear, one pass over the stored arc pixels and a few glyph blits. */
#include "hud_gauge.h"
#include "hud_gauge_font.h"

#include <stdlib.h>
#include <string.h>

#define TURN 65536u                  /* angles are binary: one turn = 65536 */
#define SWEEP 49152u                 /* 270 degrees */
#define START 8192u                  /* the arc starts 45 degrees clockwise from straight down */
#define PER_RADIAN 10430u            /* 65536 / (2 pi) */

#define BLACK 0xFF000000u
#define C_TRACK 0x00303030u          /* the unfilled arc: faint on the HUD */
#define C_VACUUM 0x0090D0FFu
#define C_BOOST 0x00FF7A00u
#define C_HIGH 0x00FF2A1Au
#define C_PEAK 0x00FFFFFFu
#define C_MAJOR 0x00E0E0E0u
#define C_MINOR 0x00808080u
#define C_TEXT 0x00FFFFFFu
#define C_LABEL 0x00B0B0B0u

enum { K_ARC, K_BAND };
enum { G_DOT = 10, G_MINUS = 11, G_BOOST = 12, G_PSI = 13, G_PEAK = 14, G_COUNT = 15 };

struct px { uint32_t off; uint16_t p; uint16_t r16; uint8_t kind; uint8_t alpha; uint8_t tick; uint8_t pad; };

struct sprite { int w, h; unsigned char *a; };

struct hud_gauge {
    int x, y, w, h;
    int cx2, cy2;                    /* centre in half pixels, relative to the rectangle */
    int R, t;                        /* outer radius, arc thickness (px) */
    int min, max;                    /* tenths */
    uint32_t span_q16;               /* SWEEP << 16 / (max - min) */
    unsigned p_zero, p_warn;
    struct px *pix;
    unsigned npix;
    struct sprite big[G_DOT + 2], small[G_DOT + 2], word[3];
    int big_point_x;                 /* left edge of the '.' in the number, rectangle coords */
    int num_y, boost_y, psi_y, peak_y;
};

/* ---------- integer helpers ---------- */

static uint32_t udiv(uint32_t n, uint32_t d) {
    uint32_t q = 0, r = 0;
    int i;
    if (!d) return 0;
    for (i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= 1u << i; }
    }
    return q;
}

static uint32_t isqrt(uint32_t v) {
    uint32_t r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* Angle of (x, y) in binary units, 0..65535, counter-clockwise from +x in maths orientation. */
static unsigned cordic_atan2(int y, int x) {
    static const unsigned short T[15] = {8192, 4836, 2555, 1297, 651, 326, 163, 81, 41, 20, 10, 5, 3, 1, 1};
    int i;
    unsigned ang = 0;
    if (!x && !y) return 0;
    if (x < 0) { x = -x; y = -y; ang = TURN / 2; }
    x <<= 10;
    y <<= 10;
    for (i = 0; i < 15; ++i) {
        int nx;
        if (y > 0) { nx = x + (y >> i); y -= x >> i; x = nx; ang += T[i]; }
        else       { nx = x - (y >> i); y += x >> i; x = nx; ang -= T[i]; }
    }
    return ang & (TURN - 1);
}

/* Value (tenths) to arc position 0..SWEEP. */
static unsigned value_p(const struct hud_gauge *g, int tenths) {
    if (tenths <= g->min) return 0;
    if (tenths >= g->max) return SWEEP;
    return (unsigned)(((uint64_t)(unsigned)(tenths - g->min) * g->span_q16) >> 16);
}

static uint32_t shade(uint32_t c, unsigned a) {
    uint32_t r = (((c >> 16) & 255u) * a) >> 8, gg = (((c >> 8) & 255u) * a) >> 8, b = ((c & 255u) * a) >> 8;
    return BLACK | r << 16 | gg << 8 | b;
}

/* ---------- glyphs ---------- */

static unsigned char *decode(int gi, int *w, int *h) {
    const struct hud_glyph *gl = &HUD_GLYPHS[gi];
    const unsigned char *src = HUD_FONT_RLE + gl->offset;
    unsigned n = (unsigned)gl->w * gl->h, i = 0;
    unsigned char *a = malloc(n);
    if (!a) return 0;
    while (i < n) {
        unsigned run = (*src >> 4) + 1u, v = (*src & 15u) * 17u;
        ++src;
        while (run-- && i < n) a[i++] = (unsigned char)v;
    }
    *w = gl->w;
    *h = gl->h;
    return a;
}

/* Box-filter scale of glyph gi to height th (keeps the aspect). */
static int make_sprite(struct sprite *s, int gi, int th) {
    int sw, sh, tx, ty;
    unsigned char *src = decode(gi, &sw, &sh);
    uint32_t step;
    if (!src) return 0;
    if (th < 4) th = 4;
    if (th > sh) th = sh;
    step = udiv((uint32_t)sh << 16, (uint32_t)th);               /* source px per target px, 16.16 */
    s->h = th;
    s->w = (int)udiv((uint32_t)sw << 16, step);
    if (s->w < 1) s->w = 1;
    s->a = malloc((size_t)s->w * (size_t)s->h);
    if (!s->a) { free(src); return 0; }
    for (ty = 0; ty < s->h; ++ty) {
        int y0 = (int)(((uint32_t)ty * step) >> 16), y1 = (int)(((uint32_t)(ty + 1) * step + 0xFFFFu) >> 16);
        if (y1 > sh) y1 = sh;
        if (y1 <= y0) y1 = y0 + 1;
        for (tx = 0; tx < s->w; ++tx) {
            int x0 = (int)(((uint32_t)tx * step) >> 16), x1 = (int)(((uint32_t)(tx + 1) * step + 0xFFFFu) >> 16);
            uint32_t sum = 0, cnt;
            int xx, yy;
            if (x1 > sw) x1 = sw;
            if (x1 <= x0) x1 = x0 + 1;
            for (yy = y0; yy < y1; ++yy)
                for (xx = x0; xx < x1 && xx < sw; ++xx) sum += src[yy * sw + xx];
            cnt = (uint32_t)((y1 - y0) * (x1 - x0));
            s->a[ty * s->w + tx] = (unsigned char)udiv(sum, cnt);
        }
    }
    free(src);
    return 1;
}

static void blit(uint32_t *buf, unsigned stride, const struct hud_gauge *g, const struct sprite *s,
                 int x, int y, uint32_t color) {
    int i, j;
    for (j = 0; j < s->h; ++j) {
        int yy = y + j;
        if (yy < 0 || yy >= g->h) continue;
        for (i = 0; i < s->w; ++i) {
            int xx = x + i;
            unsigned a = s->a[j * s->w + i];
            if (!a || xx < 0 || xx >= g->w) continue;
            buf[(unsigned)(g->y + yy) * stride + (unsigned)(g->x + xx)] = shade(color, a + (a >> 7));
        }
    }
}

/* "12.3", "-4.0", "--": digits as sprite indexes (G_DOT, G_MINUS, or -1 for a gap). */
static int number_glyphs(int tenths, int ok, int *gi) {
    int n = 0, v, d, started = 0;
    static const int steps[] = {1000, 100, 10};
    unsigned k;
    if (!ok) { gi[0] = G_MINUS; gi[1] = G_MINUS; return 2; }
    if (tenths < 0) { gi[n++] = G_MINUS; v = -tenths; } else v = tenths;
    if (v > 9999) v = 9999;
    for (k = 0; k < 3; ++k) {
        d = 0;
        while (v >= steps[k]) { v -= steps[k]; ++d; }
        if (d || started || steps[k] == 10) { gi[n++] = d; started = 1; }
    }
    gi[n++] = G_DOT;
    gi[n++] = v;
    return n;
}

/* ---------- layout ---------- */

struct hud_gauge *hud_gauge_new(int x, int y, int w, int h, int min_tenths, int max_tenths) {
    struct hud_gauge *g;
    int R, t, band_in, gap, px_, py_, top;
    unsigned ticks_p[128], ticks_major[128], nticks = 0;
    int v;
    if (w < 64 || h < 48 || x < 0 || y < 0 || min_tenths < -1000 || max_tenths - min_tenths < 20) return 0;
    g = calloc(1, sizeof *g);
    if (!g) return 0;
    g->x = x; g->y = y; g->w = w; g->h = h;
    g->min = min_tenths; g->max = max_tenths;
    g->span_q16 = udiv(SWEEP << 8, (uint32_t)(max_tenths - min_tenths)) << 8;

    /* The arc is 2R wide and R(1 + cos 45) = 1.707R tall. */
    R = w >> 1;
    if (((h * 600) >> 10) < R) R = (h * 600) >> 10;
    R -= (R >> 5) + 2;
    t = R >> 3;
    gap = (R >> 5) + 2;
    band_in = R - t - gap - (R >> 3);
    g->R = R;
    g->t = t;
    top = (h - (R + ((R * 724) >> 10))) >> 1;
    g->cx2 = w;                                    /* centre x = w / 2, in half pixels */
    g->cy2 = 2 * (top + R);
    g->p_zero = value_p(g, 0);
    g->p_warn = value_p(g, max_tenths - (max_tenths >> 3) - (max_tenths >> 4));  /* 81% of max */

    /* tick angles: every psi if the range is 40 psi or less, else every 5 psi */
    for (v = -1000; v <= max_tenths && nticks < 128; v += 10) {          /* whole psi */
        int major = (v % 50) == 0;
        if (v < min_tenths) continue;
        if (!major && max_tenths - min_tenths > 400) continue;
        ticks_p[nticks] = value_p(g, v);
        ticks_major[nticks] = v == 0 ? 3u : major ? 2u : 1u;
        ++nticks;
    }

    {
        /* Count first, then fill. Upper bound: the annulus area of the full circle. */
        uint32_t ro16 = (uint32_t)R << 4, ri16 = (uint32_t)(R - t) << 4, bi16 = (uint32_t)band_in << 4;
        uint32_t tick_hw16 = (uint32_t)(R >> 6) * 16u + 16u;    /* major tick half width, 1/16 px */
        unsigned n = 0, pass;
        int x0 = (g->cx2 >> 1) - R - 1, x1 = (g->cx2 >> 1) + R + 1;
        int y0 = (g->cy2 >> 1) - R - 1, y1 = (g->cy2 >> 1) + R + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        for (pass = 0; pass < 2; ++pass) {
            if (pass) {
                g->pix = malloc((n ? n : 1) * sizeof *g->pix);
                if (!g->pix) { hud_gauge_free(g); return 0; }
                g->npix = n;
                n = 0;
            }
            for (py_ = y0; py_ < y1; ++py_) {
                for (px_ = x0; px_ < x1; ++px_) {
                    int dx2 = 2 * px_ + 1 - g->cx2, dy2 = 2 * py_ + 1 - g->cy2;
                    uint32_t d2 = (uint32_t)(dx2 * dx2 + dy2 * dy2);    /* (2r)^2 */
                    uint32_t r16 = isqrt(d2 << 6);                      /* 16 r */
                    unsigned a, p;
                    if (r16 + 16 <= bi16 || r16 >= ro16 + 16) continue;
                    a = cordic_atan2(-dx2, dy2);                        /* clockwise from straight down */
                    p = (a - START) & (TURN - 1);
                    if (p > SWEEP + 400 && p < TURN - 400) continue;   /* the open bottom */
                    if (!pass) { ++n; continue; }
                    {
                        struct px *q = &g->pix[n++];
                        q->off = ((uint32_t)py_ << 16) | (uint32_t)px_;
                        q->p = (uint16_t)(p > SWEEP ? (p > TURN / 2 ? 0 : SWEEP) : p);
                        q->r16 = (uint16_t)r16;
                        q->tick = 0;
                        if (r16 + 16 > ri16) {
                            /* arc: radial coverage at both edges, and at the two ends */
                            int cov = (int)(ro16 - r16 < 16 ? ro16 - r16 : 16);
                            int cin = (int)(r16 - ri16 < 16 ? r16 - ri16 : 16);
                            if (r16 > ro16) cov = 0;
                            if (r16 < ri16) cin = (int)(16 - (ri16 - r16));
                            if (cin < cov) cov = cin;
                            if (p > SWEEP) cov = 0;
                            if (cov < 0) cov = 0;
                            q->kind = K_ARC;
                            q->alpha = (uint8_t)(cov * 16 - (cov >> 4));
                        } else {
                            unsigned k;
                            q->kind = K_BAND;
                            q->alpha = 255;
                            for (k = 0; k < nticks && p <= SWEEP; ++k) {
                                unsigned dp = p > ticks_p[k] ? p - ticks_p[k] : ticks_p[k] - p;
                                uint32_t hw = ticks_major[k] >= 2 ? tick_hw16 : tick_hw16 >> 1;
                                uint32_t inner = ticks_major[k] == 3 ? bi16 : ticks_major[k] == 2
                                                 ? bi16 + ((ri16 - bi16) >> 2) : bi16 + ((ri16 - bi16) >> 1) + 16;
                                if (r16 + 16 * (uint32_t)gap > ri16) continue;     /* gap below the arc */
                                if (r16 < inner) continue;
                                if ((uint32_t)dp * (r16 >> 4) <= hw * (PER_RADIAN >> 4)) { q->tick = (uint8_t)ticks_major[k]; break; }
                            }
                        }
                    }
                }
            }
        }
        g->npix = n;
    }

    /* text sizes: number about 0.40 R tall, words about 0.13 R */
    {
        int hd = (R * 410) >> 10, hw = (R * 140) >> 10, k;
        for (k = 0; k < G_DOT + 2; ++k)
            if (!make_sprite(&g->big[k], k, hd) || !make_sprite(&g->small[k], k, (hw * 1100) >> 10)) {
                hud_gauge_free(g);
                return 0;
            }
        for (k = 0; k < 3; ++k)
            if (!make_sprite(&g->word[k], G_BOOST + k, hw)) { hud_gauge_free(g); return 0; }
        /* the '.' sits where it would in "18.5", so the number grows to the left and never jumps */
        g->big_point_x = (g->cx2 >> 1) + ((g->big[0].w - g->big[G_DOT].w) >> 1);
        g->num_y = (g->cy2 >> 1) - (g->big[0].h >> 1) - (R >> 5);
        g->boost_y = g->num_y - hw - (R >> 4);
        g->psi_y = g->num_y + g->big[0].h + (R >> 5);
        g->peak_y = (g->cy2 >> 1) + ((R * 560) >> 10);
        if (g->peak_y + g->small[0].h > h - 2) g->peak_y = h - 2 - g->small[0].h;
    }
    return g;
}

void hud_gauge_free(struct hud_gauge *g) {
    int k;
    if (!g) return;
    for (k = 0; k < G_DOT + 2; ++k) { free(g->big[k].a); free(g->small[k].a); }
    for (k = 0; k < 3; ++k) free(g->word[k].a);
    free(g->pix);
    free(g);
}

void hud_gauge_clear(uint32_t *buf, unsigned stride, unsigned w, unsigned h) {
    unsigned x, y;
    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x) buf[y * stride + x] = BLACK;
}

/* ---------- frame ---------- */

static int draw_number(uint32_t *buf, unsigned stride, const struct hud_gauge *g, const struct sprite *set,
                       int tenths, int ok, int point_x, int y, uint32_t color, int centre) {
    int gi[8], n = number_glyphs(tenths, ok, gi), k, dot = -1, xpos, width = 0;
    for (k = 0; k < n; ++k) { if (gi[k] == G_DOT) dot = k; width += set[gi[k]].w; }
    if (centre || dot < 0) {
        xpos = point_x - (width >> 1);
    } else {
        xpos = point_x;
        for (k = dot - 1; k >= 0; --k) xpos -= set[gi[k]].w;
    }
    for (k = 0; k < n; ++k) {
        blit(buf, stride, g, &set[gi[k]], xpos, y, color);
        xpos += set[gi[k]].w;
    }
    return xpos;
}

void hud_gauge_draw(const struct hud_gauge *g, uint32_t *buf, unsigned stride,
                    int tenths, int peak_tenths, int ok) {
    unsigned i, pv = ok ? value_p(g, tenths) : 0, pk = value_p(g, peak_tenths);
    int show_peak = ok && peak_tenths > g->min && peak_tenths > tenths;
    uint32_t peak_hw16 = (uint32_t)(g->R >> 6) * 16u + 24u;
    uint32_t *base = buf + (unsigned)g->y * stride + (unsigned)g->x;
    unsigned y;

    for (y = 0; y < (unsigned)g->h; ++y) {
        uint32_t *row = base + y * stride;
        unsigned x;
        for (x = 0; x < (unsigned)g->w; ++x) row[x] = BLACK;
    }

    for (i = 0; i < g->npix; ++i) {
        const struct px *q = &g->pix[i];
        uint32_t c = 0;
        unsigned a = q->alpha;
        if (q->kind == K_ARC) {
            if (!a) continue;
            if (ok && q->p <= pv && pv > 0)
                c = q->p < g->p_zero ? C_VACUUM : q->p < g->p_warn ? C_BOOST : C_HIGH;
            else
                c = C_TRACK;
        } else if (q->tick) {
            c = q->tick >= 2 ? C_MAJOR : C_MINOR;
        }
        if (show_peak) {
            unsigned dp = q->p > pk ? q->p - pk : pk - q->p;
            if ((uint32_t)dp * (uint32_t)(q->r16 >> 4) <= peak_hw16 * (PER_RADIAN >> 4) && q->kind == K_ARC) c = C_PEAK;
        }
        if (!c) continue;
        base[(q->off >> 16) * stride + (q->off & 0xFFFFu)] = shade(c, a + (a >> 7));
    }

    draw_number(buf, stride, g, g->big, tenths, ok, g->big_point_x, g->num_y, C_TEXT, 0);
    blit(buf, stride, g, &g->word[0], (g->cx2 >> 1) - (g->word[0].w >> 1), g->boost_y, C_LABEL);
    blit(buf, stride, g, &g->word[1], (g->cx2 >> 1) - (g->word[1].w >> 1), g->psi_y, C_LABEL);
    if (ok && peak_tenths > g->min) {
        int gi[8], n = number_glyphs(peak_tenths, 1, gi), k, width = g->word[2].w + (g->R >> 4);
        int xpos;
        for (k = 0; k < n; ++k) width += g->small[gi[k]].w;
        xpos = (g->cx2 >> 1) - (width >> 1);
        blit(buf, stride, g, &g->word[2], xpos, g->peak_y + ((g->small[0].h - g->word[2].h) >> 1), C_LABEL);
        xpos += g->word[2].w + (g->R >> 4);
        for (k = 0; k < n; ++k) { blit(buf, stride, g, &g->small[gi[k]], xpos, g->peak_y, C_PEAK); xpos += g->small[gi[k]].w; }
    }
}
