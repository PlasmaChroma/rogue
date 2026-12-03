/*
 * gen_placeholders.c -- synthesize simple retro placeholder WAVs for
 * every Rogue sound event, so the sound system can be heard and tuned
 * before real assets are chosen.  Output is original, so no licensing
 * questions.  Writes mono 16-bit 22050 Hz (which also exercises the
 * loader's resampler).
 *
 *     gen_placeholders <output-dir>
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    { "quaff",         {{ SINE, 300, 700, 90, 5, .5, 0 }, { SINE, 350, 800, 90, 5, .5, 110 }, { SINE, 400, 900, 90, 5, .5, 220 }} },
    { "read",          {{ NOISE, 5000, 2000, 250, 60, .25, 0 }, { SINE, 880, 1320, 300, 80, .25, 150 }} },
    { "zap",           {{ SAW, 1800, 200, 280, 2, .45, 0 }, { SQUARE, 2400, 300, 280, 2, .2, 0 }} },
    { "eat",           {{ NOISE, 700, 500, 70, 2, .5, 0 }, { NOISE, 700, 500, 70, 2, .5, 140 }, { NOISE, 700, 500, 70, 2, .5, 280 }} },
    { "stairs",        {{ TRI, 392, 392, 110, 2, .5, 0 }, { TRI, 330, 330, 110, 2, .5, 110 }, { TRI, 262, 262, 110, 2, .5, 220 }, { TRI, 196, 196, 250, 2, .5, 330 }} },
    { "door",          {{ SAW, 160, 110, 220, 20, .25, 0 }} },
    { "secret",        {{ SINE, 1047, 1047, 120, 3, .4, 0 }, { SINE, 1568, 1568, 260, 3, .4, 100 }} },
    { "trap",          {{ SQUARE, 90, 60, 200, 1, .5, 0 }, { NOISE, 300, 100, 200, 1, .6, 0 }} },
    { "teleport",      {{ SINE, 200, 2400, 450, 10, .45, 0 }, { SQUARE, 210, 2500, 450, 10, .15, 0 }} },
    { "level_up",      {{ SQUARE, 523, 523, 100, 2, .35, 0 }, { SQUARE, 659, 659, 100, 2, .35, 100 }, { SQUARE, 784, 784, 100, 2, .35, 200 }, { SQUARE, 1047, 1047, 300, 2, .35, 300 }} },
    { "death",         {{ SQUARE, 392, 392, 300, 5, .4, 0 }, { SQUARE, 370, 370, 300, 5, .4, 300 }, { SQUARE, 349, 349, 300, 5, .4, 600 }, { SQUARE, 330, 160, 900, 5, .4, 900 }} },
    { "win",           {{ SQUARE, 523, 523, 150, 2, .35, 0 }, { SQUARE, 659, 659, 150, 2, .35, 150 }, { SQUARE, 784, 784, 150, 2, .35, 300 }, { SQUARE, 1047, 1047, 600, 2, .35, 450 }} },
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
         double drone_hz, double drone_vol, double wobble_hz)
{
    const long n = RATE * 20, xf = RATE * 2;
    double *l = (double *)calloc((size_t)(n + xf), sizeof(double));
    double *r = (double *)calloc((size_t)(n + xf), sizeof(double));
    double fl = 0, fr = 0, fl2 = 0, fr2 = 0, a = lp_coef(cutoff);
    long i;
    int ok;

    if (l == NULL || r == NULL) {
        free(l); free(r);
        return 0;
    }
    for (i = 0; i < n + xf; i++) {
        double t = (double)i / RATE;
        /* slow swell in the noise so it breathes */
        double swell = 0.7 + 0.3 * sin(2 * PI * t / 20 * 3) * sin(2 * PI * t / 20 * 2);
        double drone;
        fl += a * (white() - fl); fl2 += a * (fl - fl2);
        fr += a * (white() - fr); fr2 += a * (fr - fr2);
        /* frequencies are whole cycles per 20 s so the drone loops too */
        drone = drone_vol * (sin(2 * PI * drone_hz * t) +
                             0.5 * sin(2 * PI * (drone_hz * 1.5) * t +
                                       2 * sin(2 * PI * wobble_hz * t)));
        l[i] = fl2 * noise_vol * swell * 6 + drone;
        r[i] = fr2 * noise_vol * swell * 6 + drone * 0.9;
    }
    for (i = 0; i < xf; i++) {
        double w = (double)i / xf;
        l[i] = l[i] * w + l[n + i] * (1 - w);
        r[i] = r[i] * w + r[n + i] * (1 - w);
    }
    ok = write_wav(dir, name, l, r, n, 0.55);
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

