/*
 * music.c -- procedural background music; see music.h.
 *
 * A slow composer picks chords (a random walk over a short list per mood)
 * and plays them as a soft detuned pad over a sine bass; above that a
 * melody wanders the mode's scale in phrases with rests, landing on chord
 * tones on strong beats.  Singing bowls (Vessel, vessel_bridge.h) are in
 * every mood: a rubbed bowl sings each chord's root, a struck one rings
 * each chord change in and the odd one marks a bar.  The melody is
 * struck: marimba near the surface and soft bars deeper (modal.c), then
 * crystal bowls in the abyss and metal ones in the depths.  Everything
 * goes through a small Freeverb-style reverb (dsp.c).
 *
 * The composer never makes sound itself: it hands notes to instruments
 * (see "Instruments" below), each a small set of functions -- play a
 * note, let held notes go, render.  A mood names the instruments it
 * uses, so a new instrument is a new set of functions and a line in the
 * mood table.
 *
 * The four moods follow the ambience tiers:
 *   shallow  D dorian,   76 bpm, marimba, most active
 *   deep     A aeolian,  62 bpm, soft bars
 *   abyss    E phrygian, 52 bpm, crystal bowls, long chords
 *   depths   C locrian,  44 bpm, metal bowls, sparse and low
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "sound_backend.h"
#include "dsp.h"
#include "modal.h"
#include "music.h"
#include "vessel_bridge.h"

#define RATE   ((float)SND_RATE)
#define PI_F   3.14159265f
#define STEPS_PER_BAR 8                 /* eighth notes in 4/4 */

/* ------------------------------------------------------------------ */
/* Instrument interface                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    float freq;                 /* Hz */
    float amp;                  /* level, roughly 0..1 */
    float pan;                  /* -1 .. 1 */
    int   kind;                 /* instrument-specific: struck = MODAL_*, pad: 1 = bass */
    float hard, decay, tone, bright;    /* struck instruments: mallet and body */
} music_note;

enum { MCTL_CUTOFF };           /* controls: pad filter cutoff, Hz */

typedef struct {
    void (*reset)(void);
    void (*play)(const music_note *n);
    void (*release)(void);                  /* let held notes go */
    void (*control)(int ctl, float value);
    /* add `frames` stereo frames to out and a mono reverb send to wet */
    void (*render)(float *out, float *wet, int frames);
} music_instrument;

static music_instrument pad_inst, struck_inst, bowl_inst, drone_inst, drum_inst;  /* defined below */

/* a singing bowl and mallet for bowl_inst's notes: VBOWL_* and VMALLET_* */
#define BOWL(bowl, mallet) ((bowl) + 2 * (mallet))

/* ------------------------------------------------------------------ */
/* Moods                                                               */
/* ------------------------------------------------------------------ */

static const int dorian[7]   = { 0, 2, 3, 5, 7, 9, 10 };
static const int aeolian[7]  = { 0, 2, 3, 5, 7, 8, 10 };
static const int phrygian[7] = { 0, 1, 3, 5, 7, 8, 10 };
static const int locrian[7]  = { 0, 1, 3, 5, 6, 8, 10 };

typedef struct {
    int         root;           /* MIDI note of the bass tonic */
    const int  *scale;
    float       bpm;
    float       density;        /* melody notes per step, roughly */
    const music_instrument *lead;       /* melody and interludes */
    const music_instrument *harmony;    /* chords and bass */
    const music_instrument *bells;      /* the odd bell on a bar line */
    const music_instrument *drone;      /* sings the chord root, or NULL */
    int         kind;           /* lead's body: MODAL_* or BOWL() */
    float       hard, decay, tone, bright;
    float       mel_level;
    int         chords[5];      /* scale degrees of chord roots */
    int         nchords;
    int         bars_per_chord;
    float       bell_prob;      /* per bar */
    int         bell_kind;      /* the bells' body: MODAL_* or BOWL() */
    int         drone_kind;     /* the drone's bowl: VBOWL_* */
    float       pad_cut;        /* Hz */
    float       pad_level, bass_level;
    float       reverb_fb;
    /*
     * The drum: one bar of eighths, 'X' a full hit, 'x' a soft one, 'g'
     * a ghost tap on the rim that plays only now and then, '.' a rest.
     * It plays every drum_bars bars (0 = no drum), tuned to drum_hz.
     */
    const char *drums;
    int         drum_bars;
    float       drum_hz, drum_level;
} mood_info;

/*
 * Singing bowls (Vessel) are in every mood: a rubbed bowl sings each
 * chord's root, and struck bowls mark the bar lines.  Near the surface the
 * melody stays on marimba and bars; in the abyss crystal bowls carry it,
 * and in the depths metal ones.
 */
static const mood_info moods[4] = {
    { 50, dorian,   76, 0.50f, &struck_inst, &pad_inst, &bowl_inst, &drone_inst,
      MODAL_MARIMBA, 1400, 1.4f, 1.0f, 0.40f, 0.50f,
      { 0, 3, 4, 6, 2 }, 5, 2, 0.35f, BOWL(VBOWL_METAL, VMALLET_WOOD), VBOWL_METAL,
      1400, 0.10f, 0.16f, 0.82f, "X..gx.g.", 1, 110, 0.55f },
    { 45, aeolian,  62, 0.32f, &struck_inst, &pad_inst, &bowl_inst, &drone_inst,
      MODAL_BAR,      900, 2.2f, 0.6f, 0.35f, 0.50f,
      { 0, 5, 3, 4, 6 }, 5, 2, 0.30f, BOWL(VBOWL_METAL, VMALLET_SUEDE), VBOWL_METAL,
      1000, 0.12f, 0.18f, 0.85f, "X...x..g", 1,  92, 0.50f },
    { 40, phrygian, 52, 0.18f, &bowl_inst, &pad_inst, &bowl_inst, &drone_inst,
      BOWL(VBOWL_CRYSTAL, VMALLET_SUEDE), 2500, 2.5f, 0.5f, 0.50f, 0.40f,
      { 0, 1, 0, 6 },    4, 4, 0.25f, BOWL(VBOWL_CRYSTAL, VMALLET_WOOD), VBOWL_CRYSTAL,
      700, 0.13f, 0.20f, 0.88f,  "X.....g.", 2,  72, 0.60f },
    { 36, locrian,  44, 0.08f, &bowl_inst, &pad_inst, &bowl_inst, &drone_inst,
      BOWL(VBOWL_METAL, VMALLET_WOOD), 1200, 4.0f, 0.6f, 0.50f, 0.45f,
      { 0, 1, 4 },       3, 4, 0.35f, BOWL(VBOWL_METAL, VMALLET_FELT), VBOWL_METAL,
      450, 0.14f, 0.22f, 0.90f,  "X.......", 2,  55, 0.70f },
};

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

