/*
 * bender.c -- a clocked buffer that bends and corrupts the music; see
 * bender.h.
 *
 * Everything the music plays is written into a ring.  On each beat (or
 * every second one) the audio since the last boundary becomes the capture,
 * and the reader plays it back a slice at a time:
 *
 *   repeats  the capture is cut into 2^repeats slices, and the reader
 *            loops the one it's on -- a stutter on the grid;
 *   bend     each capture may get an odd playback rate: an octave or a
 *            fifth up or down, backwards, or a slow glide down like a tape
 *            stopping;
 *   break    more slices than asked, a jump to a random slice at a wrap,
 *            and on the heavy side only the front part of each slice heard;
 *   freeze   the ring stops taking the music, so the same capture is
 *            chewed on beat after beat.
 *
 * Slices fade over a couple of ms at their ends so the cuts tick rather
 * than click.  Then the wet signal goes through one corruption (see
 * bender.h) and is mixed back with the music.
 */
#include <math.h>
#include <string.h>
#include "sound_backend.h"
#include "bender.h"

#define RATE     ((float)SND_RATE)
#define RING     (SND_RATE * 6)         /* frames; a capture is at most half */
#define EDGE     96                     /* fade at a slice's ends, frames */
#define MIN_CAP  (EDGE * 8)

static float   ring[RING][2];
static long    wpos;                    /* where the next frame is written */
static long    since_beat;              /* frames since the last boundary */
static int     beat_count;
static bend_params want, cur;
static float   mix_now;

/* the capture being played, and where the reader is in it */
static long    cap_start, cap_len;
static int     subdiv, slice_idx, playing;
static long    slice_len;
static float   pos, rate, rate_target, rate_slew, gate;

/* the corruptions' state */
static int     hold_n, hold_cnt;
static float   held[2], quant;
static float   drive_k, drive_norm, drive_out;
static float   cut_now, cut_target;     /* Hz; the filter glides */
static int     cut_high, cut_cnt;
static float   svf_a1, svf_a2, svf_a3, svf_k, svf_ic1[2], svf_ic2[2];

static unsigned long rng = 0x2545F491UL;

static unsigned long
xr(void)
{
    rng ^= (rng << 13) & 0xFFFFFFFFUL;
    rng ^= rng >> 17;
    rng ^= (rng << 5) & 0xFFFFFFFFUL;
    return rng & 0xFFFFFFFFUL;
}

static float
fr(void)                                /* 0..1 */
{
    return (float)(xr() & 0xFFFFFF) / 16777216.0f;
}

