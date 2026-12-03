/*
 * dsp.c -- signal-processing building blocks; see dsp.h.
 */
#include <math.h>
#include <string.h>
#include "dsp.h"

#define PI_D 3.14159265358979

/* ---- one-pole ------------------------------------------------------- */

void
dsp_onepole_set(dsp_onepole *f, float hz, float rate)
{
    f->c = hz >= rate / 2 ? 1.0f : (float)(1.0 - exp(-2.0 * PI_D * hz / rate));
}

float
dsp_onepole_lp(dsp_onepole *f, float x)
{
    f->z += (x - f->z) * f->c + 1e-20f;    /* tiny offset: no denormals */
    return f->z;
}

float
dsp_onepole_hp(dsp_onepole *f, float x)
{
    return x - dsp_onepole_lp(f, x);
}

/* ---- biquad --------------------------------------------------------- */

void
dsp_biquad_set(dsp_biquad *f, int type, float hz, float q, float gain_db, float rate)
{
    double w, cw, sw, alpha, A, b0, b1, b2, a0, a1, a2, sq;

    if (hz > rate * 0.49f)
        hz = rate * 0.49f;
    if (hz < 1)
        hz = 1;
    if (q < 0.05f)
        q = 0.05f;
    w = 2.0 * PI_D * hz / rate;
    cw = cos(w);
    sw = sin(w);
    alpha = sw / (2.0 * q);
    A = pow(10.0, gain_db / 40.0);
    sq = 2.0 * sqrt(A) * alpha;
    switch (type) {
    case DSP_HIGHPASS:
        b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
        a0 = 1 + alpha;    a1 = -2 * cw;   a2 = 1 - alpha;
        break;
    case DSP_BANDPASS:          /* 0 dB peak gain */
        b0 = alpha; b1 = 0; b2 = -alpha;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case DSP_NOTCH:
        b0 = 1; b1 = -2 * cw; b2 = 1;
        a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case DSP_PEAK:
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
        break;
    case DSP_LOWSHELF:
        b0 = A * ((A + 1) - (A - 1) * cw + sq);
        b1 = 2 * A * ((A - 1) - (A + 1) * cw);
        b2 = A * ((A + 1) - (A - 1) * cw - sq);
        a0 = (A + 1) + (A - 1) * cw + sq;
        a1 = -2 * ((A - 1) + (A + 1) * cw);
        a2 = (A + 1) + (A - 1) * cw - sq;
        break;
    case DSP_HIGHSHELF:
        b0 = A * ((A + 1) + (A - 1) * cw + sq);
        b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        b2 = A * ((A + 1) + (A - 1) * cw - sq);
        a0 = (A + 1) - (A - 1) * cw + sq;
        a1 = 2 * ((A - 1) - (A + 1) * cw);
        a2 = (A + 1) - (A - 1) * cw - sq;
        break;
    default:                    /* DSP_LOWPASS */
        b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2;
        a0 = 1 + alpha;    a1 = -2 * cw; a2 = 1 - alpha;
        break;
    }
    f->b0 = (float)(b0 / a0);
    f->b1 = (float)(b1 / a0);
    f->b2 = (float)(b2 / a0);
    f->a1 = (float)(a1 / a0);
    f->a2 = (float)(a2 / a0);
}

float
dsp_biquad_tick(dsp_biquad *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y + 1e-20f;
    return y;
}

void
dsp_biquad_clear(dsp_biquad *f)
{
    f->z1 = f->z2 = 0;
}

/* ---- delay ---------------------------------------------------------- */

void
dsp_delay_init(dsp_delay *d, float *buf, int size)
{
    d->buf = buf;
    d->size = size > 1 ? size : 1;
    d->pos = 0;
    d->delay = d->size;
    d->feedback = 0;
    d->damp = 0;
    d->lp = 0;
    dsp_delay_clear(d);
}

void
dsp_delay_set(dsp_delay *d, float seconds, float feedback, float damp, float rate)
{
    int n = (int)(seconds * rate + 0.5f);

    d->delay = n < 1 ? 1 : n > d->size ? d->size : n;
    d->feedback = feedback < 0 ? 0 : feedback > 0.98f ? 0.98f : feedback;
    d->damp = damp < 0 ? 0 : damp > 0.95f ? 0.95f : damp;
}

float
dsp_delay_tick(dsp_delay *d, float x)
{
    int r = d->pos - d->delay;
    float y;

    if (r < 0)
        r += d->size;
    y = d->buf[r];
    d->lp = y * (1 - d->damp) + d->lp * d->damp + 1e-20f;
    d->buf[d->pos] = x + d->lp * d->feedback;
    if (++d->pos >= d->size)
        d->pos = 0;
    return y;
}

