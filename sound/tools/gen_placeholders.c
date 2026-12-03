/*
 * gen_placeholders.c -- synthesize placeholder WAVs for every Rogue
 * sound event, so the sound system can be heard and tuned before real
 * assets are chosen.  Simple oscillator/noise effects, plus physically
 * modelled ones (struck glass, plates, bars, bells, drums: ../modal.c)
 * for the magic and fanfare events that no recorded pack covers.
 * Output is original, so no licensing questions.  Writes mono 16-bit 22050 Hz (which also exercises the
 * loader's resampler).
 *
 *     gen_placeholders <output-dir>
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../modal.h"

#define RATE 22050
#define PI   3.14159265358979

enum { SQUARE, SAW, SINE, NOISE, TRI };

typedef struct {
    int    wave;
    double f0, f1;          /* start / end frequency (Hz), swept exponentially */
    double ms;              /* length */
    double attack_ms;
    double vol;             /* 0..1 */
    double delay_ms;        /* start offset within the file */
} tone;

typedef struct {
    const char *file;
    tone        t[4];       /* up to 4 layered or sequenced tones */
} sfx;

static const sfx table[] = {
    { "player_hit",    {{ NOISE, 900, 200,  90, 2, .8, 0 }, { SQUARE, 220, 90, 70, 1, .4, 0 }} },
    { "player_hit_1",  {{ NOISE, 1100, 250, 80, 2, .8, 0 }, { SQUARE, 200, 80, 60, 1, .4, 0 }} },
    { "player_crit",   {{ NOISE, 1400, 150, 140, 2, .9, 0 }, { SQUARE, 330, 70, 130, 1, .5, 0 }} },
    { "player_miss",   {{ NOISE, 3000, 600, 120, 30, .35, 0 }} },
    { "monster_hit",   {{ NOISE, 500, 120, 130, 2, .9, 0 }, { SAW, 140, 50, 120, 1, .5, 0 }} },
    { "monster_miss",  {{ NOISE, 2200, 500, 110, 30, .3, 0 }} },
    { "monster_die",   {{ SQUARE, 400, 60, 320, 2, .5, 0 }, { NOISE, 600, 100, 250, 5, .4, 0 }} },
    { "throw",         {{ NOISE, 4000, 1500, 150, 20, .3, 0 }} },
    /* bow: a low plucked "twang" that bends down, plus a string snap */
    { "shoot",         {{ TRI, 190, 120, 260, 1, .7, 0 }, { SAW, 380, 230, 140, 1, .25, 0 },
                        { NOISE, 6000, 3000, 25, 1, .35, 0 }} },
    { "shoot_1",       {{ TRI, 210, 135, 240, 1, .7, 0 }, { SAW, 420, 260, 120, 1, .25, 0 },
                        { NOISE, 6500, 3000, 25, 1, .35, 0 }} },
    { "missile_hit",   {{ NOISE, 700, 250, 70, 1, .7, 0 }, { TRI, 160, 90, 90, 1, .5, 0 }} },
    { "missile_miss",  {{ TRI, 900, 700, 40, 1, .4, 0 }, { TRI, 700, 600, 40, 1, .3, 70 },
                        { TRI, 800, 650, 30, 1, .2, 130 }} },
    { "pickup",        {{ SQUARE, 660, 660, 60, 1, .35, 0 }, { SQUARE, 990, 990, 90, 1, .35, 60 }} },
    { "gold",          {{ SQUARE, 1320, 1320, 50, 1, .3, 0 }, { SQUARE, 1760, 1760, 140, 1, .3, 50 }} },
    { "drop",          {{ TRI, 300, 120, 120, 1, .6, 0 }} },
    { "equip",         {{ NOISE, 2500, 1200, 60, 1, .4, 0 }, { TRI, 500, 450, 120, 1, .4, 40 }} },
    { "unequip",       {{ TRI, 450, 500, 100, 1, .4, 0 }, { NOISE, 1200, 2500, 60, 1, .3, 60 }} },
    { "read",          {{ NOISE, 5000, 2000, 250, 60, .25, 0 }, { SINE, 880, 1320, 300, 80, .25, 150 }} },
    { "eat",           {{ NOISE, 700, 500, 70, 2, .5, 0 }, { NOISE, 700, 500, 70, 2, .5, 140 }, { NOISE, 700, 500, 70, 2, .5, 280 }} },
    { "stairs",        {{ TRI, 392, 392, 110, 2, .5, 0 }, { TRI, 330, 330, 110, 2, .5, 110 }, { TRI, 262, 262, 110, 2, .5, 220 }, { TRI, 196, 196, 250, 2, .5, 330 }} },
    { "door",          {{ SAW, 160, 110, 220, 20, .25, 0 }} },
    { "trap",          {{ SQUARE, 90, 60, 200, 1, .5, 0 }, { NOISE, 300, 100, 200, 1, .6, 0 }} },
};