static unsigned long rng = 0x9E3779B9UL;
static int    mood = -1, pending = -1;
static float  gain, gain_target;
static long   step_frames, step_pos;
static int    step, bar;
static dsp_reverb reverb;

static const music_instrument *const instruments[] = {
    &pad_inst, &struck_inst, &bowl_inst, &drone_inst, &drum_inst
};
#define N_INSTRUMENTS ((int)(sizeof instruments / sizeof instruments[0]))

static unsigned long
xrand(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng & 0xFFFFFFFFUL;
}

static float
frand(void)                         /* 0..1 */
{
    return (float)(xrand() & 0xFFFFFF) / 16777216.0f;
}

static float
midi_hz(int note)
{
    return 440.0f * (float)pow(2.0, (note - 69) / 12.0);
}

/* scale degree (any integer) to MIDI note, from the mood's root */
static int
degree_note(const mood_info *mi, int deg, int octave)
{
    int o = deg >= 0 ? deg / 7 : -((-deg + 6) / 7);
    return mi->root + 12 * (o + octave) + mi->scale[deg - o * 7];
}

/* ------------------------------------------------------------------ */
/* Instrument: pad (and bass)                                          */
/* ------------------------------------------------------------------ */

/*
 * Each chord note is two detuned triangles through a lowpass whose
 * cutoff breathes on a slow LFO; a bass note is a plain sine.  Notes
 * swell in and, once released, fade out under the next chord.
 */

#define PAD_SLOTS 10            /* two chords' worth (up to 4 + bass) while crossfading */

typedef struct {
    float freq, ph1, ph2, env, target, lp_l, lp_r, level;
    int   bass;
} pad_slot;

static pad_slot pads[PAD_SLOTS];
static float    pad_lfo, pad_cut = 1000;

static void
pad_reset(void)
{
    memset(pads, 0, sizeof pads);
}

static void
pad_play(const music_note *n)
{
    int i, pick = -1;

    for (i = 0; i < PAD_SLOTS; i++)
        if (pads[i].env < 1e-4f && pads[i].target == 0) {
            pick = i;
            break;
        }
    if (pick < 0) {                     /* steal the quietest releasing slot */
        float least = 2;
        for (i = 0; i < PAD_SLOTS; i++)
            if (pads[i].target == 0 && pads[i].env < least) {
                least = pads[i].env;
                pick = i;
            }
        if (pick < 0)
            return;
    }
    pads[pick].freq = n->freq;
    pads[pick].level = n->amp;
    pads[pick].target = 1;
    pads[pick].env = 0;
    pads[pick].bass = n->kind == 1;
    pads[pick].ph1 = frand();
    pads[pick].ph2 = frand();
}

static void
pad_release(void)
{
    int i;

    for (i = 0; i < PAD_SLOTS; i++)
        pads[i].target = 0;
}

static void
pad_control(int ctl, float value)
{
    if (ctl == MCTL_CUTOFF)
        pad_cut = value;
}

static void
pad_render(float *out, float *wet, int frames)
{
    float cut = 1 - (float)exp(-2 * PI_F * pad_cut / RATE);
    float env_rate = 3.0f / (RATE * 1.2f);     /* swell, ~1.2 s */
    int i, k;

    for (i = 0; i < frames; i++) {
        float dl = 0, dr = 0, c;
        pad_lfo += 0.07f / RATE;
        if (pad_lfo >= 1)
            pad_lfo -= 1;
        c = cut * (0.8f + 0.2f * (float)sin(2 * PI_F * pad_lfo));
        for (k = 0; k < PAD_SLOTS; k++) {
            pad_slot *p = &pads[k];
            float a, b;
            if (p->env < 1e-5f && p->target == 0)
                continue;
            p->env += (p->target - p->env) * env_rate;
            if (p->bass) {
                p->ph1 += p->freq / RATE;
                if (p->ph1 >= 1)
                    p->ph1 -= 1;
                a = (float)sin(2 * PI_F * p->ph1) * p->env * p->level;
                dl += a;
                dr += a;
                continue;
            }
            p->ph1 += p->freq * 1.003f / RATE;
            p->ph2 += p->freq * 0.997f / RATE;
            if (p->ph1 >= 1)
                p->ph1 -= 1;
            if (p->ph2 >= 1)
                p->ph2 -= 1;
            a = p->ph1 < 0.5f ? 4 * p->ph1 - 1 : 3 - 4 * p->ph1;
            b = p->ph2 < 0.5f ? 4 * p->ph2 - 1 : 3 - 4 * p->ph2;
            p->lp_l += c * ((0.7f * a + 0.3f * b) - p->lp_l) + 1e-20f;
            p->lp_r += c * ((0.3f * a + 0.7f * b) - p->lp_r) + 1e-20f;
            dl += p->lp_l * p->env * p->level;
            dr += p->lp_r * p->env * p->level;
        }
        out[i * 2] += dl;
        out[i * 2 + 1] += dr;
        wet[i] += (dl + dr) * 0.3f;
    }
}

static music_instrument pad_inst = {
    pad_reset, pad_play, pad_release, pad_control, pad_render
};

