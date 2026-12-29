// SPDX-License-Identifier: AGPL-3.0-or-later
/* grain.c on the host, and built for aarch64 its NEON paths: both must give GRAIN_SUM. */
#include "../view/grain.c"
#include "../view/picture.c"
#include <stdio.h>
#include <stdlib.h>
#define GRAIN_SUM 0xb51f1da7u

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s: ", #c); printf(__VA_ARGS__); puts(""); } } while (0)

static uint32_t rng = 0x2468ace1u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static double gauss(void) { double t = -6; for (int i = 0; i < 12; i++) t += (rnd() & 0xffffff) / 16777216.0; return t; }

static field_t f, was;
static grain_t g;
enum { GREY = 110, WHITE = 200, STROKE = 300, ROW = 90, EDGE = 420 };

/* What the filter must know apart: a grey field with a stroke 3 pixels wide, a white row, and brighter from EDGE on. The
 * noise is FM's, growing with the frequency: 2.4 x the tip's (in luma codes), as the decoder leaves it without field_calm */
static int clean(int l, int x) { return l == ROW || (x >= STROKE && x < STROKE + 3) ? WHITE : x >= EDGE ? GREY + 40 : GREY; }
static void field(double tip)
{
    f.h = 240;
    memset(f.tip, tip < 63.75 ? (int)(tip * 4 + 0.5) : 255, sizeof f.tip);
    for (int l = 0; l < f.h; l++) {
        double old = gauss();
        for (int x = 0; x < FIELD_W; x++) {
            const double n = gauss();
            const double v = clean(l, x) + 2.4 * tip * (n - old) * M_SQRT1_2;
            f.y[l][x] = (uint8_t)lrint(v < 0 ? 0 : v > 255 ? 255 : v);
            old = n;
        }
    }
    was = f;
}
static void filter(int step) { for (int l = 0; l < f.h; l += step) field_grain(&g, &f, l, l + step < f.h ? l + step : f.h); }
static double off(const field_t *a, int l0, int l1, int x0, int x1, double *mean)
{
    double s = 0, q = 0;
    const int n = (l1 - l0) * (x1 - x0);
    for (int l = l0; l < l1; l++) for (int x = x0; x < x1; x++) { const double d = a->y[l][x] - clean(l, x); s += d; q += d * d; }
    if (mean) *mean = s / n;
    return sqrt(q / n - s / n * s / n);
}
static double mean_of(const field_t *a, int l0, int l1, int x0, int x1)
{
    double s = 0;
    for (int l = l0; l < l1; l++) for (int x = x0; x < x1; x++) s += a->y[l][x];
    return s / ((l1 - l0) * (x1 - x0));
}

static void levels(void)
{
    for (int bare = 0; bare < 2; bare++) for (int i = 0; i < 3; i++) {
        const double tip = (const double[]){ 2, 4, 8 }[i];
        g_calm = !bare;
        memset(&g, 0, sizeof g);
        for (int k = 0; k < 3; k++) { field(bare ? tip : tip * 0.6); if (!bare) memset(f.tip, (int)(tip * 4), sizeof f.tip); filter(8); }
        double mean;
        const double before = off(&was, 100, 230, 20, 280, NULL), after = off(&f, 100, 230, 20, 280, &mean);
        CHECK(after < 0.6 * before, "tip %.0f: grain %.2f, was %.2f", tip, after, before);
        CHECK(fabs(mean) < 0.12, "tip %.0f: no brighter and no darker: %.3f", tip, mean);
        if (tip > 4) continue;          /* at 8 a stroke of 90 codes is no longer sure */
        const double stroke = mean_of(&f, 100, 230, STROKE, STROKE + 3) - GREY, row = mean_of(&f, ROW, ROW + 1, 20, 280) - GREY, under = mean_of(&f, ROW + 1, ROW + 2, 20, 280) - GREY;
        CHECK(stroke > 0.97 * (WHITE - GREY), "tip %.0f: a thin stroke keeps %.1f of %d", tip, stroke, WHITE - GREY);
        CHECK(row > 0.97 * (WHITE - GREY) && under < 2, "tip %.0f: a white row keeps %.1f, the one under it has %.1f of it", tip, row, under);
        const double step = mean_of(&f, 100, 230, EDGE, EDGE + 2) - mean_of(&f, 100, 230, EDGE - 2, EDGE), stepped = mean_of(&was, 100, 230, EDGE, EDGE + 2) - mean_of(&was, 100, 230, EDGE - 2, EDGE);
        CHECK(tip > 2 || step > 0.9 * stepped, "tip %.0f: an edge of 40 codes keeps %.1f of %.1f", tip, step, stepped);
    }
    g_calm = 1;
}

static void left_alone(void)
{
    memset(&g, 0, sizeof g);
    for (int k = 0; k < 3; k++) { field(0.75); filter(8); }
    CHECK(!memcmp(f.y, was.y, sizeof f.y), "a clean picture is the same to the byte");
    /* a burst over ten of its lines, which field_calm has replaced: the noise is back under FROM some 20 lines later */
    field(0.75);
    memset(f.tip + 60, 255, 10);
    filter(8);
    CHECK(!memcmp(f.y[110], was.y[110], sizeof f.y[0] * 100), "a burst is not taken for the picture's noise for long");
    for (int k = 0; k < 2; k++) { field(4); filter(8); }
    g_grain = 0;
    field(4); filter(8);
    CHECK(!memcmp(f.y, was.y, sizeof f.y), "off: untouched");
    g_grain = 1;
}

static uint32_t sum(uint32_t h) { for (int l = 0; l < f.h; l++) for (int x = 0; x < FIELD_W; x++) h = (h ^ f.y[l][x]) * 16777619u; return h; }

int main(void)
{
    g_grain = 1;
    levels();
    left_alone();
    /* noise of every size, full black next to full white, and the lines handed on in other steps */
    uint32_t h[2] = { 2166136261u, 2166136261u };
    for (int s = 0; s < 2; s++) {
        rng = 0x13579bdfu;
        memset(&g, 0, sizeof g);
        for (int k = 0; k < 24; k++) {
            g_calm = k % 5 != 4;
            field(k * k / 8.0);               /* to 66 codes: tip_noise ends at 63.75 */
            for (int l = 0; l < f.h; l++) if (l % 7 == k % 7) for (int x = 0; x < FIELD_W; x++) f.y[l][x] = (uint8_t)(rnd() >> 24);
            filter(s ? 8 : 1 + k);
            h[s] = sum(h[s]);
        }
    }
    CHECK(h[0] == h[1], "in other steps: %08x and %08x", h[0], h[1]);
    CHECK(h[1] == GRAIN_SUM, "NEON and C differ, or the filter has changed: %08x", h[1]);
    if (fails) return 1;
    puts("grain: ok");
    return 0;
}