void
dsp_delay_clear(dsp_delay *d)
{
    if (d->buf != NULL)
        memset(d->buf, 0, (size_t)d->size * sizeof(float));
    d->lp = 0;
}

/* ---- reverb --------------------------------------------------------- */

/* Freeverb's tunings at 44.1 kHz */
static const int comb_len[4] = { 1116, 1188, 1277, 1356 };
static const int ap_len[2]   = { 556, 441 };

void
dsp_reverb_init(dsp_reverb *r, float feedback, float damp)
{
    dsp_reverb_clear(r);
    r->feedback = feedback;
    r->damp = damp;
}

void
dsp_reverb_clear(dsp_reverb *r)
{
    memset(r->comb, 0, sizeof r->comb);
    memset(r->ap, 0, sizeof r->ap);
    memset(r->filt, 0, sizeof r->filt);
    memset(r->comb_pos, 0, sizeof r->comb_pos);
    memset(r->ap_pos, 0, sizeof r->ap_pos);
}

static float
reverb_side(dsp_reverb *r, int s, float in)
{
    float out = 0;
    int k;

    for (k = 0; k < 4; k++) {
        int len = comb_len[k] + s * DSP_REVERB_SPREAD;
        float *b = r->comb[s][k];
        float y = b[r->comb_pos[s][k]];
        r->filt[s][k] = y * (1 - r->damp) + r->filt[s][k] * r->damp;
        b[r->comb_pos[s][k]] = in + r->filt[s][k] * r->feedback;
        if (++r->comb_pos[s][k] >= len)
            r->comb_pos[s][k] = 0;
        out += y;
    }
    for (k = 0; k < 2; k++) {
        int len = ap_len[k] + s * DSP_REVERB_SPREAD;
        float *b = r->ap[s][k];
        float y = b[r->ap_pos[s][k]];
        b[r->ap_pos[s][k]] = out + y * 0.5f;
        out = y - out;
        if (++r->ap_pos[s][k] >= len)
            r->ap_pos[s][k] = 0;
    }
    return out;
}

void
dsp_reverb_tick(dsp_reverb *r, float in, float *out_l, float *out_r)
{
    in += 1e-20f;
    *out_l = reverb_side(r, 0, in);
    *out_r = reverb_side(r, 1, in);
}

/* ---- room (FDN) ----------------------------------------------------- */

/*
 * Line lengths as multiples of the mean free path's travel time: spread
 * about an octave apart and mutually unrelated, so the echoes never line
 * up into a pitch.  Two bounces per line keeps them long enough to blend.
 */
static const float room_ratio[DSP_ROOM_LINES] = {
    2.00f, 2.31f, 2.53f, 2.87f, 3.13f, 3.41f, 3.79f, 4.11f
};
static const int   room_ap_len[DSP_ROOM_AP] = { 142, 107, 379, 277 };
static const float room_ap_gain[DSP_ROOM_AP] = { 0.70f, 0.70f, 0.60f, 0.60f };
/* stereo pickup: two orthogonal sign patterns over the lines */
static const float room_out_l[DSP_ROOM_LINES] = { 1, -1, 1, -1, 1, -1, 1, -1 };
static const float room_out_r[DSP_ROOM_LINES] = { 1, 1, -1, -1, 1, 1, -1, -1 };

#define SPEED_OF_SOUND 343.0f

void
dsp_room_init(dsp_room *r, float rate)
{
    int i;

    memset(r, 0, sizeof *r);
    r->rate = rate;
    for (i = 0; i < DSP_ROOM_LINES; i++) {
        /* 0.11 .. 0.53 Hz, each line its own */
        r->mod_inc[i] = (0.11f + 0.06f * i) / rate;
        r->mod_ph[i] = 0.137f * i;
    }
    dsp_room_set(r, 4, 1.2f, 0.01f, 5000, 0, 0);
}

void
dsp_room_clear(dsp_room *r)
{
    memset(r->line, 0, sizeof r->line);
    memset(r->pre, 0, sizeof r->pre);
    memset(r->ap, 0, sizeof r->ap);
    memset(r->damp, 0, sizeof r->damp);
    memset(r->fb, 0, sizeof r->fb);
    r->tilt_l = r->tilt_r = 0;
}