/* ------------------------------------------------------------------ */
/* Instrument: struck (modal) voices                                   */
/* ------------------------------------------------------------------ */

/* Mallet on a modal body (modal.c); the note's kind picks the body. */

#define STRUCK    8             /* melody, echo, arpeggio and bell voices */

typedef struct {
    modal_res    m;
    modal_mallet e;
    int          busy;
    float        gain_l, gain_r;
    long         age;
} struck_voice;

static struck_voice struck[STRUCK];

static void
struck_reset(void)
{
    memset(struck, 0, sizeof struck);
}

static void
struck_play(const music_note *n)
{
    modal_params p;
    struck_voice *v = NULL;
    int i;

    for (i = 0; i < STRUCK; i++)
        if (!struck[i].busy) {
            v = &struck[i];
            break;
        }
    if (v == NULL) {                    /* steal the oldest */
        v = &struck[0];
        for (i = 1; i < STRUCK; i++)
            if (struck[i].age > v->age)
                v = &struck[i];
    }
    p.freq = n->freq;
    p.decay = n->decay;
    p.tone = n->tone;
    p.position = 0.15f + 0.2f * frand();
    p.bright = n->bright;
    p.stretch = 0;
    p.modes = 10;
    modal_setup(&v->m, n->kind, &p, RATE, 0);
    memset(&v->e, 0, sizeof v->e);
    mallet_strike(&v->e, n->amp, n->hard, RATE);
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);
    v->busy = 1;
    v->age = 0;
}

static void
struck_release(void)
{
    /* struck notes ring out on their own */
}

static void
struck_control(int ctl, float value)
{
    (void)ctl;
    (void)value;
}

static void
struck_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < STRUCK; k++) {
        struck_voice *v = &struck[k];
        if (!v->busy)
            continue;
        for (i = 0; i < frames; i++) {
            float y = modal_tick(&v->m, mallet_tick(&v->e)) * 0.35f;
            out[i * 2] += y * v->gain_l;
            out[i * 2 + 1] += y * v->gain_r;
            wet[i] += y;
            if ((++v->age & 1023) == 0 && !modal_active(&v->m)) {
                v->busy = 0;
                break;
            }
        }
    }
}

static music_instrument struck_inst = {
    struck_reset, struck_play, struck_release, struck_control, struck_render
};

/* ------------------------------------------------------------------ */
/* Instrument: drum                                                    */
/* ------------------------------------------------------------------ */

/*
 * A hand drum: a soft mallet on a modal drum head (MODAL_MEMBRANE), with
 * voices of its own so it never takes one from the melody.  Mostly dry:
 * a drum in a long reverb turns to mud.
 */

#define DRUMS      3
#define DRUM_GAIN  0.50f
#define DRUM_WET   0.25f

static struck_voice drum[DRUMS];

static void
drum_reset(void)
{
    memset(drum, 0, sizeof drum);
}

static void
drum_play(const music_note *n)
{
    modal_params p;
    struck_voice *v = &drum[0];
    int i;

    for (i = 1; i < DRUMS; i++)         /* a free voice, else the oldest */
        if (!drum[i].busy ? v->busy || drum[i].age > v->age : v->busy && drum[i].age > v->age)
            v = &drum[i];
    p.freq = n->freq;
    p.decay = n->decay;
    p.tone = n->tone;
    p.position = n->bright;             /* 0 = the centre, 0.5 = by the rim */
    p.bright = 0.3f;
    p.stretch = 0;
    p.modes = 8;
    modal_setup(&v->m, MODAL_MEMBRANE, &p, RATE, 0);
    memset(&v->e, 0, sizeof v->e);
    mallet_strike(&v->e, n->amp, n->hard, RATE);
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);
    v->busy = 1;
    v->age = 0;
}

static void
drum_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < DRUMS; k++) {
        struck_voice *v = &drum[k];
        if (!v->busy)
            continue;
        for (i = 0; i < frames; i++) {
            float y = modal_tick(&v->m, mallet_tick(&v->e)) * DRUM_GAIN;
            out[i * 2] += y * v->gain_l;
            out[i * 2 + 1] += y * v->gain_r;
            wet[i] += y * DRUM_WET;
            if ((++v->age & 1023) == 0 && !modal_active(&v->m)) {
                v->busy = 0;
                break;
            }
        }
    }
}

static music_instrument drum_inst = {
    drum_reset, drum_play, struck_release, struck_control, drum_render
};

/* ------------------------------------------------------------------ */
/* Instrument: struck singing bowls (Vessel)                           */
/* ------------------------------------------------------------------ */

/*
 * A note tunes a sleeping bowl (or the one struck longest ago) and
 * strikes it; the note's kind is BOWL(bowl, mallet).  The note's decay
 * sets how long it rings, from a short tap to the bowl's own long ring.
 * Bowls are created in music_reset, outside the audio thread.
 */

#define BOWLS       6
#define BOWL_GAIN   0.35f
static vbowl *bowl_pool[BOWLS];
static long   bowl_age[BOWLS];
static float  bowl_level[BOWLS];        /* each note's evening-out gain */

/*
 * How loud a strike comes out (peak, velocity 0.6) by bowl, mallet and
 * pitch, measured through vessel_bridge at 44.1 kHz.  Soft mallets stay
 * on the rim too long to excite high notes -- felt loses 40 dB from 110
 * Hz to 1.3 kHz -- while wood stays nearly even.  bowl_play divides by
 * this so a note's loudness follows its velocity, boosting at most 4x:
 * a soft mallet on a high note stays soft rather than becoming a thud.
 */
