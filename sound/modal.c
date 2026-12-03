/*
 * modal.c -- see modal.h.
 *
 * Mode frequency ratios are the textbook ones for each idealized object
 * (harmonic string; free Euler-Bernoulli beam; a marimba bar undercut to
 * 1:4:10; zeros of the Bessel functions for a circular membrane; a
 * simply supported rectangular plate; typical church-bell and wine-glass
 * partials).  Strike-position weights are the mode shapes evaluated at
 * the strike point (sines, beam cos/sin approximations, Bessel J_m).
 */
#include <math.h>
#include <string.h>
#include "modal.h"

#define PI_F 3.14159265f

/* free-free beam: beta_n * L, the first few exact, then (2n+3) pi / 2 */
static float
beam_beta(int k)
{
    static const float b[] = { 4.7300f, 7.8532f, 10.9956f, 14.1372f, 17.2788f };
    return k < 5 ? b[k] : (2 * k + 3) * PI_F / 2;
}

/* beam mode shape (interior approximation), x in 0..1 along the bar */
static float
beam_shape(int k, float x)
{
    float a = beam_beta(k) * (x - 0.5f);
    float s = (k & 1) ? (float)sin(a) : (float)cos(a);
    return (float)fabs(s) + 0.05f;
}

/* Bessel J_m(z) by its power series (fine for z < ~15) */
static double
bessel_j(int m, double z)
{
    double term = 1, sum = 0, h = z / 2;
    int k;

    for (k = 1; k <= m; k++)
        term *= h / k;
    for (k = 0; k < 40; k++) {
        sum += term;
        term *= -h * h / ((k + 1.0) * (k + 1.0 + m));
    }
    return sum;
}

/* circular membrane: (angular order m, zero j_mn) in rising order */
static const struct { int m; float j; } membrane_modes[] = {
    { 0, 2.4048f }, { 1, 3.8317f }, { 2, 5.1356f }, { 0, 5.5201f },
    { 3, 6.3802f }, { 1, 7.0156f }, { 4, 7.5883f }, { 2, 8.4172f },
    { 0, 8.6537f }, { 5, 8.7715f }, { 3, 9.7610f }, { 6, 9.9361f },
    { 1, 10.1735f }, { 4, 11.0647f }, { 7, 11.0864f }, { 2, 11.6198f },
    { 0, 11.7915f }, { 5, 12.2251f }, { 8, 12.2251f }, { 3, 13.0152f },
};

static const float bell_ratio[] = { 0.5f, 1.0f, 1.19f, 1.5f, 2.0f, 2.5f, 2.66f, 3.01f,
                                    4.05f, 5.2f, 6.3f, 7.4f };
static const float bell_gain[]  = { 0.6f, 1.0f, 0.8f, 0.45f, 0.9f, 0.4f, 0.5f, 0.35f,
                                    0.3f, 0.2f, 0.15f, 0.1f };
static const float glass_ratio[] = { 1.0f, 2.32f, 4.25f, 6.63f, 9.38f, 12.5f };
static const float glass_gain[]  = { 1.0f, 0.6f, 0.4f, 0.3f, 0.2f, 0.12f };

#define NELEM(a) ((int)(sizeof (a) / sizeof (a)[0]))

/* plate (p,q) modes, sorted once */
static float plate_ratio[MODAL_MAX];
static int   plate_p[MODAL_MAX], plate_q[MODAL_MAX];
static int   plate_ready;

static void
plate_init(void)
{
    const float aspect = 1.37f;
    float f[64];
    int   pp[64], qq[64], n = 0, p, q, i, j;

    for (p = 1; p <= 8; p++)
        for (q = 1; q <= 8; q++) {
            f[n] = p * p + (q / aspect) * (q / aspect);
            pp[n] = p;
            qq[n++] = q;
        }
    for (i = 0; i < MODAL_MAX; i++) {           /* partial selection sort */
        int best = i;
        for (j = i + 1; j < n; j++)
            if (f[j] < f[best])
                best = j;
        { float t = f[i]; f[i] = f[best]; f[best] = t; }
        { int t = pp[i]; pp[i] = pp[best]; pp[best] = t; }
        { int t = qq[i]; qq[i] = qq[best]; qq[best] = t; }
        plate_ratio[i] = f[i] / f[0];
        plate_p[i] = pp[i];
        plate_q[i] = qq[i];
    }
    plate_ready = 1;
}