void
dsp_room_set(dsp_room *r, float size_m, float decay_s, float predelay_s,
             float absorb_hz, float tilt, float glide_s)
{
    float longest = (DSP_ROOM_MAX - 16) / (room_ratio[DSP_ROOM_LINES - 1] * r->rate)
                    * SPEED_OF_SOUND;

    r->size_to = size_m < 0.3f ? 0.3f : size_m > longest ? longest : size_m;
    r->decay_to = decay_s < 0.05f ? 0.05f : decay_s > 20 ? 20 : decay_s;
    predelay_s *= r->rate;
    r->predelay_to = predelay_s < 1 ? 1 : predelay_s > DSP_ROOM_PRE - 2
                     ? DSP_ROOM_PRE - 2 : predelay_s;
    r->absorb_c = absorb_hz >= r->rate / 2 ? 1.0f
                  : (float)(1.0 - exp(-2.0 * PI_D * absorb_hz / r->rate));
    r->tilt = tilt < -1 ? -1 : tilt > 1 ? 1 : tilt;
    if (glide_s <= 0) {
        r->size = r->size_to;
        r->decay = r->decay_to;
        r->predelay = r->predelay_to;
        r->glide = 1;
    } else
        r->glide = (float)(1.0 - exp(-1.0 / (glide_s * r->rate / 3)));
    r->tick = 0;                /* refresh the loop gains now */
}

/* linear-interpolated read `delay` samples behind the write position */
static float
room_read(const float *buf, int size, int pos, float delay)
{
    float rp = (float)pos - delay;
    int i0;
    float t;

    while (rp < 0)
        rp += (float)size;
    i0 = (int)rp;
    t = rp - (float)i0;
    return buf[i0] + (buf[i0 + 1 < size ? i0 + 1 : 0] - buf[i0]) * t;
}

void
dsp_room_tick(dsp_room *r, float in, float *out_l, float *out_r)
{
    float x, sum, ol = 0, orr = 0, samples_per_m, lo;
    int i;

    /* glide towards the targets */
    r->size += (r->size_to - r->size) * r->glide;
    r->decay += (r->decay_to - r->decay) * r->glide;
    r->predelay += (r->predelay_to - r->predelay) * r->glide;
    samples_per_m = r->rate / SPEED_OF_SOUND;

    /* every 32 samples: loop gains that keep the T60 as lengths move */
    if ((r->tick++ & 31) == 0)
        for (i = 0; i < DSP_ROOM_LINES; i++) {
            float len = room_ratio[i] * r->size * samples_per_m;
            /* x1.13: the loop lowpass and interpolation shorten the
               broadband decay by about that much at every size */
            r->g[i] = (float)pow(10.0, -3.0 * len / (r->decay * 1.13f * r->rate));
        }

    /* pre-delay, then smear the onset through the diffusers */
    r->pre[r->pre_pos] = in + 1e-20f;
    x = room_read(r->pre, DSP_ROOM_PRE, r->pre_pos, r->predelay);
    if (++r->pre_pos >= DSP_ROOM_PRE)
        r->pre_pos = 0;
    for (i = 0; i < DSP_ROOM_AP; i++) {
        float *b = r->ap[i];
        int p = r->ap_pos[i];
        float y = b[p], v = x + y * room_ap_gain[i];
        b[p] = v;
        x = y - v * room_ap_gain[i];
        if (++r->ap_pos[i] >= room_ap_len[i])
            r->ap_pos[i] = 0;
    }

    /* Householder feedback: each line gets the others minus itself */
    sum = 0;
    for (i = 0; i < DSP_ROOM_LINES; i++)
        sum += r->fb[i];
    sum *= 2.0f / DSP_ROOM_LINES;
    for (i = 0; i < DSP_ROOM_LINES; i++) {
        float v = (r->fb[i] - sum) * r->g[i];
        r->damp[i] += (v - r->damp[i]) * r->absorb_c;   /* walls absorb the highs */
        r->line[i][r->pos] = r->damp[i] + x * (i & 1 ? -0.5f : 0.5f);
    }

    /* read the lines, each wobbling a little in length */
    for (i = 0; i < DSP_ROOM_LINES; i++) {
        float ph = r->mod_ph[i], tri, y;
        ph += r->mod_inc[i];
        if (ph >= 1)
            ph -= 1;
        r->mod_ph[i] = ph;
        tri = ph < 0.5f ? 4 * ph - 1 : 3 - 4 * ph;      /* -1..1 */
        tri = tri * (1.5f - 0.5f * tri * tri);          /* rounded towards a sine */
        y = room_read(r->line[i], DSP_ROOM_MAX, r->pos,
                      room_ratio[i] * r->size * samples_per_m + 6 + 5 * tri);
        r->fb[i] = y;
        ol += y * room_out_l[i];
        orr += y * room_out_r[i];
    }
    if (++r->pos >= DSP_ROOM_MAX)
        r->pos = 0;

    /* output tilt: shift weight between lows and highs around ~700 Hz */
    ol *= 0.35f;
    orr *= 0.35f;
    r->tilt_l += (ol - r->tilt_l) * 0.095f;
    r->tilt_r += (orr - r->tilt_r) * 0.095f;
    lo = r->tilt_l;
    *out_l = lo * (1 - r->tilt) + (ol - lo) * (1 + r->tilt);
    lo = r->tilt_r;
    *out_r = lo * (1 - r->tilt) + (orr - lo) * (1 + r->tilt);
}