static const float bowl_hz[8] = { 110, 165, 220, 330, 440, 660, 880, 1320 };
static const float bowl_peak[2][4][8] = {
    {   /* metal */
        { 0.498f, 0.565f, 0.597f, 0.635f, 0.643f, 0.604f, 0.565f, 0.451f },   /* wood */
        { 0.687f, 0.693f, 0.671f, 0.567f, 0.450f, 0.245f, 0.123f, 0.046f },   /* suede */
        { 0.714f, 0.647f, 0.551f, 0.339f, 0.199f, 0.070f, 0.038f, 0.015f },   /* silicone */
        { 0.846f, 0.539f, 0.318f, 0.103f, 0.057f, 0.025f, 0.014f, 0.009f },   /* felt */
    },
    {   /* crystal */
        { 0.442f, 0.611f, 0.648f, 0.667f, 0.687f, 0.700f, 0.686f, 0.585f },
        { 0.775f, 0.797f, 0.801f, 0.672f, 0.539f, 0.314f, 0.159f, 0.066f },
        { 0.848f, 0.718f, 0.630f, 0.419f, 0.251f, 0.098f, 0.055f, 0.021f },
        { 1.081f, 0.705f, 0.415f, 0.145f, 0.080f, 0.035f, 0.021f, 0.011f },
    },
};

static float
bowl_evening(int bowl, int mallet, float hz)
{
    const float *t = bowl_peak[bowl & 1][mallet & 3];
    float peak, x;
    int i;

    if (hz <= bowl_hz[0])
        peak = t[0];
    else if (hz >= bowl_hz[7])
        peak = t[7];
    else {
        for (i = 0; hz > bowl_hz[i + 1]; i++)
            ;
        x = (float)(log(hz / bowl_hz[i]) / log(bowl_hz[i + 1] / bowl_hz[i]));
        peak = (float)exp(log(t[i]) + x * (log(t[i + 1]) - log(t[i])));
    }
    x = 0.6f / peak;
    return x > 4 ? 4 : x;
}
static float  bowl_buf[256 * 2];        /* render scratch, BLOCK frames */

static void
bowl_reset(void)
{
    int i;

    for (i = 0; i < BOWLS; i++) {
        if (bowl_pool[i] == NULL)
            bowl_pool[i] = vbowl_new(RATE);
        vbowl_silence(bowl_pool[i]);
        bowl_age[i] = 0;
    }
}

static void
bowl_play(const music_note *n)
{
    int i, pick = -1;
    float vel;

    for (i = 0; i < BOWLS; i++)
        if (bowl_pool[i] != NULL && !vbowl_awake(bowl_pool[i])) {
            pick = i;
            break;
        }
    if (pick < 0) {                     /* steal the one struck longest ago */
        for (i = 0; i < BOWLS; i++)
            if (bowl_pool[i] != NULL && (pick < 0 || bowl_age[i] > bowl_age[pick]))
                pick = i;
        if (pick < 0)
            return;
        vbowl_silence(bowl_pool[pick]);
    }
    vbowl_tune(bowl_pool[pick], n->kind % 2, n->kind / 2, n->freq, 0,
               n->decay / 8 < 0.15f ? 0.15f : n->decay / 8 > 1 ? 1 : n->decay / 8);
    vel = n->amp * 1.6f;
    vbowl_strike(bowl_pool[pick], vel > 1 ? 1 : vel);
    bowl_level[pick] = bowl_evening(n->kind % 2, n->kind / 2, n->freq);
    bowl_age[pick] = 0;
}

static void
bowl_release(void)
{
    /* struck bowls ring out on their own */
}

static void
bowl_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < BOWLS; k++) {
        if (bowl_pool[k] == NULL || !vbowl_awake(bowl_pool[k]))
            continue;
        memset(bowl_buf, 0, (size_t)frames * 2 * sizeof(float));
        vbowl_render(bowl_pool[k], bowl_buf, frames, BOWL_GAIN * bowl_level[k]);
        for (i = 0; i < frames; i++) {
            out[i * 2] += bowl_buf[i * 2];
            out[i * 2 + 1] += bowl_buf[i * 2 + 1];
            wet[i] += (bowl_buf[i * 2] + bowl_buf[i * 2 + 1]) * 0.5f;
        }
        bowl_age[k] += frames;
    }
}

static music_instrument bowl_inst = {
    bowl_reset, bowl_play, bowl_release, struck_control, bowl_render
};

/* ------------------------------------------------------------------ */
/* Instrument: singing bowl drone (Vessel)                             */
/* ------------------------------------------------------------------ */

/*
 * A bowl rubbed around its rim sings; as a dual bowl a couple of Hz
 * apart, the two beat slowly against each other.  A note (kind: VBOWL_*)
 * starts singing its pitch; a new pitch lifts the singing bowl off --
 * it rings out -- and starts the next, so chords hand over.  Three
 * bowls take turns, so a bowl is never retuned while it is still loud.
 */

#define SINGERS     3
#define DRONE_GAIN  0.22f
#define DRONE_BEAT  2.2f                /* Hz between the two bowls */
static vbowl *singers[SINGERS];
static int    singer_now = -1;
static float  singer_freq[SINGERS];
static long   singer_lifted[SINGERS];   /* frames since lifted off */

static void
drone_reset(void)
{
    int i;

    for (i = 0; i < SINGERS; i++) {
        if (singers[i] == NULL)
            singers[i] = vbowl_new(RATE);
        vbowl_silence(singers[i]);
        singer_freq[i] = 0;
        singer_lifted[i] = 1L << 30;
    }
    singer_now = -1;
}

static void
drone_play(const music_note *n)
{
    int i, pick = -1;

    if (singer_now >= 0 && singer_freq[singer_now] == n->freq)
        return;                         /* already singing it */
    if (singer_now >= 0) {
        vbowl_rub(singers[singer_now], 0, 0.3, 2.0);
        singer_lifted[singer_now] = 0;
    }
    for (i = 0; i < SINGERS; i++) {     /* a sleeping bowl, else the longest lifted */
        if (singers[i] == NULL || i == singer_now)
            continue;
        if (!vbowl_awake(singers[i])) {
            pick = i;
            break;
        }
        if (pick < 0 || singer_lifted[i] > singer_lifted[pick])
            pick = i;
    }
    if (pick < 0)
        return;
    if (vbowl_awake(singers[pick]))
        vbowl_silence(singers[pick]);
    vbowl_tune(singers[pick], n->kind, VMALLET_SUEDE, n->freq, DRONE_BEAT, 1.0);
    vbowl_rub(singers[pick], 1, 0.3, 2.0);
    singer_freq[pick] = n->freq;
    singer_now = pick;
}

