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

/* ---- room: a feedback delay network whose size can glide ------------ */

/*
 * Eight delay lines mixed through a Householder matrix, with input
 * diffusion, pre-delay, an absorbing lowpass in each loop and slow,
 * different modulation on every line (no metallic ringing).  The size
 * is the room's mean free path in metres -- how far sound travels
 * between bounces -- and sets the line lengths; changing it glides, so
 * walking from a corridor into a hall swells smoothly.  The decay time
 * (T60) is held as the size moves: each loop's gain follows its length.
 */
#define DSP_ROOM_LINES 8
#define DSP_ROOM_MAX   8192     /* samples per line: mean free path up to ~14 m */
#define DSP_ROOM_PRE   4096     /* pre-delay up to ~90 ms */
#define DSP_ROOM_AP    4        /* input diffusers */

typedef struct {
    float line[DSP_ROOM_LINES][DSP_ROOM_MAX];
    float pre[DSP_ROOM_PRE];
    float ap[DSP_ROOM_AP][512];
    int   pos, pre_pos, ap_pos[DSP_ROOM_AP];
    float rate;
    /* current (gliding) values and their targets */
    float size, size_to, decay, decay_to, predelay, predelay_to;
    float glide;                /* per-sample smoothing coefficient */
    float absorb_c, tilt;
    float g[DSP_ROOM_LINES];    /* loop gains for the decay, refreshed often */
    float damp[DSP_ROOM_LINES]; /* loop lowpass state */
    float fb[DSP_ROOM_LINES];   /* last outputs, fed back through the matrix */
    float mod_ph[DSP_ROOM_LINES], mod_inc[DSP_ROOM_LINES];
    float tilt_l, tilt_r;       /* output tilt lowpass state */
    int   tick;
} dsp_room;

void  dsp_room_init(dsp_room *r, float rate);
void  dsp_room_clear(dsp_room *r);
/*
 * size_m: mean free path, ~1 (narrow passage) .. ~14 (cavern)
 * decay_s: T60, seconds; predelay_s: first reflection's delay
 * absorb_hz: loop lowpass (walls and air eat the highs: lower = darker)
 * tilt: -1 dark .. 1 bright output; glide_s: how long changes take
 */
void  dsp_room_set(dsp_room *r, float size_m, float decay_s, float predelay_s,
                   float absorb_hz, float tilt, float glide_s);
/* mono in, stereo out (wet only) */
void  dsp_room_tick(dsp_room *r, float in, float *out_l, float *out_r);

#endif
