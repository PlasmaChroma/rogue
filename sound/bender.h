/*
 * bender.h -- a clocked buffer that bends and corrupts the music.
 *
 * Internal to the sound module, run inside music_render on the music's
 * finished output (reverb and all), so it's called with the backend lock
 * held.  The idea is a beat repeater with a dirty mind: each beat it takes
 * the beat just played, cuts it into 2^repeats slices and plays those back
 * -- repeated, out of order, at odd rates or backwards, with gaps -- and
 * then grinds the result through one corruption.  At mix 0 the music
 * passes through untouched.
 */
#ifndef ROGUE_BENDER_H
#define ROGUE_BENDER_H

enum {
    BEND_FX_NONE,
    BEND_FX_DECIMATE,           /* fewer bits, held samples: aliasing grit */
    BEND_FX_DESTROY,            /* hard exponential fuzz */
    BEND_FX_FILTER,             /* a DJ filter: low pass under 0.5, high pass over */
    BEND_FX_COUNT
};

typedef struct {
    float mix;          /* 0 = the music as it is .. 1 = all bent; glides */
    int   beats;        /* the capture: 1 or 2 beats */
    int   repeats;      /* 0..5: the capture is cut into 2^repeats slices */
    float bend;         /* 0..1: how often and how far the playback rate strays
                           (octaves, fifths, backwards, tape-stop glides) */
    float brk;          /* 0..1: extra slicing, slices out of order, gaps */
    int   freeze;       /* stop capturing and keep chewing what's there */
    int   fx;           /* BEND_FX_* */
    float corrupt;      /* 0..1: how hard the fx works */
} bend_params;

void bender_reset(unsigned long seed);
/* the new settings take hold at the next capture boundary; mix glides now.
   It's safe to call on any beat: a glitch can change its fx as it goes. */
void bender_set(const bend_params *p);
/* the music's beat: a capture boundary */
void bender_beat(void);
/* bend `frames` interleaved stereo frames in place */
void bender_process(float *lr, int frames);

#endif