static void
drone_release(void)
{
    if (singer_now >= 0) {
        vbowl_rub(singers[singer_now], 0, 0.3, 2.0);
        singer_lifted[singer_now] = 0;
        singer_now = -1;
    }
}

static void
drone_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < SINGERS; k++) {
        if (singers[k] == NULL || !vbowl_awake(singers[k]))
            continue;
        memset(bowl_buf, 0, (size_t)frames * 2 * sizeof(float));
        vbowl_render(singers[k], bowl_buf, frames, DRONE_GAIN);
        for (i = 0; i < frames; i++) {
            out[i * 2] += bowl_buf[i * 2];
            out[i * 2 + 1] += bowl_buf[i * 2 + 1];
            wet[i] += (bowl_buf[i * 2] + bowl_buf[i * 2 + 1]) * 0.3f;
        }
        if (k != singer_now)
            singer_lifted[k] += frames;
    }
}

static music_instrument drone_inst = {
    drone_reset, drone_play, drone_release, struck_control, drone_render
};

/* strike a note on an instrument */
static void
strike_on(const music_instrument *inst, int kind, float freq, float amp, float hard,
          float decay, float tone, float bright, float pan)
{
    music_note n;

    n.freq = freq;
    n.amp = amp;
    n.pan = pan;
    n.kind = kind;
    n.hard = hard;
    n.decay = decay;
    n.tone = tone;
    n.bright = bright;
    inst->play(&n);
}

/* strike a note on the mood's lead instrument */
static void
strike(const mood_info *mi, int kind, float freq, float amp, float hard, float decay,
       float tone, float bright, float pan)
{
    strike_on(mi->lead, kind, freq, amp, hard, decay, tone, bright, pan);
}

/* hold a chord note (or the bass) on the mood's harmony instrument */
static void
pad_note(const mood_info *mi, float freq, float level, int bass)
{
    music_note n;

    memset(&n, 0, sizeof n);
    n.freq = freq;
    n.amp = level;
    n.kind = bass;
    mi->harmony->play(&n);
}

/* ------------------------------------------------------------------ */
/* Composer                                                            */
/* ------------------------------------------------------------------ */

/*
 * Melody is built from motifs: short figures (a rhythm in eighth-note
 * steps and a contour in scale degrees).  Each mood has a bank of three,
 * made up from the seed when the music starts, so a depth keeps its own
 * themes for the whole game -- though now and then one note of a motif
 * drifts, so they slowly evolve.
 *
 * Phrases follow little forms such as A a B a (capital: the motif as it
 * is; small: a variation of it), with free wandering phrases and
 * interludes (the melody rests while the chord is arpeggiated) mixed in.
 * A variation is one or two of: inverted, backwards, at half speed,
 * thinned out, with passing notes filled in, moved up a chord tone, with
 * a soft echo an octave up, or ending on a different chord tone.  Every
 * phrase is placed on a tone of the chord playing when it starts.
 */

#define MOTIF_MAX 12
#define BANK      3

typedef struct {
    int  n, len;                        /* notes; length in steps (8 or 16) */
    signed char at[MOTIF_MAX];          /* step of each note, rising */
    signed char deg[MOTIF_MAX];         /* scale degrees from the anchor */
    unsigned char acc[MOTIF_MAX];       /* accented */
} motif;

enum {
    V_INVERT = 1, V_RETRO = 2, V_AUG = 4, V_THIN = 8,
    V_ORN = 16, V_UP = 32, V_ECHO = 64, V_TAIL = 128
};
static const int var_pool[] = { V_INVERT, V_RETRO, V_AUG, V_THIN, V_ORN, V_UP, V_ECHO, V_TAIL };

enum { P_FREE = -1, P_INTERLUDE = -2 };
#define FORM_MAX 6

static motif  bank[4][BANK];
static int    form[FORM_MAX], form_var[FORM_MAX], form_n, form_pos;
static motif  phrase;                   /* the phrase being played */
static int    phrase_on, phrase_kind, phrase_step, phrase_anchor, phrase_var;
static int    rest_left;
static int    chord_deg;                /* current chord root, scale degree */
static int    mel_deg = 7;              /* free phrases: where the walk is */

typedef struct { int steps, deg; float amp; } echo_note;
static echo_note echoes[8];

/* chance of adding the 7th to a chord, per mood */
static const float seventh_prob[4] = { 0.25f, 0.35f, 0.25f, 0.10f };

static void
new_chord(const mood_info *mi, int force_tonic)
{
    int deg = chord_deg, tries = 0, k, notes;
    float level;

    if (force_tonic)
        deg = 0;
    else
        while (deg == chord_deg && tries++ < 8)
            deg = mi->chords[xrand() % (unsigned long)mi->nchords];
    chord_deg = deg;
    mi->harmony->release();
    notes = frand() < seventh_prob[mi - moods] ? 4 : 3;
    level = notes == 4 ? mi->pad_level * 0.8f : mi->pad_level;
    for (k = 0; k < notes; k++)
        pad_note(mi, midi_hz(degree_note(mi, deg + 2 * k, 1)), level, 0);
    pad_note(mi, midi_hz(degree_note(mi, deg, 0)), mi->bass_level, 1);
    if (mi->drone != NULL) {            /* a bowl sings the root */
        music_note n;
        memset(&n, 0, sizeof n);
        n.freq = midi_hz(degree_note(mi, deg, 1));
        n.amp = 1;
        n.kind = mi->drone_kind;
        mi->drone->play(&n);
    }
    /* and a struck bowl rings the change in, an octave over the bass */
    strike_on(mi->bells, mi->bell_kind, midi_hz(degree_note(mi, deg, 1)),
              0.45f, 2000, 5.0f, 0.5f, 0.5f, (frand() - 0.5f) * 0.6f);
}

