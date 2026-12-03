/*
 * dsp.h -- small signal-processing building blocks for the sound module.
 *
 * Every block keeps its state in a struct, so there can be as many
 * instances as needed (one reverb for the music, another for the room,
 * a filter per voice...).  Plain C, float samples in -1..1, no
 * allocation: a delay line works on a buffer the caller owns.
 */
#ifndef ROGUE_DSP_H
#define ROGUE_DSP_H

/* ---- one-pole lowpass: cheap, gentle (6 dB/octave) ------------------ */

typedef struct {
    float c;            /* coefficient, 0..1 (1 = no filtering) */
    float z;            /* state */
} dsp_onepole;

void  dsp_onepole_set(dsp_onepole *f, float hz, float rate);
float dsp_onepole_lp(dsp_onepole *f, float x);
float dsp_onepole_hp(dsp_onepole *f, float x);  /* x minus the lowpass */

/* ---- biquad (RBJ cookbook): 12 dB/octave filters and EQ ------------- */

enum {
    DSP_LOWPASS, DSP_HIGHPASS, DSP_BANDPASS, DSP_NOTCH,
    DSP_PEAK, DSP_LOWSHELF, DSP_HIGHSHELF
};

typedef struct {
    float b0, b1, b2, a1, a2;
    float z1, z2;       /* transposed direct form II state */
} dsp_biquad;

/* q ~0.707 for a plain filter; gain_db is used by PEAK and the shelves */
void  dsp_biquad_set(dsp_biquad *f, int type, float hz, float q, float gain_db,
                     float rate);
float dsp_biquad_tick(dsp_biquad *f, float x);
void  dsp_biquad_clear(dsp_biquad *f);

/* ---- delay line with feedback and a damped (darkening) loop --------- */

typedef struct {
    float *buf;
    int    size, pos;   /* buffer length in samples; write position */
    int    delay;       /* samples, 1..size */
    float  feedback;    /* 0..<1 */
    float  damp;        /* 0 = bright repeats .. 1 = very dark */
    float  lp;          /* loop lowpass state */
} dsp_delay;

/* buf must hold `size` floats; starts silent */
void  dsp_delay_init(dsp_delay *d, float *buf, int size);
void  dsp_delay_set(dsp_delay *d, float seconds, float feedback, float damp,
                    float rate);
/* returns the delayed signal (wet only); feeds x plus feedback back in */
float dsp_delay_tick(dsp_delay *d, float x);
void  dsp_delay_clear(dsp_delay *d);

/* ---- reverb: Freeverb-style, 4 combs + 2 allpasses per side --------- */

#define DSP_REVERB_SPREAD 23    /* right side's extra samples per line */

typedef struct {
    float comb[2][4][1356 + DSP_REVERB_SPREAD];
    float ap[2][2][556 + DSP_REVERB_SPREAD];
    float filt[2][4];
    int   comb_pos[2][4], ap_pos[2][2];
    float feedback;     /* room size: ~0.7 small .. ~0.9 huge */
    float damp;         /* 0 = bright .. ~0.5 dark walls */
} dsp_reverb;

void  dsp_reverb_init(dsp_reverb *r, float feedback, float damp);
void  dsp_reverb_clear(dsp_reverb *r);
/* mono in, stereo out (wet only) */
void  dsp_reverb_tick(dsp_reverb *r, float in, float *out_l, float *out_r);

#endif
