/*
 * modal.h -- small modal (physical-model) synthesizer.
 *
 * A struck object rings as a sum of decaying sine "modes".  Each mode is
 * a two-pole resonator tuned to the object's frequency ratios (string,
 * bar, marimba bar, drum membrane, plate, bell, glass).  Where the object
 * is struck sets how strongly each mode is excited, and higher modes die
 * faster than low ones ("tone"), which is most of what makes wood sound
 * like wood and metal like metal.  An exciter (a mallet: an impulse
 * smoothed by a lowpass whose cutoff is the mallet's hardness; or any
 * signal, e.g. filtered noise for bowing, scraping or rumbling) drives
 * the resonators.
 *
 * Plain C, float, no allocation; used both offline (gen_placeholders)
 * and on the audio thread (music.c).
 */
#ifndef ROGUE_MODAL_H
#define ROGUE_MODAL_H

enum {
    MODAL_STRING,       /* harmonic: 1 2 3 4 ...                         */
    MODAL_BAR,          /* free wooden/metal bar: 1 2.76 5.40 8.93 ...    */
    MODAL_MARIMBA,      /* undercut tuned bar: 1 4 10 ...                 */
    MODAL_MEMBRANE,     /* circular drum head (Bessel zeros)              */
    MODAL_PLATE,        /* rectangular plate, gong-like                   */
    MODAL_BELL,         /* church-bell partials (hum, prime, tierce ...)  */
    MODAL_GLASS,        /* wine glass / bottle                            */
    MODAL_KINDS
};

#define MODAL_MAX 24

typedef struct {
    int   n;                        /* modes in use */
    float a1[MODAL_MAX], a2[MODAL_MAX], in[MODAL_MAX];
    float y1[MODAL_MAX], y2[MODAL_MAX];
} modal_res;

typedef struct {
    float freq;         /* fundamental, Hz */
    float decay;        /* seconds for the fundamental to fall 60 dB */
    float tone;         /* 0 = all modes ring equally long; 1..2 = highs die fast (wood) */
    float position;     /* strike point, 0 (edge/centre) .. 0.5 (middle) */
    float bright;       /* 0..1: overall weight of upper modes */
    float stretch;      /* inharmonicity: >0 spreads upper modes sharp, <0 flat */
    int   modes;        /* how many modes to use (<= MODAL_MAX), 0 = all */
} modal_params;

/* tune a resonator bank; keeps the current ring if `keep` is set */
void  modal_setup(modal_res *m, int kind, const modal_params *p, float rate, int keep);
float modal_tick(modal_res *m, float x);
void  modal_clear(modal_res *m);
/* 1 while anything is still audible above about -90 dB */
int   modal_active(const modal_res *m);

/* mallet: a single strike smoothed by two one-pole lowpasses */
typedef struct {
    float x, s1, s2, c;
} modal_mallet;

/* hardness_hz: ~300 soft felt .. ~8000 hard metal */
void  mallet_strike(modal_mallet *e, float amp, float hardness_hz, float rate);
float mallet_tick(modal_mallet *e);

#endif