static int
is_chord_tone(int deg)
{
    int d = ((deg - chord_deg) % 7 + 7) % 7;
    return d == 0 || d == 2 || d == 4;
}

/* nudge a degree onto the nearest chord tone */
static int
snap_chord(int deg)
{
    if (is_chord_tone(deg))
        return deg;
    return is_chord_tone(deg + 1) ? deg + 1 : deg - 1;
}

/* chord tone of the current chord nearest to `target` (scale degrees) */
static int
anchor_near(int target)
{
    int best = chord_deg, k, o;

    for (o = -2; o <= 3; o++)
        for (k = 0; k <= 4; k += 2) {
            int d = chord_deg + k + 7 * o;
            if (abs(d - target) < abs(best - target))
                best = d;
        }
    return best;
}

/* keep a melody degree in a comfortable register */
static int
fold(int deg)
{
    while (deg < 2)
        deg += 7;
    while (deg > 16)
        deg -= 7;
    return deg;
}

/* make up a motif in the mood's character */
static void
gen_motif(const mood_info *mi, motif *m)
{
    int n, i, j, shape, d;

    m->len = mi->density > 0.3f && (xrand() & 1) ? 8 : 16;
    n = 2 + (int)(mi->density * 5 * (m->len / 8)) + (int)(xrand() % 2);
    if (n > 8)
        n = 8;
    /* rhythm: the first note on the downbeat, the others mostly on beats */
    m->at[0] = 0;
    for (i = 1; i < n; ) {
        int s = 1 + (int)(xrand() % (unsigned long)(m->len - 1));
        if ((s & 1) && frand() < 0.6f)
            continue;
        for (j = 0; j < i && m->at[j] != s; j++)
            ;
        if (j == i)
            m->at[i++] = (signed char) s;
    }
    for (i = 1; i < n; i++)             /* sort */
        for (j = i; j > 0 && m->at[j - 1] > m->at[j]; j--) {
            signed char t = m->at[j]; m->at[j] = m->at[j - 1]; m->at[j - 1] = t;
        }
    /* contour: arch, rise, fall or wave, in steps with the odd leap */
    shape = (int)(xrand() % 4);
    m->deg[0] = (signed char)(2 * (int)(xrand() % 3));     /* 0, 2 or 4 */
    for (i = 1; i < n; i++) {
        int dir = shape == 0 ? (i <= n / 2 ? 1 : -1) :
                  shape == 1 ? 1 : shape == 2 ? -1 : (i & 1 ? 1 : -1);
        float r = frand();
        if (frand() < 0.25f)
            dir = -dir;
        d = m->deg[i - 1] + dir * (r < 0.6f ? 1 : r < 0.9f ? 2 : 3);
        m->deg[i] = (signed char)(d < -5 ? -5 : d > 7 ? 7 : d);
    }
    d = m->deg[n - 1];                  /* end on a chord tone */
    if (((d % 7) + 7) % 7 != 0 && ((d % 7) + 7) % 7 != 2 && ((d % 7) + 7) % 7 != 4)
        m->deg[n - 1] = (signed char)(d + 1);
    for (i = 0; i < n; i++)
        m->acc[i] = (unsigned char)(m->at[i] % 4 == 0);
    m->n = n;
}

/* drift one note of a motif: its pitch by a step, or its time by one */
static void
mutate_motif(motif *m)
{
    int i, t;

    if (m->n < 2)
        return;
    i = 1 + (int)(xrand() % (unsigned long)(m->n - 1));
    if (xrand() & 1) {
        m->deg[i] = (signed char)(m->deg[i] + (xrand() & 1 ? 1 : -1));
        return;
    }
    t = m->at[i] + (xrand() & 1 ? 1 : -1);
    if (t > m->at[i - 1] && (i == m->n - 1 ? t < m->len : t < m->at[i + 1])) {
        m->at[i] = (signed char) t;
        m->acc[i] = (unsigned char)(t % 4 == 0);
    }
}

/* the motif with a variation applied */
static void
vary(const motif *src, int var, motif *out)
{
    motif m = *src;
    int i, j, k;

    if (var & V_THIN) {                 /* keep accents, drop some others */
        for (i = j = 0; i < m.n; i++)
            if (i == 0 || m.acc[i] || frand() < 0.6f) {
                m.at[j] = m.at[i]; m.deg[j] = m.deg[i]; m.acc[j] = m.acc[i];
                j++;
            }
        m.n = j;
    }
    if (var & V_INVERT)                 /* mirror the contour about the first note */
        for (i = 1; i < m.n; i++)
            m.deg[i] = (signed char)(2 * m.deg[0] - m.deg[i]);
    if (var & V_RETRO) {                /* backwards */
        motif r = m;
        int last = m.at[m.n - 1];
        for (i = 0; i < m.n; i++) {
            r.at[i] = (signed char)(last - m.at[m.n - 1 - i]);
            r.deg[i] = m.deg[m.n - 1 - i];
            r.acc[i] = (unsigned char)(r.at[i] % 4 == 0);
        }
        m = r;
    }
    if ((var & V_AUG) && m.len == 8) {  /* half speed */
        for (i = 0; i < m.n; i++) {
            m.at[i] = (signed char)(m.at[i] * 2);
            m.acc[i] = (unsigned char)(m.at[i] % 4 == 0);
        }
        m.len = 16;
    }
    if (var & V_ORN)                    /* fill leaps with passing notes */
        for (i = 0; i + 1 < m.n && m.n < MOTIF_MAX; i++) {
            int gap = m.at[i + 1] - m.at[i], leap = m.deg[i + 1] - m.deg[i];
            if (gap >= 2 && (leap >= 2 || leap <= -2)) {
                for (k = m.n; k > i + 1; k--) {
                    m.at[k] = m.at[k - 1]; m.deg[k] = m.deg[k - 1]; m.acc[k] = m.acc[k - 1];
                }
                m.at[i + 1] = (signed char)(m.at[i] + gap / 2);
                m.deg[i + 1] = (signed char)(m.deg[i] + leap / 2);
                m.acc[i + 1] = 0;
                m.n++;
                i++;
            }
        }
    if (var & V_TAIL)                   /* land somewhere else */
        m.deg[m.n - 1] = (signed char)(m.deg[m.n - 1] + (xrand() & 1 ? 2 : -2));
    *out = m;
}

