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