static float
clampf(float x, float lo, float hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

/* ------------------------------------------------------------------ */
/* Corruptions                                                         */
/* ------------------------------------------------------------------ */

static void
svf_tune(float hz)
{
    float g = tanf(3.14159265f * clampf(hz, 20, RATE * 0.45f) / RATE);

    svf_k = 0.7f;                       /* a little resonance, DJ-style */
    svf_a1 = 1 / (1 + g * (g + svf_k));
    svf_a2 = g * svf_a1;
    svf_a3 = g * svf_a2;
}

/* a state-variable filter that stays stable as the cutoff sweeps */
static float
svf(int ch, float x)
{
    float v3 = x - svf_ic2[ch];
    float v1 = svf_a1 * svf_ic1[ch] + svf_a2 * v3;
    float v2 = svf_ic2[ch] + svf_a2 * svf_ic1[ch] + svf_a3 * v3;

    svf_ic1[ch] = 2 * v1 - svf_ic1[ch];
    svf_ic2[ch] = 2 * v2 - svf_ic2[ch];
    return cut_high ? x - svf_k * v1 - v2 : v2;
}

/* set the corruption up for `cur` */
static void
fx_setup(void)
{
    float c = clampf(cur.corrupt, 0, 1);

    hold_n = 1 + (int)(c * c * 22);
    quant = powf(2.0f, 14 - c * 11);    /* 14 bits down to 3 */
    drive_k = 2 + c * c * 45;
    drive_norm = 1 / (1 - expf(-drive_k * 0.5f));
    drive_out = 0.3f - 0.18f * c;       /* fuzz is dense: keep it level */
    cut_high = c >= 0.5f;
    cut_target = cut_high ? 40 * powf(80.0f, (c - 0.5f) * 2)      /* 40 Hz..3.2 kHz */
                          : 18000 * powf(1 / 90.0f, (0.5f - c) * 2); /* 18 kHz..200 Hz */
    if (cur.fx == BEND_FX_FILTER && cut_now <= 0)
        cut_now = cut_high ? 40.0f : 18000.0f;  /* sweep in from open */
}

static void
fx_frame(float *l, float *r)
{
    float x[2];
    int ch;

    x[0] = *l;
    x[1] = *r;
    switch (cur.fx) {
    case BEND_FX_DECIMATE:
        if (++hold_cnt >= hold_n) {
            hold_cnt = 0;
            held[0] = floorf(x[0] * quant + 0.5f) / quant;
            held[1] = floorf(x[1] * quant + 0.5f) / quant;
        }
        x[0] = held[0];
        x[1] = held[1];
        break;
    case BEND_FX_DESTROY:
        for (ch = 0; ch < 2; ch++) {
            float e = 1 - expf(-fabsf(x[ch]) * drive_k);
            x[ch] = clampf((x[ch] < 0 ? -e : e) * drive_norm, -1, 1) * drive_out;
        }
        break;
    case BEND_FX_FILTER:
        if (++cut_cnt >= 32) {
            cut_cnt = 0;
            cut_now *= powf(cut_target / cut_now, 0.004f);  /* sweeps over ~0.3 s */
            svf_tune(cut_now);
        }
        x[0] = tanhf(svf(0, x[0]) * 1.3f);
        x[1] = tanhf(svf(1, x[1]) * 1.3f);
        break;
    default:
        break;
    }
    *l = x[0];
    *r = x[1];
}

/* ------------------------------------------------------------------ */
/* Capture and slices                                                  */
/* ------------------------------------------------------------------ */

static const float bend_rates[] = { 2.0f, 0.5f, -1.0f, 1.5f, -2.0f, 0.75f, -0.5f, 1.333f };

static void
new_slice_start(void)
{
    pos = rate >= 0 ? 0 : (float)(slice_len - 1);
}

/* a capture boundary: take the last beat(s), and roll the dice */
static void
capture(void)
{
    int extra = 0, n, fx_was = cur.fx;

    cur = want;
    if (cur.fx != fx_was)
        cut_now = 0;                    /* a new filter sweeps in afresh */
    fx_setup();
    if (!cur.freeze || !playing) {
        long len = since_beat < RING / 2 ? since_beat : RING / 2;
        playing = len >= MIN_CAP;
        if (playing) {
            cap_len = len;
            cap_start = (wpos - len + RING) % RING;
        }
    }
    since_beat = 0;
    if (!playing)
        return;
    /* break: more slices, maybe a random one, maybe gaps */
    if (cur.brk > 0.03f)
        extra = (int)(fr() * cur.brk * 3);
    n = cur.repeats + extra;
    subdiv = 1 << (n < 0 ? 0 : n > 6 ? 6 : n);
    slice_len = cap_len / subdiv;
    if (slice_len < EDGE * 3) {
        slice_len = EDGE * 3;
        subdiv = (int)(cap_len / slice_len);
    }
    gate = 1;
    if (cur.brk > 0.5f) {
        static const float gates[] = { 1.0f, 0.75f, 0.5f, 0.3f };
        gate = gates[(int)(fr() * (cur.brk - 0.5f) * 2 * 3.99f)];
    }
    slice_idx = cur.brk > 0.33f && fr() < cur.brk ? (int)(xr() % (unsigned long)subdiv) : 0;
    /* bend: an odd rate, or a tape-stop glide */
    rate_slew = 1;
    rate_target = 1;
    if (cur.bend > 0.03f && fr() < cur.bend) {
        int span = 2 + (int)(cur.bend * 6);
        rate_target = bend_rates[xr() % (unsigned long)span];
        if (cur.bend > 0.5f && fr() < (cur.bend - 0.5f)) {
            rate_target = 0.3f;         /* the tape slows... */
            rate_slew = 1.0f / (RATE * 0.25f);
        }
    }
    if (rate_slew >= 1)
        rate = rate_target;
    else if (rate < 0)
        rate = -rate;                   /* glides run forward */
    new_slice_start();
}

/* the next wet frame from the slice */
static void
read_slice(float *l, float *r)
{
    long base, i0, i1, heard, edge;
    float frac, prog, w;

    rate += (rate_target - rate) * rate_slew;
    base = cap_start + (long)slice_idx * slice_len;
    i0 = (long)pos;
    frac = pos - (float)i0;
    i0 = (base + i0) % RING;
    i1 = (i0 + 1) % RING;
    *l = ring[i0][0] + (ring[i1][0] - ring[i0][0]) * frac;
    *r = ring[i0][1] + (ring[i1][1] - ring[i0][1]) * frac;
    /* gaps and edges, along the way the slice is played */
    prog = rate >= 0 ? pos : (float)(slice_len - 1) - pos;
    heard = (long)((float)slice_len * gate);
    edge = heard / 2 < EDGE ? heard / 2 : EDGE;
    if (prog >= (float)heard || edge <= 0)
        w = 0;
    else {
        w = prog < (float)edge ? prog / (float)edge : 1;
        if ((float)heard - prog < (float)edge)
            w = ((float)heard - prog) / (float)edge;
    }
    *l *= w;
    *r *= w;
    pos += rate;
    if (pos >= (float)slice_len || pos < 0) {     /* wrap: loop, or jump */
        if (cur.brk > 0.2f && fr() < cur.brk * 0.5f)
            slice_idx = (int)(xr() % (unsigned long)subdiv);
        new_slice_start();
    }
}

/* ------------------------------------------------------------------ */
/* Public                                                              */
/* ------------------------------------------------------------------ */

void
bender_reset(unsigned long seed)
{
    rng = seed ? seed ^ 0x2545F491UL : 0x2545F491UL;
    memset(ring, 0, sizeof ring);
    memset(&want, 0, sizeof want);
    want.beats = 1;
    cur = want;
    wpos = since_beat = 0;
    beat_count = 0;
    mix_now = 0;
    playing = 0;
    subdiv = 1;
    slice_idx = 0;
    slice_len = MIN_CAP;
    pos = 0;
    rate = rate_target = rate_slew = gate = 1;
    hold_cnt = 0;
    held[0] = held[1] = 0;
    cut_now = 0;
    cut_cnt = 0;
    memset(svf_ic1, 0, sizeof svf_ic1);
    memset(svf_ic2, 0, sizeof svf_ic2);
    fx_setup();
}

void
bender_set(const bend_params *p)
{
    want = *p;
    want.mix = clampf(want.mix, 0, 1);
    want.beats = want.beats == 2 ? 2 : 1;
    want.repeats = want.repeats < 0 ? 0 : want.repeats > 5 ? 5 : want.repeats;
    want.bend = clampf(want.bend, 0, 1);
    want.brk = clampf(want.brk, 0, 1);
    want.corrupt = clampf(want.corrupt, 0, 1);
    if (want.fx < 0 || want.fx >= BEND_FX_COUNT)
        want.fx = BEND_FX_NONE;
}

void
bender_beat(void)
{
    if (++beat_count >= want.beats) {
        beat_count = 0;
        capture();
    }
}

void
bender_process(float *lr, int frames)
{
    int i;
    float glide = 1 / (RATE * 0.03f);   /* the mix moves over ~30 ms */

    for (i = 0; i < frames; i++) {
        float dl = lr[i * 2], dr = lr[i * 2 + 1], wl, wr;

        if (!cur.freeze) {
            ring[wpos][0] = dl;
            ring[wpos][1] = dr;
            if (++wpos >= RING)
                wpos = 0;
        }
        since_beat++;
        mix_now += clampf(want.mix - mix_now, -glide, glide);
        if (mix_now <= 0 || !playing)
            continue;                   /* the music as it is */
        read_slice(&wl, &wr);
        fx_frame(&wl, &wr);
        lr[i * 2]     = dl + (wl - dl) * mix_now;
        lr[i * 2 + 1] = dr + (wr - dr) * mix_now;
    }
}