/* a variation: one or two changes, never the same twice */
static int
pick_var(void)
{
    int v = var_pool[xrand() % (sizeof var_pool / sizeof var_pool[0])];

    if (frand() < 0.4f)
        v |= var_pool[xrand() % (sizeof var_pool / sizeof var_pool[0])];
    return v;
}

/*
 * The next few phrases.  Letters are motifs (A and B are two different
 * ones from the bank), capital = as written, small = varied; F = a free
 * wandering phrase, I = an interlude.
 */
static void
new_form(int first)
{
    static const char *const forms[] = {
        "AaBa", "ABab", "AaaI", "AbaI", "FAaI", "AaBbI", "IAaBa", "AFaI",
    };
    const char *f = first ? "IAaBa" : forms[xrand() % (sizeof forms / sizeof forms[0])];
    int a = (int)(xrand() % BANK), b = (a + 1 + (int)(xrand() % (BANK - 1))) % BANK;

    for (form_n = 0; f[form_n] && form_n < FORM_MAX; form_n++) {
        char c = f[form_n];
        form_var[form_n] = 0;
        if (c == 'F')
            form[form_n] = P_FREE;
        else if (c == 'I')
            form[form_n] = P_INTERLUDE;
        else {
            form[form_n] = (c == 'A' || c == 'a') ? a : b;
            if (c == 'a' || c == 'b')
                form_var[form_n] = pick_var();
        }
    }
    form_pos = 0;
    if (!first && mood >= 0 && frand() < 0.35f)  /* themes drift over time */
        mutate_motif(&bank[mood][xrand() % BANK]);
}

static void
start_phrase(const mood_info *mi)
{
    int was = phrase_kind;

    if (form_pos >= form_n)
        new_form(0);
    if (form[form_pos] == P_INTERLUDE && was == P_INTERLUDE && form_pos + 1 < form_n)
        form_pos++;                     /* no two interludes in a row */
    phrase_kind = form[form_pos];
    phrase_var = form_var[form_pos];
    form_pos++;
    phrase_step = 0;
    phrase_on = 1;
    if (phrase_kind >= 0) {
        vary(&bank[mi - moods][phrase_kind], phrase_var, &phrase);
        phrase_anchor = anchor_near((phrase_var & V_UP) ? 9 : 7);
    } else
        phrase.len = 16;                /* free and interludes: two bars */
}

static void
play_note(const mood_info *mi, int deg, float amp)
{
    strike(mi, mi->kind, midi_hz(degree_note(mi, deg, 1)), mi->mel_level * amp,
           mi->hard * (0.8f + 0.4f * frand()), mi->decay, mi->tone, mi->bright,
           (frand() - 0.5f) * 0.6f);
}

static void
melody_step(const mood_info *mi)
{
    static const int moves[] = { -2, -1, -1, -1, 1, 1, 1, 2, 3, -3, 0 };
    static const int arp[] = { 0, 2, 4, 2, 0, 2, 4, 7 };
    int strong = step % 4 == 0, i;

    for (i = 0; i < 8; i++)             /* echoes due */
        if (echoes[i].steps > 0 && --echoes[i].steps == 0)
            play_note(mi, echoes[i].deg, echoes[i].amp);
    if (rest_left > 0) {
        rest_left--;
        return;
    }
    if (!phrase_on)
        start_phrase(mi);

    if (phrase_kind >= 0) {             /* a motif */
        for (i = 0; i < phrase.n; i++) {
            int deg;
            float amp;
            if (phrase.at[i] != phrase_step)
                continue;
            deg = fold(phrase_anchor + phrase.deg[i]);
            if (strong && phrase.acc[i] && frand() < 0.5f)
                deg = snap_chord(deg);  /* keep accents in the harmony */
            amp = phrase.acc[i] ? 1.0f : 0.6f + 0.3f * frand();
            play_note(mi, deg, amp);
            mel_deg = deg;
            if ((phrase_var & V_ECHO) && phrase.acc[i]) {
                int e;
                for (e = 0; e < 8 && echoes[e].steps > 0; e++)
                    ;
                if (e < 8) {
                    echoes[e].steps = 3;
                    echoes[e].deg = deg + 7;
                    echoes[e].amp = amp * 0.35f;
                }
            }
        }
    } else if (phrase_kind == P_INTERLUDE) {   /* arpeggiate the chord, softly */
        int every = mi->density > 0.25f ? 2 : 4;
        if (phrase_step % every == 0)
            strike(mi, mi->kind,
                   midi_hz(degree_note(mi, chord_deg + arp[(phrase_step / every) % 8], 1)),
                   mi->mel_level * 0.35f, mi->hard * 0.6f, mi->decay, mi->tone,
                   mi->bright * 0.8f, (frand() - 0.5f) * 0.8f);
    } else {                            /* free: wander the scale */
        float p = mi->density * (strong ? 1.5f : step % 2 == 0 ? 1.0f : 0.5f);
        if (frand() < p) {
            mel_deg += moves[xrand() % (sizeof moves / sizeof moves[0])];
            if (mel_deg < 4)
                mel_deg = 4 + (4 - mel_deg);
            if (mel_deg > 14)
                mel_deg = 14 - (mel_deg - 14);
            if (strong && !is_chord_tone(mel_deg))
                mel_deg = snap_chord(mel_deg);
            play_note(mi, mel_deg, strong ? 1.0f : 0.6f + 0.3f * frand());
        }
    }
    if (++phrase_step >= phrase.len) {
        phrase_on = 0;
        rest_left = (int)((1 - mi->density) * 8) + (int)(xrand() % 4);
    }
}