static double
osc(int wave, double phase)
{
    double p = phase - floor(phase);
    switch (wave) {
    case SQUARE: return p < .5 ? 1 : -1;
    case SAW:    return 2 * p - 1;
    case SINE:   return sin(2 * PI * p);
    case TRI:    return p < .5 ? 4 * p - 1 : 3 - 4 * p;
    }
    return 0;
}

static void
put16(FILE *fp, unsigned v)  { fputc((int)(v & 255), fp); fputc((int)((v >> 8) & 255), fp); }
static void
put32(FILE *fp, unsigned long v) { put16(fp, (unsigned)(v & 0xFFFF)); put16(fp, (unsigned)(v >> 16)); }

static int
render(const sfx *s, const char *dir)
{
    double total_ms = 0, *mix;
    long n, i;
    int k;
    char path[600];
    FILE *fp;
    unsigned long seed = 12345;

    for (k = 0; k < 4 && s->t[k].ms > 0; k++)
        if (s->t[k].delay_ms + s->t[k].ms > total_ms)
            total_ms = s->t[k].delay_ms + s->t[k].ms;
    n = (long)(total_ms * RATE / 1000) + 1;
    mix = (double *)calloc((size_t)n, sizeof *mix);
    if (mix == NULL)
        return 0;

    for (k = 0; k < 4 && s->t[k].ms > 0; k++) {
        const tone *t = &s->t[k];
        long start = (long)(t->delay_ms * RATE / 1000);
        long len = (long)(t->ms * RATE / 1000);
        long att = (long)(t->attack_ms * RATE / 1000) + 1;
        double phase = 0, held = 0, hold_phase = 1;
        for (i = 0; i < len && start + i < n; i++) {
            double x = (double)i / len;
            double f = t->f0 * pow(t->f1 / t->f0, x);
            double env = (i < att ? (double)i / att : 1.0) * pow(1 - x, 1.6);
            double v;
            phase += f / RATE;
            if (t->wave == NOISE) {
                /* sample-and-hold noise: pitch sets how often it changes */
                hold_phase += f * 2 / RATE;
                if (hold_phase >= 1) {
                    hold_phase -= floor(hold_phase);
                    seed = seed * 1103515245UL + 12345UL;
                    held = ((seed >> 16) & 0x7FFF) / 16383.5 - 1;
                }
                v = held;
            } else
                v = osc(t->wave, phase);
            mix[start + i] += v * env * t->vol;
        }
    }

    sprintf(path, "%.500s/%s.wav", dir, s->file);
    if ((fp = fopen(path, "wb")) == NULL) {
        free(mix);
        return 0;
    }
    fwrite("RIFF", 1, 4, fp); put32(fp, 36 + (unsigned long)n * 2);
    fwrite("WAVEfmt ", 1, 8, fp); put32(fp, 16);
    put16(fp, 1); put16(fp, 1); put32(fp, RATE); put32(fp, RATE * 2);
    put16(fp, 2); put16(fp, 16);
    fwrite("data", 1, 4, fp); put32(fp, (unsigned long)n * 2);
    for (i = 0; i < n; i++) {
        double v = mix[i] * 0.7;
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        put16(fp, (unsigned)(short)(v * 32767) & 0xFFFF);
    }
    fclose(fp);
    free(mix);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Ambience                                                            */
/* ------------------------------------------------------------------ */

#define AMB_VARIANTS 6

static unsigned long nseed = 99991;

static double
white(void)
{
    nseed = nseed * 1103515245UL + 12345UL;
    return (double)((nseed >> 8) & 0xFFFF) / 32767.5 - 1;
}

/* one-pole lowpass coefficient for a cutoff in Hz */
static double
lp_coef(double hz)
{
    return 1 - exp(-2 * PI * hz / RATE);
}

static int
write_wav(const char *dir, const char *name, const double *l, const double *r,
          long n, double gain)
{
    char path[600];
    FILE *fp;
    long i;
    int ch = r ? 2 : 1;
    double peak = 1e-9;

    for (i = 0; i < n; i++) {
        if (fabs(l[i]) > peak) peak = fabs(l[i]);
        if (r && fabs(r[i]) > peak) peak = fabs(r[i]);
    }
    sprintf(path, "%.500s/%s.wav", dir, name);
    if ((fp = fopen(path, "wb")) == NULL)
        return 0;
    fwrite("RIFF", 1, 4, fp); put32(fp, 36 + (unsigned long)n * 2 * ch);
    fwrite("WAVEfmt ", 1, 8, fp); put32(fp, 16);
    put16(fp, 1); put16(fp, (unsigned)ch); put32(fp, RATE);
    put32(fp, (unsigned long)RATE * 2 * ch);
    put16(fp, (unsigned)(2 * ch)); put16(fp, 16);
    fwrite("data", 1, 4, fp); put32(fp, (unsigned long)n * 2 * ch);
    for (i = 0; i < n; i++) {
        put16(fp, (unsigned)(short)(l[i] / peak * gain * 32767) & 0xFFFF);
        if (r)
            put16(fp, (unsigned)(short)(r[i] / peak * gain * 32767) & 0xFFFF);
    }
    fclose(fp);
    return 1;
}

/*
 * Seamless stereo bed: filtered noise (air / distant water) plus a low
 * drone that gets lower and louder with depth.  Rendered with an extra
 * tail that is crossfaded into the head so the loop point is invisible.
 */
static int
make_bed(const char *dir, const char *name, double cutoff, double noise_vol,
         double drone_hz, double drone_vol, double wobble_hz, double wind)
{
    const long n = RATE * 20, xf = RATE * 2;
    double *l = (double *)calloc((size_t)(n + xf), sizeof(double));
    double *r = (double *)calloc((size_t)(n + xf), sizeof(double));
    double fl = 0, fr = 0, fl2 = 0, fr2 = 0, a = lp_coef(cutoff);
    double peak = 1e-9, peak_full = 1e-9;      /* with the wind as it is, and at full */
    long i;
    int ok;

    if (l == NULL || r == NULL) {
        free(l); free(r);
        return 0;
    }
    for (i = 0; i < n + xf; i++) {
        double t = (double)i / RATE;
        /*
         * A slow, shallow swell so the wind breathes without whooshing:
         * about 2 dB over the whole 20 s loop (whole cycles, so it loops).
         */
        double swell = 0.88 + 0.07 * sin(2 * PI * t / 20) + 0.05 * sin(2 * PI * t / 10 + 1);
        double drone;
        fl += a * (white() - fl); fl2 += a * (fl - fl2);
        fr += a * (white() - fr); fr2 += a * (fr - fr2);
        /* frequencies are whole cycles per 20 s so the drone loops too */
        drone = drone_vol * (sin(2 * PI * drone_hz * t) +
                             0.5 * sin(2 * PI * (drone_hz * 1.5) * t +
                                       2 * sin(2 * PI * wobble_hz * t)));
        /*
         * The noise is the wind.  `wind` turns it down against the drone,
         * and the level is set as if it were at full, so turning it down
         * makes the bed quieter rather than renormalising it back up.
         */
        l[i] = fl2 * noise_vol * wind * swell * 6 + drone;
        r[i] = fr2 * noise_vol * wind * swell * 6 + drone * 0.9;
        peak = fmax(peak, fmax(fabs(l[i]), fabs(r[i])));
        peak_full = fmax(peak_full, fmax(fabs(fl2 * noise_vol * swell * 6 + drone),
                                         fabs(fr2 * noise_vol * swell * 6 + drone * 0.9)));
    }
    for (i = 0; i < xf; i++) {
        double w = (double)i / xf;
        l[i] = l[i] * w + l[n + i] * (1 - w);
        r[i] = r[i] * w + r[n + i] * (1 - w);
    }
    ok = write_wav(dir, name, l, r, n, 0.55 * peak / peak_full);
    free(l); free(r);
    return ok;
}

typedef double (*shot_fn)(long i, long n, int var, double *state);

static int
make_shot(const char *dir, const char *name, double seconds, shot_fn fn,
          int var, double gain)
{
    long n = (long)(seconds * RATE), i;
    double *buf = (double *)calloc((size_t)n, sizeof(double));
    double state[8] = { 0 };
    int ok;

    if (buf == NULL)
        return 0;
    for (i = 0; i < n; i++)
        buf[i] = fn(i, n, var, state);
    ok = write_wav(dir, name, buf, NULL, n, gain);
    free(buf);
    return ok;
}

/*
 * A bubble trapped under water rings like a little bell whose pitch rises
 * as it dies away (the bubble model of K. van den Doel, "Physically based
 * models for liquid sounds", 2005): for a bubble of radius r metres it
 * starts at f0 = 3.26 / r Hz, damps at d = 0.13 / r + 0.0072 r^-1.5 per
 * second, and its pitch climbs as f0 (1 + 0.1 d t).
 */
static void
bubble(double *buf, long n, long at, double r, double amp)
{
    double f0 = 3.26 / r, d = 0.13 / r + 0.0072 * pow(r, -1.5), ph = 0;
    long i;

    for (i = at; i < n; i++) {
        double t = (double)(i - at) / RATE, e = exp(-d * t);
        if (e < 1e-4)
            break;
        ph += 2 * PI * f0 * (1 + 0.1 * d * t) / RATE;
        buf[i] += amp * e * sin(ph) * (t < 0.0005 ? t / 0.0005 : 1);
    }
}

/*
 * A drop falling into a pool: a faint bright tick as it hits, then the
 * bubble it pulls under rings (a "plink"), and some drops trap a second,
 * smaller bubble a moment later.  Bigger drops make lower "plops".  No
 * echoes here: the game adds the cave's.
 */
static void
fill_drip(double *buf, long n, int var)
{
    static const double radius_mm[8] = { 3.0, 2.2, 4.2, 2.7, 5.5, 3.5, 1.9, 4.8 };
    double r = radius_mm[var & 7] / 1000 * (1 + 0.05 * white()), lp = 0;
    long tick = RATE / 400, i, at;

    for (i = 0; i < tick && i < n; i++) {      /* the hit: 2.5 ms of hiss */
        double w = white();
        lp += lp_coef(2500) * (w - lp);
        buf[i] += 0.25 * (w - lp) * (1 - (double)i / tick);
    }
    at = (long)((0.006 + 0.002 * var) * RATE);
    bubble(buf, n, at, r, 1.0);
    if (var % 3 != 0)                           /* a second, smaller bubble */
        bubble(buf, n, at + (long)((0.025 + 0.008 * var) * RATE), r * 0.62, 0.35);
}

/* wind gust: band-limited noise under a slow swell */
static double
shot_gust(long i, long n, int var, double *st)
{
    double x = (double)i / n, env = pow(sin(PI * x), 2 + var % 2);
    double a = lp_coef(500 + 400 * sin(PI * x) + var * 120);
    st[0] += a * (white() - st[0]);
    st[1] += lp_coef(90) * (st[0] - st[1]);
    return (st[0] - st[1]) * env;
}

/* creak: slowly bending sawtooth buzz with a grainy amplitude */
static double
shot_creak(long i, long n, int var, double *st)
{
    double x = (double)i / n, f = 70 + 40 * sin(PI * x * (1 + var * .5));
    double env = sin(PI * x) * (0.6 + 0.4 * (white() > 0.2));
    st[0] += f / RATE;
    st[0] -= floor(st[0]);
    st[1] += lp_coef(900) * ((2 * st[0] - 1) * env - st[1]);
    return st[1];
}

/* falling pebbles: a handful of short decaying clicks */
static double
shot_stone(long i, long n, int var, double *st)
{
    double v = 0;
    int k;
    (void)n; (void)st;
    for (k = 0; k < 5 + var; k++) {
        long at = (long)((0.05 + k * 0.09 + 0.04 * sin(k * 7.3 + var)) * RATE);
        long d = i - at;
        if (d >= 0 && d < RATE / 25)
            v += white() * exp(-d / (RATE * 0.006)) * (1 - k * 0.12);
    }
    return v;
}

/* ------------------------------------------------------------------ */
/* Modal (physically modelled) effects -- see ../modal.h               */
/* ------------------------------------------------------------------ */

typedef struct {
    int   kind;
    float freq, decay, tone, pos, bright, stretch;
    float amp;
    float hard;         /* mallet hardness Hz; 0 = no mallet */
    float noise_ms;     /* >0: also excite with a noise burst this long */
    float at_ms;
    float noise_cutoff; /* Hz; zero selects the usual 3 kHz */
    float contact;      /* amount of the unpitched contact sound in the mix */
} strike;

#define MAX_STRIKES 8

typedef struct {
    const char *file;
    double      secs;
    strike      s[MAX_STRIKES];
    int         bubbles;        /* quaff: rising gulps after the clink */
} modal_sfx;

static const modal_sfx modal_table[] = {
    /* A brief shaft tick followed by the damped thud of contact. */
    { "arrow_hit", 0.22, {
        { MODAL_BAR, 820, .053f, 1.1f, .24f, .55f, 0, .34f, 4600, 5, 0, 3900 },
        { MODAL_MEMBRANE, 142, .14f, 1.4f, .19f, .30f, 0, 1, 850, 15, 3, 1100 } } },
    { "arrow_hit_1", 0.24, {
        { MODAL_BAR, 755, .047f, 1.2f, .32f, .50f, 0, .30f, 3800, 7, 0, 3200 },
        { MODAL_MEMBRANE, 128, .16f, 1.5f, .26f, .28f, 0, 1, 720, 19, 5, 920 } } },
    { "arrow_hit_2", 0.21, {
        { MODAL_BAR, 905, .050f, 1.2f, .18f, .58f, 0, .38f, 5300, 4, 0, 4500 },
        { MODAL_MEMBRANE, 155, .13f, 1.3f, .22f, .32f, 0, 1, 980, 12, 2, 1350 } } },
    /* a glass bottle clinks, then three gulps */
    { "quaff", 0.85, {
        { MODAL_GLASS, 1250, 0.9f, 0.5f, 0.30f, 0.6f, 0, 1.0f, 5000, 0, 0 } }, 1 },
    /* a wand's charge rings through a thin metal plate, with a glassy edge */
    { "zap", 1.4, {
        { MODAL_PLATE, 420, 1.2f, 0.3f, 0.21f, 0.9f, 0.4f, 0.8f, 0, 90, 0 },
        { MODAL_GLASS, 2350, 0.6f, 0.4f, 0.20f, 0.8f, 0, 0.35f, 7000, 0, 20 } } },
    /* knock knock on hollow stone-and-wood, then a faint glint */
    { "secret", 1.0, {
        { MODAL_BAR, 170, 0.30f, 1.6f, 0.10f, 0.5f, 0, 1.0f, 2200, 0, 0 },
        { MODAL_BAR, 205, 0.30f, 1.6f, 0.12f, 0.5f, 0, 0.9f, 2200, 0, 130 },
        { MODAL_GLASS, 1568, 0.7f, 0.5f, 0.25f, 0.5f, 0, 0.25f, 6000, 0, 300 } } },
    /* a quick rising run of glass */
    { "teleport", 1.3, {
        { MODAL_GLASS, 587, 0.7f, 0.5f, 0.3f, 0.6f, 0, 0.6f, 5000, 0, 0 },
        { MODAL_GLASS, 784, 0.7f, 0.5f, 0.3f, 0.6f, 0, 0.6f, 5000, 0, 50 },
        { MODAL_GLASS, 1046, 0.7f, 0.5f, 0.3f, 0.6f, 0, 0.6f, 5000, 0, 100 },
        { MODAL_GLASS, 1397, 0.7f, 0.5f, 0.3f, 0.6f, 0, 0.6f, 5000, 0, 150 },
        { MODAL_GLASS, 1865, 0.9f, 0.5f, 0.3f, 0.6f, 0, 0.6f, 5000, 0, 200 },
        { MODAL_PLATE, 900, 0.8f, 0.4f, 0.3f, 0.8f, 0.3f, 0.25f, 0, 250, 0 } } },
    /* marimba arpeggio */
    { "level_up", 1.6, {
        { MODAL_MARIMBA, 523, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 0 },
        { MODAL_MARIMBA, 659, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 110 },
        { MODAL_MARIMBA, 784, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 220 },
        { MODAL_MARIMBA, 1047, 1.3f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 330 },
        { MODAL_BELL, 1047, 1.2f, 0.6f, 0.3f, 0.5f, 0, 0.15f, 4000, 0, 330 } } },
    /* longer marimba run, then a bell */
    { "win", 4.0, {
        { MODAL_MARIMBA, 523, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 0 },
        { MODAL_MARIMBA, 659, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 140 },
        { MODAL_MARIMBA, 784, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 280 },
        { MODAL_MARIMBA, 1047, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 420 },
        { MODAL_MARIMBA, 1319, 1.1f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 560 },
        { MODAL_MARIMBA, 1568, 1.4f, 1.0f, 0.22f, 0.4f, 0, 1.0f, 1600, 0, 700 },
        { MODAL_BELL, 523, 3.2f, 0.5f, 0.3f, 0.6f, 0, 0.2f, 3000, 0, 900 } } },
    /* a low bell tolls twice over a dull drum */
    { "death", 5.0, {
        { MODAL_MEMBRANE, 55, 1.2f, 0.8f, 0.1f, 0.3f, 0, 0.9f, 300, 0, 0 },
        { MODAL_BELL, 147, 3.5f, 0.6f, 0.3f, 0.5f, 0, 1.0f, 1500, 0, 0 },
        { MODAL_BELL, 147, 3.0f, 0.6f, 0.35f, 0.5f, 0, 0.8f, 1500, 0, 1700 } } },
};

/* add one strike into buf (mono, RATE) */
static void
add_strike(double *buf, long n, const strike *s)
{
    modal_res m;
    modal_mallet e;
    modal_params p;
    long start = (long)(s->at_ms * RATE / 1000), noise = (long)(s->noise_ms * RATE / 1000);
    long i;
    double lp = 0, a = lp_coef(s->noise_cutoff > 0 ? s->noise_cutoff : 3000);

    memset(&e, 0, sizeof e);
    p.freq = s->freq; p.decay = s->decay; p.tone = s->tone; p.position = s->pos;
    p.bright = s->bright; p.stretch = s->stretch; p.modes = 0;
    modal_setup(&m, s->kind, &p, (float)RATE, 0);
    if (s->hard > 0)
        mallet_strike(&e, 1.0f, s->hard, (float)RATE);
    for (i = start; i < n; i++) {
        long d = i - start;
        double x = s->hard > 0 ? mallet_tick(&e) : 0;
        if (d < noise) {                /* a swelling then fading hiss */
            double w = (double)d / noise;
            lp += a * (white() - lp);
            x += lp * sin(PI * w) * 0.08;
        }
        buf[i] += (modal_tick(&m, (float)x) + s->contact * x) * s->amp;
    }
}

static int
make_modal(const char *dir, const modal_sfx *fx)
{
    long n = (long)(fx->secs * RATE), i;
    double *buf = (double *)calloc((size_t)n, sizeof(double));
    int k, ok;

    if (buf == NULL)
        return 0;
    nseed = 4242;
    for (k = 0; k < MAX_STRIKES && fx->s[k].amp > 0; k++)
        add_strike(buf, n, &fx->s[k]);
    if (fx->bubbles)                    /* three rising gulps */
        for (k = 0; k < 3; k++) {
            long at = (long)((0.20 + k * 0.14) * RATE), len = (long)(0.09 * RATE);
            double ph = 0;
            for (i = 0; i < len && at + i < n; i++) {
                double x = (double)i / len, f = (260 + 40 * k) * pow(2.4, x);
                ph += f / RATE;
                buf[at + i] += 0.35 * sin(2 * PI * ph) * sin(PI * x) * sin(PI * x);
            }
        }
    for (i = 0; i < n / 20; i++)        /* gentle fade over the last 5% */
        buf[n - 1 - i] *= (double)i / (n / 20);
    ok = write_wav(dir, fx->file, buf, NULL, n, 0.7);
    free(buf);
    return ok;
}

/* Air passing a swinging weapon: a band of noise opens and closes over
 * the stroke. Incoming swings have a lower register and a longer tail. */
static double
shot_swish(long i, long n, int variant, double *state)
{
    int incoming = variant >= 3;
    double phase = (double)i / (n - 1);
    double envelope = sin(PI * phase);
    double cutoff = (incoming ? 1800 : 3200) + 2100 * envelope + 180 * (variant % 3);
    state[0] += lp_coef(cutoff) * (white() - state[0]);
    state[1] += lp_coef(cutoff * .48) * (state[0] - state[1]);
    return (state[0] - state[1]) * envelope * envelope;
}

/* Generate related performances of each gesture. The contact transient gives
 * the strike definition even when the resonant body is deliberately muffled. */
static int
make_modeled_pack(const char *dir)
{
    static const modal_sfx gestures[] = {
        { "shoot", .28, {
            { MODAL_STRING, 183, .15f, 1.2f, .30f, .48f, .01f, 1, 2400, 8, 0, 3300, .32f },
            { MODAL_BAR, 292, .08f, 1.5f, .22f, .30f, 0, .32f, 900, 0, 4 } } },
        { "player_hit", .23, {
            { MODAL_BAR, 485, .083f, 1.3f, .23f, .55f, 0, .48f, 4300, 9, 0, 4200, .30f },
            { MODAL_MEMBRANE, 136, .15f, 1.2f, .16f, .29f, 0, 1, 850, 13, 3 } } },
        { "player_crit", .33, {
            { MODAL_PLATE, 645, .19f, .85f, .19f, .65f, 0, .74f, 5300, 6, 0, 4800, .36f },
            { MODAL_MEMBRANE, 116, .19f, 1.3f, .21f, .38f, 0, 1, 1200, 18, 5 } } },
        { "monster_hit", .31, {
            { MODAL_MEMBRANE, 95, .20f, 1.4f, .18f, .38f, 0, 1, 1250, 20, 0, 1400, .26f },
            { MODAL_BAR, 222, .07f, 1.5f, .34f, .24f, 0, .45f, 1200, 7, 8 } } },
        /* A falling three-note wooden rattle resolves into a low body thud. */
        { "monster_die", .53, {
            { MODAL_BAR, 420, .10f, 1.3f, .26f, .52f, 0, .70f, 2200, 4, 0 },
            { MODAL_BAR, 298, .11f, 1.2f, .29f, .46f, 0, .75f, 1700, 5, 76 },
            { MODAL_BAR, 189, .17f, 1.2f, .22f, .40f, 0, .88f, 1150, 8, 158 },
            { MODAL_MEMBRANE, 91, .20f, 1.3f, .18f, .28f, 0, 1, 800, 16, 166 } } },
        { "gold", .36, {
            { MODAL_PLATE, 1560, .20f, .65f, .18f, .58f, 0, 1, 5800, 0, 0 },
            { MODAL_PLATE, 1890, .19f, .75f, .26f, .52f, 0, .59f, 4900, 0, 38 } } }
    };
    for (int v = 0; v < 6; ++v) {
        const char *event = v < 3 ? "player_miss" : "monster_miss";
        char name[32];
        if (v % 3)
            snprintf(name, sizeof name, "%s_%d", event, v % 3);
        else
            snprintf(name, sizeof name, "%s", event);
        nseed = 6203 + v;
        if (!make_shot(dir, name, (v < 3 ? .125 : .18) + .008 * (v % 3),
                       shot_swish, v, .53))
            return 0;
    }
    for (size_t g = 0; g < sizeof gestures / sizeof gestures[0]; ++g) {
        for (int v = 0; v < 3; ++v) {
            modal_sfx fx = gestures[g];
            char name[64];
            if (v) {
                snprintf(name, sizeof name, "%s_%d", fx.file, v);
                fx.file = name;
            }
            for (int k = 0; k < MAX_STRIKES && fx.s[k].amp > 0; ++k) {
                strike *s = &fx.s[k];
                s->pos += .037f * v;
                s->hard *= 1.f - .09f * v;
                s->freq *= 1.f + (k ? .028f : -.024f) * v;
                s->at_ms *= 1.f + .13f * v;
            }
            if (!make_modal(dir, &fx)) {
                fprintf(stderr, "failed: %s\n", fx.file);
                return 0;
            }
        }
    }
    return 1;
}

/* bowed glass: noise rubbed slowly around a glass, the pitch sagging */
static void
fill_eerie(double *buf, long n, int var)
{
    modal_res m;
    modal_params p;
    double lp = 0, a = lp_coef(1200);
    float f0 = 190.0f + var * 29.0f;
    long i;

    p.freq = f0; p.decay = 2.5f; p.tone = 0.4f; p.position = 0.2f + var * 0.04f;
    p.bright = 0.6f; p.stretch = 0; p.modes = 0;
    modal_setup(&m, MODAL_GLASS, &p, (float)RATE, 0);
    for (i = 0; i < n; i++) {
        double x = (double)i / n, env = pow(sin(PI * x), 1.5);
        if ((i & 255) == 0) {           /* retune without stopping the ring */
            p.freq = f0 * (float)pow(0.85, x);
            modal_setup(&m, MODAL_GLASS, &p, (float)RATE, 1);
        }
        lp += a * (white() - lp);
        buf[i] = modal_tick(&m, (float)(lp * env * 0.02));
    }
}

/* distant drums in the deep: soft thumps on a big membrane, rumbling */
static void
fill_rumble(double *buf, long n, int var)
{
    modal_res m;
    modal_mallet e;
    modal_params p;
    double lp = 0, lp2 = 0, a = lp_coef(120);
    long i, next = 0;
    int hits = 0;

    memset(&e, 0, sizeof e);
    p.freq = 42.0f + var * 5.0f; p.decay = 2.2f; p.tone = 1.0f; p.position = 0.15f;
    p.bright = 0.3f; p.stretch = 0; p.modes = 0;
    modal_setup(&m, MODAL_MEMBRANE, &p, (float)RATE, 0);
    for (i = 0; i < n; i++) {
        double x = (double)i / n;
        float in;
        if (i == next && hits < 2 + var % 3) {
            mallet_strike(&e, (float)(0.6 + 0.4 * (white() + 1) / 2), 250.0f, (float)RATE);
            next = i + (long)((0.35 + 0.25 * (white() + 1)) * RATE);
            hits++;
        }
        lp += a * (white() - lp);
        lp2 += a * (lp - lp2);
        in = mallet_tick(&e) + (float)(lp2 * pow(sin(PI * x), 2) * 0.05);
        buf[i] = modal_tick(&m, in);
    }
}

static int
make_fill(const char *dir, const char *name, double seconds,
          void (*fill)(double *, long, int), int var, double gain)
{
    long n = (long)(seconds * RATE), i, fade = RATE / 10;
    double *buf = (double *)calloc((size_t)n, sizeof(double));
    int ok;

    if (buf == NULL)
        return 0;
    fill(buf, n, var);
    for (i = 0; i < fade && i < n; i++)
        buf[n - 1 - i] *= (double)i / fade;
    ok = write_wav(dir, name, buf, NULL, n, gain);
    free(buf);
    return ok;
}

static int
make_ambience(const char *dir)
{
    static const struct {
        const char *name; double secs; shot_fn fn;
        void (*fill)(double *, long, int); double gain;
    } kinds[] = {
        { "amb_drip",   0.35, NULL,        fill_drip,   0.55 },
        { "amb_gust",   3.0,  shot_gust,   NULL,        0.50 },
        { "amb_rumble", 3.5,  NULL,        fill_rumble, 0.70 },
        { "amb_creak",  1.6,  shot_creak,  NULL,        0.40 },
        { "amb_stone",  0.8,  shot_stone,  NULL,        0.45 },
        { "amb_eerie",  4.0,  NULL,        fill_eerie,  0.30 },
    };
    char name[64];
    size_t k;
    int v, ok = 0;

    /* name                cutoff noise  drone_hz vol   wobble wind */
    ok += make_bed(dir, "amb_bed_shallow", 700, 0.25,  0.0, 0.00, 0.05, 0.55);
    ok += make_bed(dir, "amb_bed_deep",    450, 0.25, 55.0, 0.04, 0.10, 0.55);
    ok += make_bed(dir, "amb_bed_abyss",   260, 0.22, 41.0, 0.08, 0.15, 0.55);
    ok += make_bed(dir, "amb_bed_depths",  160, 0.18, 31.0, 0.13, 0.20, 0.55);
    for (k = 0; k < sizeof kinds / sizeof kinds[0]; k++)
        for (v = 1; v <= AMB_VARIANTS; v++) {
            sprintf(name, "%s_%d", kinds[k].name, v);
            nseed = 99991UL * (unsigned long)(v + 7 * (int)k);   /* distinct noise */
            ok += kinds[k].fill != NULL
                ? make_fill(dir, name, kinds[k].secs * (0.75 + 0.1 * v),
                            kinds[k].fill, v, kinds[k].gain)
                : make_shot(dir, name, kinds[k].secs * (0.75 + 0.1 * v),
                            kinds[k].fn, v, kinds[k].gain);
        }
    return ok;
}

int
main(int argc, char **argv)
{
    size_t i;
    int ok = 0, mok = 0, amb;
    const int amb_expected = 4 + 6 * AMB_VARIANTS;

    if (argc != 2 && argc != 3) {
        fprintf(stderr, "usage: %s <placeholder-dir> [modeled-dir]\n", argv[0]);
        return 2;
    }
    for (i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (render(&table[i], argv[1]))
            ok++;
        else
            fprintf(stderr, "failed: %s\n", table[i].file);
    }
    for (i = 0; i < sizeof modal_table / sizeof modal_table[0]; i++) {
        if (make_modal(argv[1], &modal_table[i]))
            mok++;
        else
            fprintf(stderr, "failed: %s\n", modal_table[i].file);
    }
    amb = make_ambience(argv[1]);
    if (argc == 3 && !make_modeled_pack(argv[2]))
        return 1;
    printf("wrote %d effect, %d modal and %d ambience placeholder sounds to %s\n",
           ok, mok, amb, argv[1]);
    return ok == (int)(sizeof table / sizeof table[0]) &&
           mok == (int)(sizeof modal_table / sizeof modal_table[0]) &&
           amb == amb_expected ? 0 : 1;
}