/* water drop: fast upward chirp, plus two quieter cave echoes */
static double
shot_drip(long i, long n, int var, double *st)
{
    static const double base[] = { 700, 900, 1150, 820, 1400, 610, 1020, 760 };
    double v = 0;
    int e;
    (void)n; (void)st;
    for (e = 0; e < 3; e++) {
        long d = i - (long)(e * (0.11 + var * 0.03) * RATE);
        double t;
        if (d < 0) continue;
        t = (double)d / RATE;
        if (t > 0.06) continue;
        /* odd variants: a heavier "plip" with a slower chirp and decay */
        v += pow(0.35, e) * sin(2 * PI * base[var & 7] * (t + (var & 1 ? 9 : 18) * t * t))
             * exp(-t * (var & 1 ? 45 : 70));
    }
    return v;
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

/* distant rumble: very low filtered noise with a lumpy envelope */
static double
shot_rumble(long i, long n, int var, double *st)
{
    double x = (double)i / n;
    double env = pow(sin(PI * x), 1.5) * (0.7 + 0.3 * sin(2 * PI * x * (3 + var)));
    st[0] += lp_coef(70 + var * 15) * (white() - st[0]);
    st[1] += lp_coef(70 + var * 15) * (st[0] - st[1]);
    return st[1] * env;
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

/* eerie: two detuned sines gliding down, a far-off moan */
static double
shot_eerie(long i, long n, int var, double *st)
{
    double x = (double)i / n, t = (double)i / RATE;
    double f = (220 + var * 37) * pow(0.75, x);
    (void)st;
    return pow(sin(PI * x), 2) *
           (sin(2 * PI * f * t) + 0.7 * sin(2 * PI * f * 1.007 * t + 1));
}

static int
make_ambience(const char *dir)
{
    static const struct { const char *name; double secs; shot_fn fn; double gain; } kinds[] = {
        { "amb_drip",   0.45, shot_drip,   0.55 },
        { "amb_gust",   3.0,  shot_gust,   0.50 },
        { "amb_rumble", 3.5,  shot_rumble, 0.70 },
        { "amb_creak",  1.6,  shot_creak,  0.40 },
        { "amb_stone",  0.8,  shot_stone,  0.45 },
        { "amb_eerie",  4.0,  shot_eerie,  0.30 },
    };
    char name[64];
    size_t k;
    int v, ok = 0;

    /* name                cutoff noise  drone_hz vol   wobble */
    ok += make_bed(dir, "amb_bed_shallow", 700, 0.25,  0.0, 0.00, 0.05);
    ok += make_bed(dir, "amb_bed_deep",    450, 0.25, 55.0, 0.04, 0.10);
    ok += make_bed(dir, "amb_bed_abyss",   260, 0.22, 41.0, 0.08, 0.15);
    ok += make_bed(dir, "amb_bed_depths",  160, 0.18, 31.0, 0.13, 0.20);
    for (k = 0; k < sizeof kinds / sizeof kinds[0]; k++)
        for (v = 1; v <= AMB_VARIANTS; v++) {
            sprintf(name, "%s_%d", kinds[k].name, v);
            nseed = 99991UL * (unsigned long)(v + 7 * (int)k);   /* distinct noise */
            ok += make_shot(dir, name, kinds[k].secs * (0.75 + 0.1 * v),
                            kinds[k].fn, v, kinds[k].gain);
        }
    return ok;
}

int
main(int argc, char **argv)
{
    size_t i;
    int ok = 0, amb;
    const int amb_expected = 4 + 6 * AMB_VARIANTS;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <output-dir>\n", argv[0]);
        return 2;
    }
    for (i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (render(&table[i], argv[1]))
            ok++;
        else
            fprintf(stderr, "failed: %s\n", table[i].file);
    }
    amb = make_ambience(argv[1]);
    printf("wrote %d effect and %d ambience placeholder sounds to %s\n",
           ok, amb, argv[1]);
    return ok == (int)(sizeof table / sizeof table[0]) && amb == amb_expected ? 0 : 1;
}