/* the drum's part for this eighth, from the mood's pattern */
static void
drum_step(const mood_info *mi)
{
    char c;
    music_note n;

    if (mi->drum_bars == 0 || bar % mi->drum_bars != 0)
        return;
    c = mi->drums[step];
    if (c == '.' || (c == 'g' && frand() >= 0.35f))
        return;
    memset(&n, 0, sizeof n);
    n.freq = mi->drum_hz * (c == 'g' ? 1.5f : 1.0f) * (0.98f + 0.04f * frand());
    n.amp = mi->drum_level * (c == 'X' ? 1.0f : c == 'x' ? 0.6f : 0.3f)
            * (0.9f + 0.2f * frand());
    n.hard = c == 'g' ? 2500.0f : 700.0f;    /* palm in the middle, fingers on the rim */
    n.decay = c == 'g' ? 0.25f : 0.6f;
    n.tone = 0.5f;
    n.bright = c == 'g' ? 0.45f : 0.1f;
    n.pan = c == 'g' ? 0.25f : -0.1f;
    drum_inst.play(&n);
}

static void
on_step(void)
{
    const mood_info *mi;

    if (step == 0) {                        /* bar line */
        if (pending != mood) {
            mood = pending;
            if (mood < 0) {
                int k;
                gain_target = 0;
                for (k = 0; k < N_INSTRUMENTS; k++)
                    instruments[k]->release();
                return;
            }
            gain_target = 1;
            bar = 0;
            mel_deg = 7;
            phrase_on = 0;
            rest_left = 0;
            memset(echoes, 0, sizeof echoes);
            new_form(1);                    /* open with an interlude */
            step_frames = (long)(RATE * 60 / moods[mood].bpm / 2);
            new_chord(&moods[mood], 1);
        } else if (mood >= 0 && bar % moods[mood].bars_per_chord == 0)
            new_chord(&moods[mood], 0);
        if (mood >= 0 && frand() < moods[mood].bell_prob) {
            mi = &moods[mood];
            strike_on(mi->bells, mi->bell_kind,
                   midi_hz(degree_note(mi, chord_deg + (xrand() & 1 ? 4 : 2), 1)),
                   0.32f, 2000, 3.5f, 0.5f, 0.5f, (frand() - 0.5f));
        }
    }
    if (mood >= 0) {
        drum_step(&moods[mood]);
        melody_step(&moods[mood]);
    }
}

/* ------------------------------------------------------------------ */
/* Public                                                              */
/* ------------------------------------------------------------------ */

void
music_reset(unsigned long seed)
{
    rng = seed ? seed : 0x9E3779B9UL;
    mood = pending = -1;
    gain = gain_target = 0;
    step = bar = 0;
    step_pos = 0;
    step_frames = (long)(RATE / 2);
    {
        int m, k;
        for (m = 0; m < 4; m++)         /* each depth's themes for this game */
            for (k = 0; k < BANK; k++)
                gen_motif(&moods[m], &bank[m][k]);
    }
    phrase_on = 0;
    form_n = form_pos = 0;
    rest_left = 0;
    memset(echoes, 0, sizeof echoes);
    {
        int k;
        for (k = 0; k < N_INSTRUMENTS; k++)
            instruments[k]->reset();
    }
    dsp_reverb_init(&reverb, moods[0].reverb_fb, 0.3f);
}

void
music_free(void)
{
    int i;

    for (i = 0; i < BOWLS; i++) {
        vbowl_free(bowl_pool[i]);
        bowl_pool[i] = NULL;
    }
    for (i = 0; i < SINGERS; i++) {
        vbowl_free(singers[i]);
        singers[i] = NULL;
    }
    singer_now = -1;
}

void
music_set_mood(int m)
{
    pending = m < -1 ? -1 : m > 3 ? 3 : m;
}

/* sub-block size: notes still start on the exact frame of their step */
#define BLOCK 256

void
music_render(float *dry, float *send, int frames)
{
    const mood_info *mi = &moods[mood >= 0 ? mood : pending >= 0 ? pending : 0];
    float glide = 1.0f / (RATE * 1.5f);        /* overall fade */
    float out[BLOCK * 2], wet[BLOCK];
    int pos = 0, i, k;

    (void)send;                                 /* the music has its own reverb */
    if (mood < 0 && pending < 0 && gain <= 0)
        return;                                 /* silent and idle */
    while (pos < frames) {
        int n;

        if (step_pos <= 0) {                    /* the next eighth note */
            step_pos = step_frames + 1;
            on_step();
            if (++step >= STEPS_PER_BAR) {
                step = 0;
                bar++;
            }
            mi = &moods[mood >= 0 ? mood : pending >= 0 ? pending : 0];
        }
        n = frames - pos;
        if (n > step_pos)
            n = (int)step_pos;
        if (n > BLOCK)
            n = BLOCK;
        memset(out, 0, (size_t)n * 2 * sizeof(float));
        memset(wet, 0, (size_t)n * sizeof(float));
        for (k = 0; k < N_INSTRUMENTS; k++) {
            instruments[k]->control(MCTL_CUTOFF, mi->pad_cut);
            instruments[k]->render(out, wet, n);
        }
        reverb.feedback = mi->reverb_fb;
        for (i = 0; i < n; i++) {
            float wl, wr;
            /* overall fade in/out */
            if (gain < gain_target)
                gain = gain + glide > gain_target ? gain_target : gain + glide;
            else if (gain > gain_target)
                gain = gain - glide < gain_target ? gain_target : gain - glide;
            dsp_reverb_tick(&reverb, wet[i] * 0.04f, &wl, &wr);
            dry[(pos + i) * 2]     += (out[i * 2] + wl * 1.2f) * gain * 0.5f;
            dry[(pos + i) * 2 + 1] += (out[i * 2 + 1] + wr * 1.2f) * gain * 0.5f;
        }
        step_pos -= n;
        pos += n;
    }
}