/* ratio and strike-position weight of mode k; 0 when the kind has no more */
static int
mode_of(int kind, int k, float x, float *ratio, float *gain)
{
    switch (kind) {
    case MODAL_STRING:
        *ratio = (float)(k + 1);
        *gain = (float)fabs(sin((k + 1) * PI_F * x)) / (k + 1) * 2;
        return 1;
    case MODAL_BAR: {
        float b = beam_beta(k) / beam_beta(0);
        *ratio = b * b;
        *gain = beam_shape(k, x);
        return 1;
    }
    case MODAL_MARIMBA: {
        static const float r[] = { 1.0f, 3.98f, 9.85f, 17.4f, 27.1f, 38.6f };
        if (k >= NELEM(r))
            return 0;
        *ratio = r[k];
        *gain = beam_shape(k, x);
        return 1;
    }
    case MODAL_MEMBRANE: {
        /* x: 0 = centre .. 0.5 = near the rim */
        float rr = x * 1.8f;
        double j;
        if (k >= NELEM(membrane_modes))
            return 0;
        *ratio = membrane_modes[k].j / membrane_modes[0].j;
        j = bessel_j(membrane_modes[k].m, membrane_modes[k].j * rr);
        *gain = (float)fabs(j) * (membrane_modes[k].m ? 1.6f : 1.0f) + 0.02f;
        return 1;
    }
    case MODAL_PLATE:
        if (!plate_ready)
            plate_init();
        *ratio = plate_ratio[k];
        *gain = (float)fabs(sin(plate_p[k] * PI_F * (x + 0.07f)) *
                            sin(plate_q[k] * PI_F * (x * 0.7f + 0.13f))) + 0.03f;
        return 1;
    case MODAL_BELL:
        if (k >= NELEM(bell_ratio))
            return 0;
        *ratio = bell_ratio[k];
        *gain = bell_gain[k] * (0.75f + 0.5f * (float)fabs(sin((k + 1) * 2.1f * x + 0.4f)));
        return 1;
    case MODAL_GLASS:
        if (k >= NELEM(glass_ratio))
            return 0;
        *ratio = glass_ratio[k];
        *gain = glass_gain[k] * (0.7f + 0.6f * (float)fabs(sin((k + 1) * PI_F * x)));
        return 1;
    }
    return 0;
}

void
modal_setup(modal_res *m, int kind, const modal_params *p, float rate, int keep)
{
    float x = p->position < 0.01f ? 0.01f : p->position > 0.5f ? 0.5f : p->position;
    int   want = p->modes > 0 && p->modes < MODAL_MAX ? p->modes : MODAL_MAX;
    int   k, n = 0;

    if (!keep)
        modal_clear(m);
    for (k = 0; k < want; k++) {
        float ratio, gain, w, t, r;
        if (!mode_of(kind, k, x, &ratio, &gain))
            break;
        if (p->stretch != 0 && ratio > 1)
            ratio *= (float)pow(ratio, p->stretch * 0.08f);
        w = 2 * PI_F * p->freq * ratio / rate;
        if (w > 2.6f)                   /* above ~0.4 x rate: would alias */
            break;
        t = p->decay / (float)pow(ratio, p->tone);
        if (t < 0.002f)
            t = 0.002f;
        r = (float)exp(-6.9078 / (t * rate));
        gain *= (float)pow(ratio, -(1 - p->bright));
        m->a1[n] = 2 * r * (float)cos(w);
        m->a2[n] = -r * r;
        /* a unit impulse then rings at amplitude `gain` */
        m->in[n] = gain * (float)sin(w);
        if (!keep || n >= m->n)
            m->y1[n] = m->y2[n] = 0;
        n++;
    }
    for (k = n; k < MODAL_MAX; k++)
        m->y1[k] = m->y2[k] = 0;
    m->n = n;
}

float
modal_tick(modal_res *m, float x)
{
    float out = 0;
    int k;

    for (k = 0; k < m->n; k++) {
        float y = m->in[k] * x + m->a1[k] * m->y1[k] + m->a2[k] * m->y2[k];
        m->y2[k] = m->y1[k];
        m->y1[k] = y;
        out += y;
    }
    return out;
}

void
modal_clear(modal_res *m)
{
    memset(m->y1, 0, sizeof m->y1);
    memset(m->y2, 0, sizeof m->y2);
}

int
modal_active(const modal_res *m)
{
    int k;

    for (k = 0; k < m->n; k++)
        if (fabs(m->y1[k]) + fabs(m->y2[k]) > 3e-5f)
            return 1;
    return 0;
}

void
mallet_strike(modal_mallet *e, float amp, float hardness_hz, float rate)
{
    e->c = 1 - (float)exp(-2 * PI_F * hardness_hz / rate);
    e->x = amp;
}

float
mallet_tick(modal_mallet *e)
{
    e->s1 += e->c * (e->x - e->s1);
    e->s2 += e->c * (e->s1 - e->s2);
    e->x = 0;
    if (fabs(e->s2) < 1e-12f && fabs(e->s1) < 1e-12f)
        e->s1 = e->s2 = 0;              /* no denormals */
    /* the smoothed pulse keeps unit area: as loud as an impulse below cutoff */
    return e->s2;
}
