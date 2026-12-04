/*
 * music.c -- procedural background music; see music.h.
 *
 * A slow composer plays chords from a progression that grows variations
 * of itself (see Progressions), as a dark, driven pad -- some strummed --
 * over a low pedal drone and a sine bass; above that a
 * melody wanders the mode's scale in phrases with rests, landing on chord
 * tones on strong beats.  Singing bowls (Vessel, vessel_bridge.h) are in
 * every mood: a rubbed bowl sings each chord's root, a struck one rings
 * each chord change in and the odd one marks a bar.  The melody is
 * struck: marimba near the surface and soft bars deeper (modal.c), then
 * crystal bowls in the abyss and metal ones in the depths.  Everything
 * goes through a small Freeverb-style reverb (dsp.c), and last of all
 * through the bender (bender.c), which can stutter, bend and corrupt it
 * for a few bars at a time (see Glitches).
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
 * and one more for the title screen, before a game starts:
 *   title    A aeolian,  64 bpm, a soft hand drum and shaker, the odd
 *            marimba note, a felt-struck bowl on each chord; no pads
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "sound_backend.h"
#include "dsp.h"
#include "modal.h"
#include "music.h"
#include "vessel_bridge.h"
#include "bender.h"

#define RATE   ((float)SND_RATE)
#define PI_F   3.14159265f
#define STEPS_PER_BAR 8                 /* eighth notes in 4/4 */
#define MOODS  5                        /* the four depths and the title */

/* ------------------------------------------------------------------ */
/* Instrument interface                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    float freq;                 /* Hz */
    float amp;                  /* level, roughly 0..1 */
    float pan;                  /* -1 .. 1 */
    int   kind;                 /* instrument-specific: struck = MODAL_*, pad: 1 = bass */
    float hard, decay, tone, bright;    /* struck instruments: mallet and body */
    float delay;                /* drum: seconds after the step it sounds */
} music_note;

enum {                          /* controls */
    MCTL_CUTOFF,                /* pad filter cutoff, Hz */
    MCTL_HEAT                   /* how far into the fight music, 0..1 */
};

typedef struct {
    void (*reset)(void);
    void (*play)(const music_note *n);
    void (*release)(void);                  /* let held notes go */
    void (*control)(int ctl, float value);
    /* add `frames` stereo frames to out and a mono reverb send to wet */
    void (*render)(float *out, float *wet, int frames);
} music_instrument;

static music_instrument pad_inst, struck_inst, bowl_inst, drone_inst, drum_inst,
                        shaker_inst, gpad_inst, glead_inst, ikit_inst; /* defined below */

/* a singing bowl and mallet for bowl_inst's notes: VBOWL_* and VMALLET_* */
#define BOWL(bowl, mallet) ((bowl) + 2 * (mallet))

/* gritty lead timbres (glead_inst's note.kind) */
enum { GLEAD_ACID, GLEAD_SAW, GLEAD_CLANG, GLEAD_DOOM };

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
    const music_instrument *perc;       /* hand drum or industrial kit */
    int         kind;           /* lead's body: MODAL_*, BOWL(), or GLEAD_* */
    float       hard, decay, tone, bright;
    float       mel_level;
    int         chords[5];      /* the chord roots it uses (scale degrees);
                                   a repeat makes that chord likelier */
    int         nchords;
    int         bars_per_chord;
    float       bell_prob;      /* per bar */
    int         bell_kind;      /* the bells' body: MODAL_* or BOWL() */
    int         drone_kind;     /* the drone's bowl: VBOWL_* */
    float       pad_cut;        /* Hz */
    float       pad_level, bass_level;
    float       reverb_fb;
    /*
     * Percussion: one bar of sixteenths, a stroke or '.' each.  'B' is
     * bass/kick, 'T' is tone/clang, 'S' is slap/snare; lower case plays
     * softer, and 'g' is a ghost/hat stroke.  On the bar before a chord
     * change drum_fill (4 strokes, or NULL) sometimes replaces the last beat.
     */
    const char *drums, *drum_fill;
    float       drum_hz, drum_level;
    /*
     * In a fight (see Fight music): the drum's busier bar and fill, and a
     * shaker/hat on sixteenths, 'X' accented, 'x' soft, '.' a rest.
     */
    const char *fight_drums, *fight_fill, *shaker;
    float       shaker_level;
    float       shaker_rest;    /* the shaker out of a fight, 0..1 of its level */
    int         shaker_kind;    /* 0 = gourd shaker, 1 = gritty metallic hat */
} mood_info;

/*
 * Two complete soundtracks, each with the four dungeon depths and a title:
 *   [MUSIC_STYLE_ORIGINAL]  acoustic/ritual: marimba, bars, Vessel singing
 *                           bowls, hand drum, gourd shaker, warm driven pad.
 *   [MUSIC_STYLE_GRITTY]    dark industrial: acid/FM/doom synth leads,
 *                           growling Reese bass, driven power pad & furnace
 *                           drone, industrial drum kit, iron plates/bells.
 */
static const mood_info moods[MUSIC_STYLES][MOODS] = {
    { /* ---- Original ---- */
        { 50, dorian,   76, 0.50f, &struck_inst, &pad_inst, &bowl_inst, &drone_inst, &drum_inst,
          MODAL_MARIMBA, 1400, 1.4f, 1.0f, 0.40f, 0.50f,
          { 0, 3, 4, 6, 2 }, 5, 2, 0.35f, BOWL(VBOWL_METAL, VMALLET_WOOD), VBOWL_METAL,
          1400, 0.10f, 0.16f, 0.82f, "B.gtS.T.B.t.S.gt", "tTSS", 196, 0.55f,
          "B.tTSgTtB.tTS.TS", "TSTS", "xxXxxxXxxxXxxxXx", 0.30f, 0.00f, 0 },
        { 45, aeolian,  62, 0.32f, &struck_inst, &pad_inst, &bowl_inst, &drone_inst, &drum_inst,
          MODAL_BAR,      900, 2.2f, 0.6f, 0.35f, 0.50f,
          { 0, 5, 3, 4, 6 }, 5, 2, 0.30f, BOWL(VBOWL_METAL, VMALLET_SUEDE), VBOWL_METAL,
          1000, 0.12f, 0.18f, 0.85f, "B..t..T.B..g.TT.", "t.TS", 165, 0.50f,
          "B.gtS.TgB.gtS.TT", "tTSS", "x.Xxx.Xxx.Xxx.Xx", 0.28f, 0.00f, 0 },
        { 40, phrygian, 52, 0.18f, &bowl_inst, &pad_inst, &bowl_inst, &drone_inst, &drum_inst,
          BOWL(VBOWL_CRYSTAL, VMALLET_SUEDE), 2500, 2.5f, 0.5f, 0.50f, 0.40f,
          { 0, 1, 0, 6 },    4, 4, 0.25f, BOWL(VBOWL_CRYSTAL, VMALLET_WOOD), VBOWL_CRYSTAL,
          700, 0.13f, 0.20f, 0.88f,  "B.....g.Bb....T.", "..tT", 131, 0.55f,
          "B..tS.T.Bb.tS.Tt", "tTTS", "x.X.x.X.x.X.x.X.", 0.26f, 0.00f, 0 },
        { 36, locrian,  44, 0.08f, &bowl_inst, &pad_inst, &bowl_inst, &drone_inst, &drum_inst,
          BOWL(VBOWL_METAL, VMALLET_WOOD), 1200, 4.0f, 0.6f, 0.50f, 0.45f,
          { 0, 1, 4 },       3, 4, 0.35f, BOWL(VBOWL_METAL, VMALLET_FELT), VBOWL_METAL,
          450, 0.14f, 0.22f, 0.90f,  "Bb......B.......", NULL,      98, 0.60f,
          "Bb..S.t.Bb.tS.T.", "ttTS", "..X.x.X...X.x.X.", 0.25f, 0.00f, 0 },
        { 45, aeolian,  64, 0.06f, &struck_inst, &pad_inst, &bowl_inst, NULL, &drum_inst,
          MODAL_MARIMBA, 1000, 1.8f, 0.8f, 0.35f, 0.48f,
          { 0, 5, 3, 6 },    4, 4, 0.15f, BOWL(VBOWL_METAL, VMALLET_FELT), VBOWL_METAL,
          900, 0.00f, 0.00f, 0.86f,  "b.....t.....g.t.", "..tt", 165, 0.60f,
          NULL, NULL, "x.x.X.x.x.x.X.x.", 0.26f, 0.70f, 0 },
    },
    { /* ---- Gritty ---- */
        /* shallow: driving dark industrial groove, acid-saw pluck, Reese bass, iron plate */
        { 50, dorian,   94, 0.55f, &glead_inst, &gpad_inst, &struck_inst, NULL, &ikit_inst,
          GLEAD_ACID,  3200, 0.42f, 3.2f, 0.75f, 0.38f,
          { 0, 6, 3, 4, 1 }, 5, 2, 0.30f, MODAL_PLATE, 0,
          1600, 0.11f, 0.18f, 0.74f, "B..gS..gB.b.S.tT", "tTSS", 145, 0.62f,
          "B.b.S.tTB.b.S.TS", "BTSS", "xxXxxxXxxxXxxxXx", 0.28f, 0.18f, 1 },
        /* deep: heavy stomping industrial, snarling detuned saw, dark iron plate */
        { 45, aeolian,  82, 0.40f, &glead_inst, &gpad_inst, &struck_inst, NULL, &ikit_inst,
          GLEAD_SAW,   2400, 0.65f, 3.8f, 0.70f, 0.36f,
          { 0, 5, 6, 3, 4 }, 5, 2, 0.28f, MODAL_PLATE, 0,
          1200, 0.12f, 0.20f, 0.78f, "B..tS..bB.g.S.t.", "t.TS", 125, 0.60f,
          "B.tTS.bTB.gtS.TT", "tTSS", "x.Xxx.Xxx.Xxx.Xx", 0.26f, 0.14f, 1 },
        /* abyss: crushing half-time industrial, metallic FM clang lead, iron bell */
        { 40, phrygian, 68, 0.24f, &glead_inst, &gpad_inst, &struck_inst, NULL, &ikit_inst,
          GLEAD_CLANG, 2600, 1.15f, 4.2f, 0.85f, 0.34f,
          { 0, 1, 0, 6, 4 }, 5, 4, 0.30f, MODAL_BELL,  0,
          850,  0.13f, 0.21f, 0.82f, "B.....b.S...b.t.", "..tT", 105, 0.64f,
          "B..tS.b.Bb.tS.Tt", "tTTS", "x.X.x.X.x.X.x.X.", 0.25f, 0.10f, 1 },
        /* depths: doom-industrial march, sub-heavy fuzz growl, iron gong/plate */
        { 36, locrian,  58, 0.14f, &glead_inst, &gpad_inst, &struck_inst, NULL, &ikit_inst,
          GLEAD_DOOM,  1600, 1.80f, 4.8f, 0.80f, 0.34f,
          { 0, 1, 4, 6 },    4, 4, 0.35f, MODAL_PLATE, 0,
          600,  0.14f, 0.22f, 0.85f, "B..b....S...B...", "..TS",  85, 0.66f,
          "Bb..S.t.Bb.tS.T.", "ttTS", "..X.x.X...X.x.X.", 0.24f, 0.00f, 1 },
        /* title: brooding industrial pulse, dark sub-pedal, metallic ticks, iron plate */
        { 38, phrygian, 78, 0.12f, &glead_inst, &gpad_inst, &struck_inst, NULL, &ikit_inst,
          GLEAD_CLANG, 2200, 0.90f, 3.6f, 0.75f, 0.32f,
          { 0, 1, 6, 4 },    4, 4, 0.22f, MODAL_PLATE, 0,
          750,  0.05f, 0.13f, 0.80f, "B.....g.b...S.g.", "..tS", 115, 0.58f,
          NULL, NULL, "x.x.X.x.x.x.X.x.", 0.22f, 0.55f, 1 },
    },
};

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

static unsigned long rng = 0x9E3779B9UL;
static int    mood = -1, pending = -1;
static int    style, pending_style;
static float  gain, gain_target;
static long   step_frames, step_pos;
static int    step, bar;
static dsp_reverb reverb;

/* the fight music (see Fight music) */
static int    fight_target;             /* the game says there's a fight */
static int    fight_live;               /* the fight parts are playing */
static int    fight_bars;               /* bars since they started */
static float  heat;                     /* 0..1, follows fight_live slowly */
static float  beat_pump;                /* 1 on each beat, the pad ducks under it */
static int    glitch_bars;              /* bars left of a glitch, 0 = none */
static float  glitch_k;                 /* its intensity */
static int    glitch_fresh;             /* it started on this beat */
static bend_params glitch_p;            /* what it's playing */

static const music_instrument *const instruments[] = {
    &pad_inst, &struck_inst, &bowl_inst, &drone_inst, &drum_inst, &shaker_inst,
    &gpad_inst, &glead_inst, &ikit_inst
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
/* Instrument: pad, drone and bass                                     */
/* ------------------------------------------------------------------ */

/*
 * A note's kind says which:
 *   PAD_CHORD  a chord note: two detuned saws, driven into a soft
 *              saturation for grit, through a resonant lowpass that
 *              breathes on a slow LFO.  It comes in after `delay`
 *              seconds over `decay` seconds, so a chord can be strummed.
 *   PAD_BASS   a plain sine.
 *   PAD_DRONE  the mood's pedal: the same saws, darker and with more
 *              drive and resonance, under a filter that sweeps very
 *              slowly on its own.  Playing the drone again at the pitch
 *              it already holds keeps it going, so it carries straight
 *              through chord changes.
 * Notes swell in and, once released, fade out under the next chord.
 */

enum { PAD_CHORD, PAD_BASS, PAD_DRONE };

#define PAD_SLOTS 14            /* two chords (4 + bass) and two drones while crossfading */

typedef struct {
    float freq, ph1, ph2, env, target, level, rise;
    float s1l, s2l, s1r, s2r;   /* filter state */
    long  wait;                 /* frames until it comes in */
    int   kind;
} pad_slot;

static pad_slot pads[PAD_SLOTS];
static float    pad_lfo, drone_lfo, pad_cut = 1000;
static float    pad_heat, pad_duck;     /* the fight: drive and pump */

static void
pad_reset(void)
{
    memset(pads, 0, sizeof pads);
}

static void
pad_play(const music_note *n)
{
    int i, pick = -1;
    float attack = n->decay > 0 ? n->decay : 1.2f;

    if (n->kind == PAD_DRONE)           /* already holding this pedal? keep it */
        for (i = 0; i < PAD_SLOTS; i++)
            if (pads[i].kind == PAD_DRONE && pads[i].env > 1e-4f
                && fabsf(pads[i].freq - n->freq) < 0.01f) {
                pads[i].target = 1;
                return;
            }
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
    memset(&pads[pick], 0, sizeof pads[pick]);
    pads[pick].freq = n->freq;
    pads[pick].level = n->amp;
    pads[pick].target = 1;
    pads[pick].kind = n->kind;
    pads[pick].rise = 3.0f / (RATE * attack);
    pads[pick].wait = (long)(n->delay * RATE);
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
    else if (ctl == MCTL_HEAT)
        pad_heat = value;
}

/* the step of a band-limited saw at a wrap (polyBLEP) */
static float
blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1;
    }
    if (t > 1 - dt) {
        t = (t - 1) / dt;
        return t * t + t + t + 1;
    }
    return 0;
}

/* soft saturation, tanh-like and cheap */
static float
grit(float x)
{
    if (x > 3)
        return 1;
    if (x < -3)
        return -1;
    return x * (27 + x * x) / (27 + 9 * x * x);
}

/* resonant 2-pole lowpass (trapezoidal state variable), coefficients */
typedef struct { float a1, a2, a3, k; } svf_coef;

static svf_coef
svf_set(float hz, float q)
{
    svf_coef c;
    float g = (float)tan(PI_F * (hz < RATE * 0.45f ? hz : RATE * 0.45f) / RATE);

    c.k = 1 / q;
    c.a1 = 1 / (1 + g * (g + c.k));
    c.a2 = g * c.a1;
    c.a3 = g * c.a2;
    return c;
}

static float
svf_lp(const svf_coef *c, float *s1, float *s2, float x)
{
    float v3 = x - *s2;
    float v1 = c->a1 * *s1 + c->a2 * v3;
    float v2 = *s2 + c->a2 * *s1 + c->a3 * v3;

    *s1 = 2 * v1 - *s1 + 1e-20f;
    *s2 = 2 * v2 - *s2 + 1e-20f;
    return v2;
}

/*
 * In a fight the pad runs hotter: more drive, a brighter and more
 * resonant filter, a little louder, and it ducks under every beat and
 * swells back (a pump), so it pushes with the drums.
 */
static void
pad_render(float *out, float *wet, int frames)
{
    static float pump_dec;
    float h = pad_heat, chord_drive = 1.8f + 1.6f * h, drone_drive = 2.6f + 1.0f * h;
    svf_coef chord, drone;
    int i, k;

    if (pump_dec == 0)
        pump_dec = (float)exp(-1.0 / (0.16 * RATE));
    for (i = 0; i < frames; i++) {
        float dl = 0, dr = 0, dwet = 0, g;

        pad_lfo += 0.07f / RATE;
        if (pad_lfo >= 1)
            pad_lfo -= 1;
        drone_lfo += 0.023f / RATE;
        if (drone_lfo >= 1)
            drone_lfo -= 1;
        if ((i & 15) == 0) {                    /* filters move slowly */
            chord = svf_set(pad_cut * 0.75f * (1 + 0.9f * h)
                            * (0.8f + 0.2f * (float)sin(2 * PI_F * pad_lfo)), 1.1f + 0.5f * h);
            drone = svf_set(pad_cut * 0.45f * (1 + 0.6f * h)
                            * (0.6f + 0.4f * (float)sin(2 * PI_F * drone_lfo)), 1.8f + 0.4f * h);
        }
        for (k = 0; k < PAD_SLOTS; k++) {
            pad_slot *p = &pads[k];
            const svf_coef *c;
            float a, b, dt, drive, l, r;
            if (p->env < 1e-5f && p->target == 0)
                continue;
            if (p->wait > 0) {
                p->wait--;
                continue;
            }
            p->env += (p->target - p->env) * (p->target > p->env ? p->rise : 3.0f / (RATE * 1.2f));
            if (p->kind == PAD_BASS) {
                p->ph1 += p->freq / RATE;
                if (p->ph1 >= 1)
                    p->ph1 -= 1;
                a = (float)sin(2 * PI_F * p->ph1) * p->env * p->level;
                dl += a;
                dr += a;
                continue;
            }
            dt = p->freq / RATE;
            p->ph1 += dt * 1.004f;
            p->ph2 += dt * 0.996f;
            if (p->ph1 >= 1)
                p->ph1 -= 1;
            if (p->ph2 >= 1)
                p->ph2 -= 1;
            a = 2 * p->ph1 - 1 - blep(p->ph1, dt * 1.004f);
            b = 2 * p->ph2 - 1 - blep(p->ph2, dt * 0.996f);
            if (p->kind == PAD_DRONE) {
                c = &drone;
                drive = drone_drive;
            } else {
                c = &chord;
                drive = chord_drive;
            }
            l = grit(drive * (0.7f * a + 0.3f * b)) * 0.6f;
            r = grit(drive * (0.3f * a + 0.7f * b)) * 0.6f;
            l = svf_lp(c, &p->s1l, &p->s2l, l) * p->env * p->level;
            r = svf_lp(c, &p->s1r, &p->s2r, r) * p->env * p->level;
            dl += l;
            dr += r;
            dwet += (l + r) * (p->kind == PAD_DRONE ? 0.12f : 0.2f);
        }
        pad_duck += (beat_pump - pad_duck) * 0.005f;    /* a few ms down */
        beat_pump *= pump_dec;
        g = (1 + 0.15f * h) * (1 - 0.5f * h * pad_duck);
        out[i * 2] += dl * g;
        out[i * 2 + 1] += dr * g;
        wet[i] += dwet * g;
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
/* Instrument: hand drum                                               */
/* ------------------------------------------------------------------ */

/*
 * A skin drum played by hand, built for the purpose rather than on
 * modal.c, because a hand stroke needs two things a fixed resonator
 * can't do: the skin starts sharp and sags as the hit stretches it, and
 * the hand itself makes a short fleshy noise.
 *
 * A voice is the drum head's first six modes (circular membrane ratios)
 * plus the body's low air resonance, each a decaying sine, all bent down
 * together from a little sharp; and a burst of filtered noise for the
 * hand.  The three strokes weigh these differently:
 *   bass   palm in the middle: mostly body, a soft thump of hand
 *   tone   fingers at the edge: the head rings open, its own pitch
 *   slap   fingers snap the edge: upper modes and a bright crack, short
 *   ghost  a hand resting on the head: barely a tap
 * Voices of its own, so it never takes one from the melody.  Mostly dry:
 * a drum in a long reverb turns to mud.
 */

enum { STROKE_BASS, STROKE_TONE, STROKE_SLAP, STROKE_GHOST };

#define DRUMS      8
#define DRUM_MODES 6                    /* + the body = 7 partials */
#define DRUM_GAIN  1.10f
#define DRUM_WET   0.30f
#define DRUM_SWING 0.12f                /* late off-beats, of a sixteenth */
#define SINE_N     2048

static const float drum_ratio[DRUM_MODES] = {
    1.000f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f
};
#define BODY_RATIO 0.40f                /* the shell's air, under the head */

typedef struct {
    float body, body_s;                 /* body level and ring, s */
    float modes[DRUM_MODES], modes_s;   /* head levels; the first mode's ring, s */
    float bend, bend_s;                 /* starts this much sharp; settles in s */
    float noise, noise_hz, noise_q, noise_s;    /* the hand */
    float level;
} stroke_info;

static const stroke_info strokes[4] = {
    /* bass */  { 1.00f, 0.45f, { 0.30f, 0.10f, 0.06f, 0.03f, 0.02f, 0.01f }, 0.10f,
                  0.30f, 0.035f, 0.30f,  450, 0.7f, 0.010f, 1.30f },
    /* tone */  { 0.12f, 0.15f, { 1.00f, 0.55f, 0.35f, 0.28f, 0.15f, 0.10f }, 0.45f,
                  0.08f, 0.025f, 0.15f, 1200, 0.8f, 0.005f, 0.85f },
    /* slap */  { 0.04f, 0.08f, { 0.35f, 0.45f, 0.55f, 0.50f, 0.45f, 0.40f }, 0.07f,
                  0.05f, 0.015f, 0.90f, 3200, 0.9f, 0.012f, 0.85f },
    /* ghost */ { 0.05f, 0.05f, { 0.50f, 0.25f, 0.12f, 0.08f, 0.05f, 0.03f }, 0.035f,
                  0.03f, 0.010f, 0.25f,  900, 0.8f, 0.004f, 0.35f },
};

typedef struct {
    int   busy;
    long  wait;                         /* frames until it sounds */
    float amp, gain_l, gain_r;
    float ph[DRUM_MODES + 1], inc[DRUM_MODES + 1];      /* phase in table steps */
    float env[DRUM_MODES + 1], dec[DRUM_MODES + 1];
    float bend, bend_dec;
    float n_env, n_dec, n_atk, n_level;
    dsp_biquad n_filter;
    unsigned long n_seed;
    long  age;
} drum_voice;

static drum_voice drum[DRUMS];
static float sine_tab[SINE_N + 1];

static void
drum_reset(void)
{
    int i;

    memset(drum, 0, sizeof drum);
    for (i = 0; i <= SINE_N; i++)
        sine_tab[i] = (float)sin(2 * PI_F * i / SINE_N);
}

static void
drum_play(const music_note *n)
{
    const stroke_info *st = &strokes[n->kind & 3];
    drum_voice *v = &drum[0];
    int i;

    for (i = 1; i < DRUMS; i++)         /* a free voice, else the oldest */
        if (!drum[i].busy ? v->busy || drum[i].age > v->age : v->busy && drum[i].age > v->age)
            v = &drum[i];
    memset(v, 0, sizeof *v);
    for (i = 0; i <= DRUM_MODES; i++) {
        float hz = n->freq * (i < DRUM_MODES ? drum_ratio[i] : BODY_RATIO);
        float ring = i < DRUM_MODES ? st->modes_s / (float)pow(drum_ratio[i], 1.3f) : st->body_s;
        if (hz > RATE * 0.45f)
            continue;
        v->inc[i] = hz * SINE_N / RATE;
        v->env[i] = i < DRUM_MODES ? st->modes[i] : st->body;
        v->dec[i] = (float)exp(-6.9078 / (ring * RATE));
        v->ph[i] = 0.25f * SINE_N * (i & 1);    /* mixed phases: no spike */
    }
    v->bend = st->bend;
    v->bend_dec = (float)exp(-1.0 / (st->bend_s * RATE));
    v->n_env = 1;
    v->n_dec = (float)exp(-1.0 / (st->noise_s * RATE));
    v->n_level = st->noise;
    v->n_seed = 0x2545F491UL ^ (unsigned long)(n->freq * 977) ^ xrand();
    dsp_biquad_set(&v->n_filter, DSP_BANDPASS, st->noise_hz, st->noise_q, 0, RATE);
    v->amp = n->amp * st->level;
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);
    v->wait = (long)(n->delay * RATE);
    v->busy = 1;
}

static void
drum_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < DRUMS; k++) {
        drum_voice *v = &drum[k];
        if (!v->busy)
            continue;
        v->age += frames;
        for (i = 0; i < frames; i++) {
            float y = 0, bend, x;
            int j;
            if (v->wait > 0) {
                v->wait--;
                continue;
            }
            bend = 1 + v->bend;
            v->bend *= v->bend_dec;
            for (j = 0; j <= DRUM_MODES; j++) {
                float ph = v->ph[j], f;
                int t;
                if (v->env[j] < 1e-5f)
                    continue;
                t = (int)ph;
                f = ph - t;
                y += (sine_tab[t] + (sine_tab[t + 1] - sine_tab[t]) * f) * v->env[j];
                ph += v->inc[j] * bend;
                v->ph[j] = ph >= SINE_N ? ph - SINE_N : ph;
                v->env[j] *= v->dec[j];
            }
            /* the hand: noise, a 1 ms rise, then a quick fall */
            v->n_seed = v->n_seed * 1664525UL + 1013904223UL;
            x = ((float)((v->n_seed >> 9) & 0x7FFF) / 16384.0f - 1) * v->n_env * v->n_atk;
            v->n_atk += (1 - v->n_atk) * 0.0227f;
            v->n_env *= v->n_dec;
            y += dsp_biquad_tick(&v->n_filter, x) * v->n_level;
            y *= v->amp * DRUM_GAIN;
            out[i * 2] += y * v->gain_l;
            out[i * 2 + 1] += y * v->gain_r;
            wet[i] += y * DRUM_WET;
        }
        if (v->wait <= 0) {                 /* rung out? */
            float e = v->n_env;
            int j;
            for (j = 0; j <= DRUM_MODES; j++)
                e += v->env[j];
            if (e < 1e-4f)
                v->busy = 0;
        }
    }
}

static music_instrument drum_inst = {
    drum_reset, drum_play, struck_release, struck_control, drum_render
};

/* ------------------------------------------------------------------ */
/* Instrument: shaker                                                  */
/* ------------------------------------------------------------------ */

/*
 * Seeds in a gourd: a burst of noise, high-passed and then band-passed
 * around 6-7 kHz, that swells in over a few ms (the seeds fall together)
 * and dies over `decay`.  It plays only in a fight.  Off to the right,
 * a little reverb.
 */

#define SHAKERS     6
#define SHAKER_GAIN 0.9f
#define SHAKER_WET  0.15f

typedef struct {
    int   busy, kind;
    long  wait;
    float env, dec, atk, rise, amp, gain_l, gain_r;
    float m_ph1, m_ph2;                 /* metallic ring-mod oscillators (gritty) */
    unsigned long seed;
    dsp_biquad hp, bp;
} shaker_voice;

static shaker_voice shakers[SHAKERS];

static void
shaker_reset(void)
{
    memset(shakers, 0, sizeof shakers);
}

static void
shaker_play(const music_note *n)
{
    shaker_voice *v = &shakers[0];
    int i;

    for (i = 1; i < SHAKERS; i++)       /* a free voice, else the quietest */
        if (!shakers[i].busy ? v->busy : v->busy && shakers[i].env < v->env)
            v = &shakers[i];
    memset(v, 0, sizeof *v);
    v->busy = 1;
    v->kind = n->kind;
    v->wait = (long)(n->delay * RATE);
    v->env = 1;
    v->dec = (float)exp(-6.9078 / (n->decay * RATE));
    v->rise = 1 - (float)exp(-1.0 / (n->hard * RATE));
    v->amp = n->amp;
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);
    v->seed = 0x9E3779B9UL ^ xrand();
    if (n->kind) {                      /* gritty metallic hat */
        v->m_ph1 = frand();
        v->m_ph2 = frand();
        dsp_biquad_set(&v->hp, DSP_HIGHPASS, 4200, 0.8f, 0, RATE);
        dsp_biquad_set(&v->bp, DSP_BANDPASS, n->freq * 1.25f, 1.4f, 0, RATE);
    } else {
        dsp_biquad_set(&v->hp, DSP_HIGHPASS, 2500, 0.7f, 0, RATE);
        dsp_biquad_set(&v->bp, DSP_BANDPASS, n->freq, 1.1f, 0, RATE);
    }
}

static void
shaker_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < SHAKERS; k++) {
        shaker_voice *v = &shakers[k];
        if (!v->busy)
            continue;
        for (i = 0; i < frames; i++) {
            float x, y;
            if (v->wait > 0) {
                v->wait--;
                continue;
            }
            v->seed = v->seed * 1664525UL + 1013904223UL;
            x = (float)((v->seed >> 9) & 0x7FFF) / 16384.0f - 1;
            if (v->kind) {              /* metallic ring-mod crunch */
                float m1, m2;
                v->m_ph1 += 3187.0f / RATE;
                v->m_ph2 += 4871.0f / RATE;
                if (v->m_ph1 >= 1) v->m_ph1 -= 1;
                if (v->m_ph2 >= 1) v->m_ph2 -= 1;
                m1 = v->m_ph1 < 0.5f ? 1.0f : -1.0f;
                m2 = v->m_ph2 < 0.5f ? 1.0f : -1.0f;
                x = 0.65f * x + 0.35f * x * m1 * m2;
            }
            v->atk += (1 - v->atk) * v->rise;
            v->env *= v->dec;
            y = dsp_biquad_tick(&v->bp, dsp_biquad_tick(&v->hp, x))
                * v->atk * v->env * v->amp * SHAKER_GAIN;
            if (v->kind)
                y = grit(y * 2.4f) * 0.55f;
            out[i * 2] += y * v->gain_l;
            out[i * 2 + 1] += y * v->gain_r;
            wet[i] += y * SHAKER_WET;
        }
        if (v->wait <= 0 && v->env < 1e-4f)
            v->busy = 0;
    }
}

static music_instrument shaker_inst = {
    shaker_reset, shaker_play, struck_release, struck_control, shaker_render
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

/* ------------------------------------------------------------------ */
/* Instrument: gritty harmony (Reese bass, driven pad, furnace drone)  */
/* ------------------------------------------------------------------ */

/*
 * The gritty soundtrack's harmonic bed.  Uses the same PAD_CHORD,
 * PAD_BASS and PAD_DRONE kinds as pad_inst, but voiced for raw weight:
 *   PAD_BASS   a growling Reese bass (widely detuned saws + sub sine,
 *              asymmetric overdrive into a resonant lowpass);
 *   PAD_CHORD  heavily driven detuned saw + square blend, darker and
 *              more resonant, pumping hard under the kick in a fight;
 *   PAD_DRONE  a churning low furnace pedal with heavy saturation and
 *              a slow resonant sweep.
 */

#define GPAD_SLOTS 14

typedef struct {
    float freq, ph1, ph2, ph3, env, target, level, rise;
    float s1l, s2l, s1r, s2r;
    long  wait;
    int   kind;
} gpad_slot;

static gpad_slot gpads[GPAD_SLOTS];
static float     gpad_lfo, gdrone_lfo, gpad_cut = 1000;
static float     gpad_heat, gpad_duck, gpad_pump;

static void
gpad_reset(void)
{
    memset(gpads, 0, sizeof gpads);
    gpad_duck = gpad_pump = 0;
}

static void
gpad_play(const music_note *n)
{
    int i, pick = -1;
    float attack = n->decay > 0 ? n->decay : 0.45f;

    if (n->kind == PAD_DRONE)
        for (i = 0; i < GPAD_SLOTS; i++)
            if (gpads[i].kind == PAD_DRONE && gpads[i].env > 1e-4f
                && fabsf(gpads[i].freq - n->freq) < 0.01f) {
                gpads[i].target = 1;
                return;
            }
    for (i = 0; i < GPAD_SLOTS; i++)
        if (gpads[i].env < 1e-4f && gpads[i].target == 0) {
            pick = i;
            break;
        }
    if (pick < 0) {
        float least = 2;
        for (i = 0; i < GPAD_SLOTS; i++)
            if (gpads[i].target == 0 && gpads[i].env < least) {
                least = gpads[i].env;
                pick = i;
            }
        if (pick < 0)
            return;
    }
    memset(&gpads[pick], 0, sizeof gpads[pick]);
    gpads[pick].freq = n->freq;
    gpads[pick].level = n->amp;
    gpads[pick].target = 1;
    gpads[pick].kind = n->kind;
    gpads[pick].rise = 3.0f / (RATE * attack);
    gpads[pick].wait = (long)(n->delay * RATE);
    gpads[pick].ph1 = frand();
    gpads[pick].ph2 = frand();
    gpads[pick].ph3 = frand();
}

static void
gpad_release(void)
{
    int i;

    for (i = 0; i < GPAD_SLOTS; i++)
        gpads[i].target = 0;
}

static void
gpad_control(int ctl, float value)
{
    if (ctl == MCTL_CUTOFF)
        gpad_cut = value;
    else if (ctl == MCTL_HEAT)
        gpad_heat = value;
}

static void
gpad_render(float *out, float *wet, int frames)
{
    static float pump_dec;
    float h = gpad_heat;
    float chord_drive = 3.2f + 2.2f * h;
    float drone_drive = 4.2f + 1.6f * h;
    float bass_drive  = 2.6f + 1.4f * h;
    svf_coef chord, drone, bass;
    int i, k, any = 0;

    for (k = 0; k < GPAD_SLOTS; k++)
        if (gpads[k].env >= 1e-5f || gpads[k].target != 0) {
            any = 1;
            break;
        }
    if (!any) {
        gpad_pump = 0;
        return;
    }
    if (pump_dec == 0)
        pump_dec = (float)exp(-1.0 / (0.14 * RATE));
    for (i = 0; i < frames; i++) {
        float dl = 0, dr = 0, dwet = 0, g;

        gpad_lfo += 0.11f / RATE;
        if (gpad_lfo >= 1) gpad_lfo -= 1;
        gdrone_lfo += 0.031f / RATE;
        if (gdrone_lfo >= 1) gdrone_lfo -= 1;
        if ((i & 15) == 0) {
            chord = svf_set(gpad_cut * 0.72f * (1 + 1.1f * h)
                            * (0.78f + 0.22f * (float)sin(2 * PI_F * gpad_lfo)), 1.5f + 0.8f * h);
            drone = svf_set(gpad_cut * 0.40f * (1 + 0.8f * h)
                            * (0.55f + 0.45f * (float)sin(2 * PI_F * gdrone_lfo)), 2.2f + 0.6f * h);
            bass  = svf_set((240.0f + gpad_cut * 0.18f) * (1 + 0.9f * h), 1.3f + 0.5f * h);
        }
        for (k = 0; k < GPAD_SLOTS; k++) {
            gpad_slot *p = &gpads[k];
            const svf_coef *c;
            float a, b, sq, dt, drive, l, r;
            if (p->env < 1e-5f && p->target == 0)
                continue;
            if (p->wait > 0) {
                p->wait--;
                continue;
            }
            p->env += (p->target - p->env)
                      * (p->target > p->env ? p->rise : 3.0f / (RATE * 0.75f));
            dt = p->freq / RATE;
            if (p->kind == PAD_BASS) {
                /* Reese bass: widely detuned saws + sub sine, asymmetric drive */
                p->ph1 += dt * 1.0085f;
                p->ph2 += dt * 0.9915f;
                p->ph3 += dt;
                if (p->ph1 >= 1) p->ph1 -= 1;
                if (p->ph2 >= 1) p->ph2 -= 1;
                if (p->ph3 >= 1) p->ph3 -= 1;
                a = 2 * p->ph1 - 1 - blep(p->ph1, dt * 1.0085f);
                b = 2 * p->ph2 - 1 - blep(p->ph2, dt * 0.9915f);
                sq = (float)sin(2 * PI_F * p->ph3);
                l = grit(bass_drive * (0.45f * a + 0.25f * b + 0.55f * sq) + 0.12f) - 0.10f;
                r = grit(bass_drive * (0.25f * a + 0.45f * b + 0.55f * sq) + 0.12f) - 0.10f;
                l = svf_lp(&bass, &p->s1l, &p->s2l, l) * p->env * p->level * 0.75f;
                r = svf_lp(&bass, &p->s1r, &p->s2r, r) * p->env * p->level * 0.75f;
                dl += l;
                dr += r;
                continue;
            }
            p->ph1 += dt * 1.0065f;
            p->ph2 += dt * 0.9935f;
            p->ph3 += dt * 0.5f;        /* sub-octave square grit */
            if (p->ph1 >= 1) p->ph1 -= 1;
            if (p->ph2 >= 1) p->ph2 -= 1;
            if (p->ph3 >= 1) p->ph3 -= 1;
            a = 2 * p->ph1 - 1 - blep(p->ph1, dt * 1.0065f);
            b = 2 * p->ph2 - 1 - blep(p->ph2, dt * 0.9935f);
            sq = (p->ph3 < 0.5f ? 1.0f : -1.0f)
                 + blep(p->ph3, dt * 0.5f)
                 - blep(p->ph3 >= 0.5f ? p->ph3 - 0.5f : p->ph3 + 0.5f, dt * 0.5f);
            if (p->kind == PAD_DRONE) {
                c = &drone;
                drive = drone_drive;
            } else {
                c = &chord;
                drive = chord_drive;
            }
            l = grit(drive * (0.62f * a + 0.26f * b + 0.22f * sq) + 0.15f) * 0.55f;
            r = grit(drive * (0.26f * a + 0.62f * b + 0.22f * sq) + 0.15f) * 0.55f;
            l = svf_lp(c, &p->s1l, &p->s2l, l) * p->env * p->level;
            r = svf_lp(c, &p->s1r, &p->s2r, r) * p->env * p->level;
            dl += l;
            dr += r;
            dwet += (l + r) * (p->kind == PAD_DRONE ? 0.09f : 0.15f);
        }
        gpad_duck += (gpad_pump - gpad_duck) * 0.008f;
        gpad_pump *= pump_dec;
        g = (1 + 0.18f * h) * (1 - 0.62f * h * gpad_duck);
        out[i * 2] += dl * g;
        out[i * 2 + 1] += dr * g;
        wet[i] += dwet * g;
    }
}

static music_instrument gpad_inst = {
    gpad_reset, gpad_play, gpad_release, gpad_control, gpad_render
};

/* ------------------------------------------------------------------ */
/* Instrument: gritty synth lead (acid, detuned saw, FM clang, doom)   */
/* ------------------------------------------------------------------ */

/*
 * Snarling melodic synth for the gritty soundtrack:
 *   GLEAD_ACID   saw + sub-square into a snappy resonant SVF + overdrive
 *   GLEAD_SAW    widely detuned dual saw + asymmetric fuzz
 *   GLEAD_CLANG  inharmonic 2-op FM metallic clang + resonant bite
 *   GLEAD_DOOM   heavy sub-saw + octave-down square, dark fuzz growl
 */

#define GLEAD_VOICES 6

typedef struct {
    int   busy, kind;
    float freq, ph1, ph2, ph3;
    float amp, env, dec, fenv, fdec;
    float fpeak, fbase, drive, res;
    float s1, s2;
    float gain_l, gain_r;
    long  age;
} glead_voice;

static glead_voice glead[GLEAD_VOICES];
static float       glead_heat;

static void
glead_reset(void)
{
    memset(glead, 0, sizeof glead);
    glead_heat = 0;
}

static void
glead_play(const music_note *n)
{
    glead_voice *v = NULL;
    int i;
    float decay = n->decay > 0.08f ? n->decay : 0.4f;

    for (i = 0; i < GLEAD_VOICES; i++)
        if (!glead[i].busy) {
            v = &glead[i];
            break;
        }
    if (v == NULL) {
        v = &glead[0];
        for (i = 1; i < GLEAD_VOICES; i++)
            if (glead[i].age > v->age)
                v = &glead[i];
    }
    memset(v, 0, sizeof *v);
    v->busy = 1;
    v->kind = n->kind;
    v->freq = n->freq;
    v->amp = n->amp;
    v->env = 1.0f;
    v->dec = (float)exp(-6.9078 / (decay * RATE));
    v->fenv = 1.0f;
    v->fdec = (float)exp(-6.9078 / ((decay * 0.42f + 0.06f) * RATE));
    v->fpeak = n->hard > 400 ? n->hard : 2400;
    v->fbase = n->kind == GLEAD_DOOM ? 180.0f : n->kind == GLEAD_CLANG ? 420.0f : 300.0f;
    v->drive = n->tone > 0.5f ? n->tone : 3.2f;
    v->res = 1.2f + n->bright * 2.2f;
    v->ph1 = frand();
    v->ph2 = frand();
    v->ph3 = frand();
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);
    v->age = 0;
}

static void
glead_control(int ctl, float value)
{
    if (ctl == MCTL_HEAT)
        glead_heat = value;
}

static void
glead_render(float *out, float *wet, int frames)
{
    int i, k;
    float h = glead_heat;

    for (k = 0; k < GLEAD_VOICES; k++) {
        glead_voice *v = &glead[k];
        svf_coef c;
        float dt;
        if (!v->busy)
            continue;
        dt = v->freq / RATE;
        for (i = 0; i < frames; i++) {
            float x, a, b, sq, cut, drv;
            if ((i & 15) == 0) {
                cut = v->fbase + (v->fpeak * (0.75f + 0.55f * v->amp) * (1 + 0.45f * h)) * v->fenv;
                if (cut > RATE * 0.40f)
                    cut = RATE * 0.40f;
                c = svf_set(cut, v->res + 0.6f * h);
            }
            if (v->kind == GLEAD_CLANG) {
                /* 2-op inharmonic FM metallic clang */
                float mod;
                v->ph1 += dt;
                v->ph2 += dt * 2.756f;
                if (v->ph1 >= 1) v->ph1 -= 1;
                if (v->ph2 >= 1) v->ph2 -= 1;
                mod = (float)sin(2 * PI_F * v->ph2) * (1.8f + 3.0f * v->fenv);
                x = (float)sin(2 * PI_F * v->ph1 + mod);
                a = 2 * v->ph1 - 1 - blep(v->ph1, dt);
                x = 0.72f * x + 0.28f * a;
            } else if (v->kind == GLEAD_SAW) {
                v->ph1 += dt * 1.008f;
                v->ph2 += dt * 0.992f;
                if (v->ph1 >= 1) v->ph1 -= 1;
                if (v->ph2 >= 1) v->ph2 -= 1;
                a = 2 * v->ph1 - 1 - blep(v->ph1, dt * 1.008f);
                b = 2 * v->ph2 - 1 - blep(v->ph2, dt * 0.992f);
                x = 0.55f * a + 0.55f * b;
            } else if (v->kind == GLEAD_DOOM) {
                v->ph1 += dt * 0.503f;
                v->ph2 += dt * 0.497f;
                v->ph3 += dt * 0.25f;
                if (v->ph1 >= 1) v->ph1 -= 1;
                if (v->ph2 >= 1) v->ph2 -= 1;
                if (v->ph3 >= 1) v->ph3 -= 1;
                a = 2 * v->ph1 - 1 - blep(v->ph1, dt * 0.503f);
                b = 2 * v->ph2 - 1 - blep(v->ph2, dt * 0.497f);
                sq = v->ph3 < 0.5f ? 1.0f : -1.0f;
                x = 0.45f * a + 0.45f * b + 0.35f * sq;
            } else {                    /* GLEAD_ACID */
                v->ph1 += dt;
                v->ph2 += dt * 0.5f;
                if (v->ph1 >= 1) v->ph1 -= 1;
                if (v->ph2 >= 1) v->ph2 -= 1;
                a = 2 * v->ph1 - 1 - blep(v->ph1, dt);
                sq = (v->ph2 < 0.5f ? 1.0f : -1.0f)
                     + blep(v->ph2, dt * 0.5f)
                     - blep(v->ph2 >= 0.5f ? v->ph2 - 0.5f : v->ph2 + 0.5f, dt * 0.5f);
                x = 0.68f * a + 0.38f * sq;
            }
            drv = v->drive * (0.8f + 0.5f * v->amp + 0.35f * h);
            x = svf_lp(&c, &v->s1, &v->s2, x);
            x = (grit(drv * x + 0.14f) - 0.12f) * v->env * v->amp * 0.42f;
            v->env *= v->dec;
            v->fenv *= v->fdec;
            out[i * 2] += x * v->gain_l;
            out[i * 2 + 1] += x * v->gain_r;
            wet[i] += x * 0.45f;
            v->age++;
        }
        if (v->env < 1e-4f)
            v->busy = 0;
    }
}

static music_instrument glead_inst = {
    glead_reset, glead_play, struck_release, glead_control, glead_render
};

/* ------------------------------------------------------------------ */
/* Instrument: industrial percussion kit                               */
/* ------------------------------------------------------------------ */

/*
 * Gritty counterpart to the hand drum, reading the same stroke letters:
 *   B/b  overdriven sub-punch industrial kick (steep pitch drop + click)
 *   S/s  crunchy metallic industrial snare (snappy body + driven noise)
 *   T/t  iron anvil / pipe clang (inharmonic metallic partials + grit)
 *   g    tight metallic rim tick / closed hat
 */

#define IKIT_VOICES 8
#define IKIT_GAIN   0.95f

typedef struct {
    int   busy, kind;
    long  wait, age;
    float amp, gain_l, gain_r, wet;
    float ph[4], inc[4], env[4], dec[4];
    float bend, bend_dec;
    float n_env, n_dec, n_level;
    float drive;
    dsp_biquad n_filter;
    unsigned long n_seed;
} ikit_voice;

static ikit_voice ikit[IKIT_VOICES];

static void
ikit_reset(void)
{
    memset(ikit, 0, sizeof ikit);
}

static void
ikit_play(const music_note *n)
{
    static const float clang_r[4] = { 1.000f, 1.471f, 2.089f, 2.863f };
    ikit_voice *v = &ikit[0];
    int i, kind = n->kind & 3;

    for (i = 1; i < IKIT_VOICES; i++)
        if (!ikit[i].busy ? v->busy || ikit[i].age > v->age : v->busy && ikit[i].age > v->age)
            v = &ikit[i];
    memset(v, 0, sizeof *v);
    v->busy = 1;
    v->kind = kind;
    v->wait = (long)(n->delay * RATE);
    v->n_seed = 0x517CC1B7UL ^ (unsigned long)(n->freq * 613) ^ xrand();
    v->gain_l = (float)sqrt(0.5f - n->pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + n->pan * 0.5f);

    if (kind == STROKE_BASS) {
        /* punchy overdriven industrial kick */
        float f0 = n->freq * 0.45f;
        if (f0 < 44.0f) f0 = 44.0f;
        if (f0 > 68.0f) f0 = 68.0f;
        v->inc[0] = f0 * SINE_N / RATE;
        v->env[0] = 1.0f;
        v->dec[0] = (float)exp(-6.9078 / (0.28f * RATE));
        v->inc[1] = (f0 * 2.0f) * SINE_N / RATE;
        v->env[1] = 0.25f;
        v->dec[1] = (float)exp(-6.9078 / (0.09f * RATE));
        v->bend = 3.2f;
        v->bend_dec = (float)exp(-1.0 / (0.022f * RATE));
        v->n_env = 1.0f;
        v->n_dec = (float)exp(-1.0 / (0.005f * RATE));
        v->n_level = 0.45f;
        dsp_biquad_set(&v->n_filter, DSP_BANDPASS, 1800, 0.9f, 0, RATE);
        v->drive = 2.6f;
        v->amp = n->amp * 1.15f;
        v->wet = 0.08f;
    } else if (kind == STROKE_SLAP) {
        /* crunchy industrial snare */
        v->inc[0] = (n->freq * 1.45f) * SINE_N / RATE;
        v->env[0] = 0.70f;
        v->dec[0] = (float)exp(-6.9078 / (0.11f * RATE));
        v->inc[1] = (n->freq * 2.73f) * SINE_N / RATE;
        v->env[1] = 0.30f;
        v->dec[1] = (float)exp(-6.9078 / (0.08f * RATE));
        v->bend = 0.65f;
        v->bend_dec = (float)exp(-1.0 / (0.015f * RATE));
        v->n_env = 1.0f;
        v->n_dec = (float)exp(-6.9078 / (0.16f * RATE));
        v->n_level = 1.25f;
        dsp_biquad_set(&v->n_filter, DSP_BANDPASS, 2200, 0.75f, 0, RATE);
        v->drive = 3.4f;
        v->amp = n->amp * 0.90f;
        v->wet = 0.28f;
    } else if (kind == STROKE_TONE) {
        /* iron anvil / pipe clang */
        for (i = 0; i < 4; i++) {
            float hz = n->freq * 2.2f * clang_r[i];
            if (hz > RATE * 0.44f) continue;
            v->inc[i] = hz * SINE_N / RATE;
            v->env[i] = 0.55f / (1 + 0.35f * i);
            v->dec[i] = (float)exp(-6.9078 / ((0.26f / (1 + 0.4f * i)) * RATE));
            v->ph[i] = 0.25f * SINE_N * (i & 1);
        }
        v->bend = 0.08f;
        v->bend_dec = (float)exp(-1.0 / (0.018f * RATE));
        v->n_env = 1.0f;
        v->n_dec = (float)exp(-6.9078 / (0.035f * RATE));
        v->n_level = 0.55f;
        dsp_biquad_set(&v->n_filter, DSP_BANDPASS, 3600, 1.4f, 0, RATE);
        v->drive = 2.4f;
        v->amp = n->amp * 0.72f;
        v->wet = 0.25f;
    } else {
        /* tight metallic rim tick / closed hat */
        v->inc[0] = 3917.0f * SINE_N / RATE;
        v->env[0] = 0.22f;
        v->dec[0] = (float)exp(-6.9078 / (0.035f * RATE));
        v->inc[1] = 5641.0f * SINE_N / RATE;
        v->env[1] = 0.18f;
        v->dec[1] = (float)exp(-6.9078 / (0.028f * RATE));
        v->n_env = 1.0f;
        v->n_dec = (float)exp(-6.9078 / (0.042f * RATE));
        v->n_level = 0.90f;
        dsp_biquad_set(&v->n_filter, DSP_HIGHPASS, 5200, 0.8f, 0, RATE);
        v->drive = 2.0f;
        v->amp = n->amp * 0.42f;
        v->wet = 0.12f;
    }
}

static void
ikit_render(float *out, float *wet, int frames)
{
    int i, k;

    for (k = 0; k < IKIT_VOICES; k++) {
        ikit_voice *v = &ikit[k];
        if (!v->busy)
            continue;
        v->age += frames;
        for (i = 0; i < frames; i++) {
            float y = 0, bend, x;
            int j;
            if (v->wait > 0) {
                v->wait--;
                continue;
            }
            bend = 1 + v->bend;
            v->bend *= v->bend_dec;
            for (j = 0; j < 4; j++) {
                float ph = v->ph[j], f;
                int t;
                if (v->env[j] < 1e-5f)
                    continue;
                t = (int)ph;
                f = ph - t;
                y += (sine_tab[t] + (sine_tab[t + 1] - sine_tab[t]) * f) * v->env[j];
                ph += v->inc[j] * bend;
                while (ph >= SINE_N)
                    ph -= SINE_N;
                v->ph[j] = ph;
                v->env[j] *= v->dec[j];
            }
            v->n_seed = v->n_seed * 1664525UL + 1013904223UL;
            x = ((float)((v->n_seed >> 9) & 0x7FFF) / 16384.0f - 1) * v->n_env;
            v->n_env *= v->n_dec;
            y += dsp_biquad_tick(&v->n_filter, x) * v->n_level;
            y = grit(y * v->drive) * v->amp * IKIT_GAIN * 0.65f;
            out[i * 2] += y * v->gain_l;
            out[i * 2 + 1] += y * v->gain_r;
            wet[i] += y * v->wet;
        }
        if (v->wait <= 0) {
            float e = v->n_env + v->env[0] + v->env[1] + v->env[2] + v->env[3];
            if (e < 1e-4f)
                v->busy = 0;
        }
    }
}

static music_instrument ikit_inst = {
    ikit_reset, ikit_play, struck_release, struck_control, ikit_render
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
pad_note(const mood_info *mi, float freq, float level, int kind, float delay,
         float attack)
{
    music_note n;

    memset(&n, 0, sizeof n);
    n.freq = freq;
    n.amp = level;
    n.kind = kind;
    n.delay = delay;
    n.decay = attack;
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

static motif  bank[MUSIC_STYLES][MOODS][BANK];
static int    form[FORM_MAX], form_var[FORM_MAX], form_n, form_pos;
static motif  phrase;                   /* the phrase being played */
static int    phrase_on, phrase_kind, phrase_step, phrase_anchor, phrase_var;
static int    rest_left;
static int    chord_deg;                /* current chord root, scale degree */
static int    mel_deg = 7;              /* free phrases: where the walk is */

typedef struct { int steps, deg; float amp; } echo_note;
static echo_note echoes[8];

/* chance of adding the 7th to a chord, per mood */
static const float seventh_prob[MOODS] = { 0.25f, 0.35f, 0.25f, 0.10f, 0.20f };
static const float strum_prob[MOODS]   = { 0.45f, 0.40f, 0.35f, 0.30f, 0.00f };
#define DRONE_PEDAL 0.9f            /* the pedal's level, of the pad's */

/* ------------------------------------------------------------------ */
/* Progressions                                                        */
/* ------------------------------------------------------------------ */

/*
 * A mood's chords come from a short progression, the trunk: PROG_LEN
 * chord roots (scale degrees), the first always the home chord.  From it
 * grows a small tree of variations, two under each, each made from the
 * one above by one change:
 *   PV_RETRO    played backwards (after the home chord)
 *   PV_SHIFT    moved up the scale
 *   PV_MIRROR   turned upside down within its range
 *   PV_NUDGE    a chord or two moved a step, a third or a fourth
 *   PV_SHUFFLE  the same chords in a new order
 * A chord the mood doesn't use is moved to the nearest one it does, so
 * every variation keeps the mood's colour, and no chord follows itself.
 *
 * Each time round, the next variation down a path through the tree plays;
 * after the mood's last level it comes back to the trunk, and sometimes
 * takes a new path.  Now and then one chord of the trunk itself changes
 * and the tree grows again from it with the same changes, so the music
 * drifts without losing its shape.  Deeper moods use fewer levels and
 * drift less: they stay closer to one hypnotic progression.
 */

#define PROG_LEN    4
#define PROG_LEVELS 3
#define PROG_NODES  ((2 << PROG_LEVELS) - 1)    /* trunk + 2 + 4 + 8 */

enum { PV_RETRO, PV_SHIFT, PV_MIRROR, PV_NUDGE, PV_SHUFFLE, PV_KINDS };

typedef struct {
    signed char   deg[PROG_LEN];
    unsigned char kind;                 /* PV_*: how it came from its parent */
    unsigned long seed;                 /* and with which dice */
} prog_node;

static prog_node prog[PROG_NODES];      /* [0] the trunk; n's children 2n+1, 2n+2 */
static int       prog_at, prog_pos, prog_level;
static unsigned long prog_path;         /* bit l: which child at level l + 1 */

/* per mood: levels below the trunk it plays; chance, each time it comes
   back to the trunk, of a new path and of the trunk drifting */
static const int   prog_levels[MOODS] = { 3, 2, 2, 1, 2 };
static const float prog_repath[MOODS] = { 0.40f, 0.35f, 0.30f, 0.30f, 0.30f };
static const float prog_drift[MOODS]  = { 0.40f, 0.30f, 0.20f, 0.15f, 0.30f };

/* the tree's own dice, so a node grows the same way again after a drift */
static unsigned long
prog_rand(unsigned long *s)
{
    unsigned long x = *s;

    x ^= (x << 13) & 0xFFFFFFFFUL;
    x ^= x >> 17;
    x ^= (x << 5) & 0xFFFFFFFFUL;
    return *s = x ? x : 1;
}

static int
deg_wrap(int d)
{
    return (d % 7 + 7) % 7;
}

/* steps apart on the circle of 7 degrees */
static int
deg_dist(int a, int b)
{
    int d = deg_wrap(a - b);

    return d < 7 - d ? d : 7 - d;
}

/*
 * The mood's chord nearest d, other than not1 and not2 (-1: none); ties
 * go by the dice.
 */
static int
prog_snap(const mood_info *mi, int d, int not1, int not2, unsigned long *s)
{
    int k, best = -1, bestd = 8, ties = 0;

    d = deg_wrap(d);
    for (k = 0; k < mi->nchords; k++) {
        int c = mi->chords[k], dd = deg_dist(c, d);
        if (c == not1 || c == not2 || c == best)
            continue;
        if (dd < bestd) {
            best = c;
            bestd = dd;
            ties = 1;
        } else if (dd == bestd && prog_rand(s) % (unsigned long)++ties == 0)
            best = c;
    }
    return best >= 0 ? best : d;
}

/* every chord the mood's, none twice running (nor the last on the home chord) */
static void
prog_fix(const mood_info *mi, signed char *deg, unsigned long *s)
{
    int i;

    deg[0] = 0;
    for (i = 1; i < PROG_LEN; i++)
        deg[i] = (signed char)prog_snap(mi, deg[i], deg[i - 1],
                                        i == PROG_LEN - 1 ? 0 : -1, s);
}

/* step sizes for a nudge, in degrees, and how often each is taken */
static const signed char nudge_step[6]   = { 1, -1, 2, -2, 3, -3 };
static const unsigned char nudge_odds[6] = { 3, 3, 2, 2, 4, 4 };

static int
prog_nudge(int d, unsigned long *s)
{
    unsigned long r = prog_rand(s) % 18;
    int k;

    for (k = 0; k < 5 && r >= nudge_odds[k]; k++)
        r -= nudge_odds[k];
    return d + nudge_step[k];
}

static void
prog_grow(const mood_info *mi, prog_node *child, const prog_node *parent)
{
    signed char *d = child->deg;
    unsigned long s = child->seed;
    int i, lo = 7, hi = -1, k, moved = 0;

    memcpy(d, parent->deg, sizeof child->deg);
    switch (child->kind) {
    case PV_RETRO:
        for (i = 1; i < PROG_LEN - i; i++) {
            signed char t = d[i];
            d[i] = d[PROG_LEN - i];
            d[PROG_LEN - i] = t;
        }
        break;
    case PV_SHIFT:
        k = 1 + (int)(prog_rand(&s) % 6);
        for (i = 1; i < PROG_LEN; i++)
            d[i] = (signed char)(d[i] + k);
        break;
    case PV_MIRROR:
        for (i = 1; i < PROG_LEN; i++) {
            lo = d[i] < lo ? d[i] : lo;
            hi = d[i] > hi ? d[i] : hi;
        }
        for (i = 1; i < PROG_LEN; i++)
            d[i] = (signed char)(lo == hi ? 7 - d[i] : lo + hi - d[i]);
        break;
    case PV_NUDGE:
        while (!moved)
            for (i = 1; i < PROG_LEN; i++)
                if (prog_rand(&s) & 1) {
                    d[i] = (signed char)prog_nudge(d[i], &s);
                    moved = 1;
                }
        break;
    default:                            /* PV_SHUFFLE */
        for (i = PROG_LEN - 1; i > 1; i--) {
            signed char t;
            k = 1 + (int)(prog_rand(&s) % (unsigned long)i);
            t = d[i];
            d[i] = d[k];
            d[k] = t;
        }
        break;
    }
    prog_fix(mi, d, &s);
}

/* grow every variation from the trunk; one that comes out the same as its
   parent tries the next kind of change */
static void
prog_grow_all(const mood_info *mi)
{
    int n, t;

    for (n = 1; n < PROG_NODES; n++)
        for (t = 0; t < PV_KINDS; t++) {
            prog_grow(mi, &prog[n], &prog[(n - 1) / 2]);
            if (memcmp(prog[n].deg, prog[(n - 1) / 2].deg, PROG_LEN) != 0)
                break;
            prog[n].kind = (unsigned char)((prog[n].kind + 1) % PV_KINDS);
        }
}

/* a new trunk and tree for the mood, played from its start */
static void
prog_new(const mood_info *mi)
{
    unsigned long s = xrand() | 1;
    int i, n;

    for (i = 1; i < PROG_LEN; i++)
        prog[0].deg[i] = (signed char)mi->chords[xrand() % (unsigned long)mi->nchords];
    prog_fix(mi, prog[0].deg, &s);
    for (n = 1; n < PROG_NODES; n++) {
        prog[n].kind = (unsigned char)(xrand() % PV_KINDS);
        prog[n].seed = xrand() | 1;
    }
    prog_grow_all(mi);
    prog_path = xrand();
    prog_at = prog_pos = prog_level = 0;
}

/* the next chord root, as a scale degree */
static int
prog_next(const mood_info *mi)
{
    int m = (int)(mi - moods[style]), l, i;

    if (prog_pos == PROG_LEN) {
        prog_pos = 0;
        if (++prog_level > prog_levels[m]) {    /* back to the trunk */
            prog_level = 0;
            if (frand() < prog_repath[m])
                prog_path = xrand();
            if (frand() < prog_drift[m]) {
                unsigned long s = xrand() | 1;
                i = 1 + (int)(xrand() % (PROG_LEN - 1));
                prog[0].deg[i] = (signed char)prog_nudge(prog[0].deg[i], &s);
                prog_fix(mi, prog[0].deg, &s);
                prog_grow_all(mi);
            }
        }
        for (prog_at = 0, l = 0; l < prog_level; l++)
            prog_at = 2 * prog_at + 1 + (int)((prog_path >> l) & 1);
    }
    return prog[prog_at].deg[prog_pos++];
}

static void
new_chord(const mood_info *mi, int fresh)
{
    int m = (int)(mi - moods[style]), deg, k, notes;
    float level;

    if (fresh)                          /* a new mood: a new progression */
        prog_new(mi);
    deg = prog_next(mi);
    chord_deg = deg;
    mi->harmony->release();
    if (mi->pad_level <= 0 && mi->bass_level <= 0)
        goto bowls;                     /* the title: no pads */
    notes = frand() < seventh_prob[m] ? 4 : 3;
    level = notes == 4 ? mi->pad_level * 0.8f : mi->pad_level;
    if (style == MUSIC_STYLE_GRITTY) {
        /* punchier, darker voicings: tighter entry and power-chord anchor */
        for (k = 0; k < notes; k++)
            pad_note(mi, midi_hz(degree_note(mi, deg + 2 * k, 1)), level, PAD_CHORD,
                     0.04f * k, 0.25f + 0.35f * frand());
        pad_note(mi, midi_hz(degree_note(mi, deg, 0)), mi->bass_level, PAD_BASS, 0, 0.20f);
        pad_note(mi, midi_hz(mi->root), mi->pad_level * DRONE_PEDAL, PAD_DRONE, 0, 1.8f);
        pad_note(mi, midi_hz(mi->root) * 1.4983f, mi->pad_level * DRONE_PEDAL * 0.65f,
                 PAD_DRONE, 0, 1.8f);
    } else {
        /*
         * Some chords are strummed: the notes roll in one after another, up
         * or down, each quick to speak.  The rest swell in, but every note on
         * a swell of its own length, so they never move as one block.
         */
        if (frand() < strum_prob[m]) {
            float gap = 0.18f + 0.17f * frand();    /* s between strings */
            int down = xrand() & 1;
            for (k = 0; k < notes; k++)
                pad_note(mi, midi_hz(degree_note(mi, deg + 2 * k, 1)), level, PAD_CHORD,
                         gap * (down ? notes - 1 - k : k) * (0.8f + 0.4f * frand()),
                         0.12f + 0.15f * frand());
        } else
            for (k = 0; k < notes; k++)
                pad_note(mi, midi_hz(degree_note(mi, deg + 2 * k, 1)), level, PAD_CHORD,
                         0.15f * frand(), 0.9f + 0.9f * frand());
        pad_note(mi, midi_hz(degree_note(mi, deg, 0)), mi->bass_level, PAD_BASS, 0, 1.2f);
        /* the pedal: the mood's root and its fifth, low, held through every chord */
        pad_note(mi, midi_hz(mi->root), mi->pad_level * DRONE_PEDAL, PAD_DRONE, 0, 3.0f);
        pad_note(mi, midi_hz(mi->root) * 1.4983f, mi->pad_level * DRONE_PEDAL * 0.6f,
                 PAD_DRONE, 0, 3.0f);
    }
bowls:
    if (mi->drone != NULL) {            /* a bowl sings the root */
        music_note n;
        memset(&n, 0, sizeof n);
        n.freq = midi_hz(degree_note(mi, deg, 1));
        n.amp = 1;
        n.kind = mi->drone_kind;
        mi->drone->play(&n);
    }
    /* and a struck bowl (or iron plate/bell in gritty mode) rings the change in */
    if (style == MUSIC_STYLE_GRITTY)
        strike_on(mi->bells, mi->bell_kind, midi_hz(degree_note(mi, deg, 0)),
                  0.38f, 4800, 3.6f, 0.35f, 0.65f, (frand() - 0.5f) * 0.7f);
    else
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
gen_motif(const mood_info *mi, motif *m, int gritty)
{
    int n, i, j, shape, d;

    if (gritty) {
        /* punchier, syncopated, angular riff motifs for the gritty soundtrack */
        m->len = mi->density > 0.25f && frand() < 0.7f ? 8 : 16;
        n = 3 + (int)(mi->density * 5 * (m->len / 8)) + (int)(xrand() % 2);
        if (n > 8)
            n = 8;
        m->at[0] = 0;
        for (i = 1; i < n; ) {
            int s = 1 + (int)(xrand() % (unsigned long)(m->len - 1));
            if ((s & 1) && frand() < 0.25f)     /* keep syncopated offbeats */
                continue;
            for (j = 0; j < i && m->at[j] != s; j++)
                ;
            if (j == i)
                m->at[i++] = (signed char) s;
        }
        for (i = 1; i < n; i++)
            for (j = i; j > 0 && m->at[j - 1] > m->at[j]; j--) {
                signed char t = m->at[j]; m->at[j] = m->at[j - 1]; m->at[j - 1] = t;
            }
        /* contour: pedal riff, descending dread, angular stab, or phrygian grind */
        shape = (int)(xrand() % 4);
        m->deg[0] = (signed char)(shape == 0 ? 0 : 2 * (int)(xrand() % 3));
        for (i = 1; i < n; i++) {
            if (shape == 0) {                   /* pedal riff */
                static const signed char jumps[] = { 1, 3, 4, -1, 5, 2, -2 };
                d = (i & 1) ? jumps[xrand() % 7] : 0;
            } else if (shape == 1) {            /* descending dread */
                float r = frand();
                int dir = frand() < 0.22f ? 1 : -1;
                d = m->deg[i - 1] + dir * (r < 0.45f ? 1 : r < 0.80f ? 2 : 3);
            } else if (shape == 2) {            /* angular stab */
                float r = frand();
                int dir = (i & 1) ? 1 : -1;
                d = m->deg[i - 1] + dir * (r < 0.35f ? 1 : r < 0.70f ? 2 : 4);
            } else {                            /* tight dark grind */
                static const signed char grind[] = { 0, 1, 0, -1, 1, 3, 0, -2 };
                d = grind[(i + (int)(xrand() % 3)) & 7];
            }
            m->deg[i] = (signed char)(d < -6 ? -6 : d > 7 ? 7 : d);
        }
        /* land on root, 5th or b2/b6 tension */
        d = m->deg[n - 1];
        if (((d % 7) + 7) % 7 != 0 && ((d % 7) + 7) % 7 != 4 && ((d % 7) + 7) % 7 != 1)
            m->deg[n - 1] = 0;
        for (i = 0; i < n; i++)
            m->acc[i] = (unsigned char)(m->at[i] % 4 == 0
                                        || (i > 0 && m->at[i] - m->at[i - 1] >= 3));
        m->n = n;
        return;
    }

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
    static const char *const gforms[] = {
        "AAaB", "AaAB", "ABaB", "AAbI", "AaaB", "FAaB", "AaBa", "ABbI",
    };
    const char *f = style == MUSIC_STYLE_GRITTY
        ? (first ? "AaBa" : gforms[xrand() % (sizeof gforms / sizeof gforms[0])])
        : (first ? "IAaBa" : forms[xrand() % (sizeof forms / sizeof forms[0])]);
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
        mutate_motif(&bank[style][mood][xrand() % BANK]);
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
        vary(&bank[style][mi - moods[style]][phrase_kind], phrase_var, &phrase);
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
    } else if (phrase_kind == P_INTERLUDE) {   /* arpeggiate or dark ostinato */
        int every = mi->density > 0.25f ? 2 : 4;
        if (phrase_step % every == 0) {
            if (style == MUSIC_STYLE_GRITTY) {
                static const int garp[] = { 0, 0, 4, 1, 0, 0, 3, 6 };
                strike(mi, mi->kind,
                       midi_hz(degree_note(mi, chord_deg + garp[(phrase_step / every) % 8], 1)),
                       mi->mel_level * 0.55f, mi->hard * 0.75f, mi->decay * 0.75f,
                       mi->tone, mi->bright, (frand() - 0.5f) * 0.6f);
            } else
                strike(mi, mi->kind,
                       midi_hz(degree_note(mi, chord_deg + arp[(phrase_step / every) % 8], 1)),
                       mi->mel_level * 0.35f, mi->hard * 0.6f, mi->decay, mi->tone,
                       mi->bright * 0.8f, (frand() - 0.5f) * 0.8f);
        }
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
        rest_left = (int)((1 - mi->density) * (style == MUSIC_STYLE_GRITTY && fight_live ? 4 : 8))
                    + (int)(xrand() % 4);
    }
}

/* bars per chord: in a fight they change twice as often */
static int
chord_bars(const mood_info *mi)
{
    return fight_live ? (mi->bars_per_chord + 1) / 2 : mi->bars_per_chord;
}

/* a stroke on the mood's percussion: 'B' 'T' 'S' (soft in lower case) or 'g' */
static void
drum_hit(const mood_info *mi, char c, int pos, float delay)
{
    music_note n;
    float vel;

    memset(&n, 0, sizeof n);
    switch (c) {
    case 'B': case 'b': n.kind = STROKE_BASS;  break;
    case 'T': case 't': n.kind = STROKE_TONE;  break;
    case 'S': case 's': n.kind = STROKE_SLAP;  break;
    default:            n.kind = STROKE_GHOST; break;
    }
    vel = c == 'g' ? 1.0f : c >= 'a' ? 0.55f : pos % 4 == 0 ? 1.0f : 0.85f;
    n.amp = mi->drum_level * vel * (0.88f + 0.24f * frand()) * (1 + 0.4f * heat);
    n.freq = mi->drum_hz * (0.985f + 0.03f * frand());
    n.pan = (pos & 1 ? 0.12f : -0.18f) + 0.06f * (frand() - 0.5f);    /* two hands */
    n.delay = delay;
    mi->perc->play(&n);
}

/*
 * The drum's part for this eighth: two sixteenths of the mood's pattern,
 * the second one a touch late (swing), each a few ms off the grid as a
 * hand would be.  Now and then a slap gets a flam (a grace note first).
 */
static void
drum_step(const mood_info *mi)
{
    static int fill;
    float sixteenth = step_frames * 0.5f / RATE;
    float swing = style == MUSIC_STYLE_GRITTY ? 0.04f : DRUM_SWING;
    const char *bar_part = fight_live ? mi->fight_drums : mi->drums;
    const char *fill_part = fight_live ? mi->fight_fill : mi->drum_fill;
    int half;

    if (bar_part == NULL)
        return;
    if (step == 0)
        fill = fill_part != NULL && (bar + 1) % chord_bars(mi) == 0
               && frand() < (fight_live ? 0.85f : 0.5f);
    for (half = 0; half < 2; half++) {
        int pos = step * 2 + half;
        char c = fill && fill_part != NULL && pos >= 12 ? fill_part[pos - 12] : bar_part[pos];
        float jitter = style == MUSIC_STYLE_GRITTY ? 0.001f + 0.002f * frand()
                                                   : 0.002f + 0.006f * frand();
        float delay = jitter + half * sixteenth * (1 + swing);
        if (c == '.' || (c == 'g' && frand() >= (fight_live ? 0.8f : 0.5f)))
            continue;
        if (c == 'S' && frand() < (fight_live ? 0.3f : 0.2f)) {
            drum_hit(mi, 'g', pos, delay);
            delay += 0.022f;
        }
        drum_hit(mi, c, pos, delay);
    }
}

/* the shaker/hat's part for this eighth, as loud as the fight has got */
static void
shaker_step(const mood_info *mi)
{
    float sixteenth = step_frames * 0.5f / RATE;
    float swing = style == MUSIC_STYLE_GRITTY ? 0.04f : DRUM_SWING;
    float level = heat > mi->shaker_rest ? heat : mi->shaker_rest;
    int half;

    if (mi->shaker == NULL || level < 0.02f)
        return;
    for (half = 0; half < 2; half++) {
        int pos = step * 2 + half;
        char c = mi->shaker[pos];
        music_note n;
        if (c == '.')
            continue;
        memset(&n, 0, sizeof n);
        n.kind = mi->shaker_kind;
        n.amp = mi->shaker_level * level * (c == 'X' ? 1.0f : 0.5f) * (0.85f + 0.3f * frand());
        n.freq = 6500 * (0.92f + 0.16f * frand());
        n.hard = mi->shaker_kind ? 0.0012f : (c == 'X' ? 0.009f : 0.005f);
        n.decay = mi->shaker_kind ? (c == 'X' ? 0.085f : 0.038f)
                                  : (c == 'X' ? 0.11f : 0.06f);
        n.pan = 0.35f + 0.1f * (frand() - 0.5f);
        n.delay = 0.001f + 0.004f * frand() + half * sixteenth * (1 + swing);
        shaker_inst.play(&n);
    }
}

/*
 * Fight music.  The game says when there's a fight (music_set_fight).
 * The fight parts come in on the next beat, with a hit to mark it: the
 * drum's busier bar, louder, with more ghosts, flams and fills, chords
 * changing twice as often, and `heat` rising over a second or so, which
 * brings in the shaker and drives and pumps the pad.  When the fight is
 * over they leave on a bar line (after two bars at least, so a single
 * blow doesn't flicker it), and the heat dies away over several seconds.
 */
static void
fight_step(const mood_info *mi)
{
    if (fight_target && !fight_live && (step & 1) == 0) {
        fight_live = 1;
        fight_bars = 0;
        drum_hit(mi, 'B', step * 2, 0.002f);
        drum_hit(mi, 'S', step * 2, 0.004f);
    } else if (!fight_target && fight_live && step == 0 && fight_bars >= 2)
        fight_live = 0;
    if (step == 0 && fight_live)
        fight_bars++;
    if ((step & 1) == 0) {
        beat_pump = 1;
        gpad_pump = 1;
    }
}

/*
 * Glitches.  For a bar or two the bender (bender.c) takes over the music:
 * it stutters the last beat in slices, plays them out of order, at odd
 * rates or backwards, and grinds them through a corruption that changes
 * as it goes: on each beat the effect may swap for another, or drop out
 * and leave the bare stutter.  The dice are rolled from `intensity`: near
 * 0 a light stutter, near 1 the lot.  The title mood rolls one now and
 * then on its own.
 */
#define TITLE_GLITCH_PROB 0.20f         /* per bar, when none is going */
#define GLITCH_FX_SWAP    0.55f         /* per beat, the effect is rerolled */
#define GLITCH_FX_NONE    0.25f         /* a reroll leaves it out */

/* roll the corruption: an effect and how hard it works, or none */
static void
glitch_fx(void)
{
    static const int fxs[] = { BEND_FX_DECIMATE, BEND_FX_DESTROY, BEND_FX_FILTER };

    glitch_p.fx = frand() < GLITCH_FX_NONE ? BEND_FX_NONE : fxs[xrand() % 3];
    glitch_p.corrupt = 0.2f + 0.7f * glitch_k * frand();
}

static void
glitch_start(float intensity, int bars)
{
    float k = intensity < 0 ? 0 : intensity > 1 ? 1 : intensity;

    memset(&glitch_p, 0, sizeof glitch_p);
    glitch_k = k;
    glitch_p.mix = 0.55f + 0.45f * k;
    glitch_p.beats = frand() < 0.3f ? 2 : 1;
    glitch_p.repeats = (int)(frand() * (1 + k * 3.9f));
    glitch_p.bend = k * (0.3f + 0.7f * frand());
    glitch_p.brk = k * frand();
    glitch_p.freeze = frand() < 0.3f * k;
    glitch_fx();
    if (glitch_p.fx == BEND_FX_NONE)        /* it opens with something */
        glitch_p.fx = BEND_FX_DECIMATE + (int)(xrand() % 3);
    bender_set(&glitch_p);
    glitch_bars = bars < 1 ? 1 : bars;
    glitch_fresh = 1;
}

/* on a beat, in a glitch: maybe swap the effect */
static void
glitch_beat(void)
{
    if (glitch_bars > 0 && !glitch_fresh && frand() < GLITCH_FX_SWAP) {
        glitch_fx();
        bender_set(&glitch_p);
    }
    glitch_fresh = 0;
}

static void
glitch_stop(void)
{
    bend_params p;

    memset(&p, 0, sizeof p);            /* mix 0: the music as it is */
    p.beats = 1;
    bender_set(&p);
    glitch_bars = 0;
}

/* at a bar line: end a glitch that's run its course, or start one */
static void
glitch_bar(void)
{
    if (glitch_bars > 0 && --glitch_bars == 0)
        glitch_stop();
    else if (glitch_bars == 0) {
        if (mood == MUSIC_TITLE) {
            float p = style == MUSIC_STYLE_GRITTY ? 0.25f : TITLE_GLITCH_PROB;
            if (frand() < p)
                glitch_start(0.35f + 0.65f * frand(), frand() < 0.7f ? 1 : 2);
        } else if (style == MUSIC_STYLE_GRITTY) {
            /* occasional subtle corrosion in deep zones or fights */
            float p = fight_live ? 0.08f : mood == 2 ? 0.06f : mood == 3 ? 0.09f : 0.0f;
            if (p > 0 && frand() < p)
                glitch_start(0.25f + 0.35f * frand(), 1);
        }
    }
}

static void
on_step(void)
{
    const mood_info *mi;

    if (step == 0) {                        /* bar line */
        if (pending != mood || pending_style != style) {
            int k;
            mood = pending;
            style = pending_style;
            if (glitch_bars > 0)
                glitch_stop();              /* a new mood/style starts clean */
            for (k = 0; k < N_INSTRUMENTS; k++)
                instruments[k]->release();  /* let old pads/bowls/drones fade */
            if (mood < 0) {
                gain_target = 0;
                return;
            }
            mi = &moods[style][mood];
            gain_target = 1;
            bar = 0;
            mel_deg = 7;
            phrase_on = 0;
            rest_left = 0;
            memset(echoes, 0, sizeof echoes);
            new_form(1);
            step_frames = (long)(RATE * 60 / mi->bpm / 2);
            new_chord(mi, 1);
        } else if (mood >= 0 && bar % chord_bars(&moods[style][mood]) == 0)
            new_chord(&moods[style][mood], 0);
        if (mood >= 0)
            glitch_bar();
        if (mood >= 0 && frand() < moods[style][mood].bell_prob) {
            mi = &moods[style][mood];
            if (style == MUSIC_STYLE_GRITTY)
                strike_on(mi->bells, mi->bell_kind,
                          midi_hz(degree_note(mi, chord_deg + (xrand() & 1 ? 4 : 1), 0)),
                          0.30f, 4200, 2.8f, 0.4f, 0.6f, (frand() - 0.5f));
            else
                strike_on(mi->bells, mi->bell_kind,
                          midi_hz(degree_note(mi, chord_deg + (xrand() & 1 ? 4 : 2), 1)),
                          0.32f, 2000, 3.5f, 0.5f, 0.5f, (frand() - 0.5f));
        }
    }
    if ((step & 1) == 0) {
        glitch_beat();
        bender_beat();                      /* the bender's clock */
    }
    if (mood >= 0) {
        mi = &moods[style][mood];
        fight_step(mi);
        drum_step(mi);
        shaker_step(mi);
        melody_step(mi);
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
    style = pending_style = MUSIC_STYLE_ORIGINAL;
    gain = gain_target = 0;
    step = bar = 0;
    step_pos = 0;
    step_frames = (long)(RATE / 2);
    {
        int s, m, k;
        for (s = 0; s < MUSIC_STYLES; s++)
            for (m = 0; m < MOODS; m++)     /* each style & mood's themes for this game */
                for (k = 0; k < BANK; k++)
                    gen_motif(&moods[s][m], &bank[s][m][k], s == MUSIC_STYLE_GRITTY);
    }
    phrase_on = 0;
    form_n = form_pos = 0;
    rest_left = 0;
    fight_target = fight_live = fight_bars = 0;
    heat = beat_pump = gpad_pump = 0;
    memset(echoes, 0, sizeof echoes);
    glitch_bars = glitch_fresh = 0;
    bender_reset(seed);
    {
        int k;
        for (k = 0; k < N_INSTRUMENTS; k++)
            instruments[k]->reset();
    }
    dsp_reverb_init(&reverb, moods[0][0].reverb_fb, 0.3f);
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
    pending = m < -1 ? -1 : m >= MOODS ? MOODS - 1 : m;
}

void
music_set_style(int s)
{
    pending_style = s < 0 ? 0 : s >= MUSIC_STYLES ? MUSIC_STYLES - 1 : s;
}

void
music_set_fight(int on)
{
    fight_target = on != 0;
}

void
music_glitch(float intensity, int bars)
{
    if (mood >= 0 || pending >= 0)
        glitch_start(intensity, bars);
}

/* sub-block size: notes still start on the exact frame of their step */
#define BLOCK 256

void
music_render(float *dry, float *send, int frames)
{
    const mood_info *mi = &moods[style][mood >= 0 ? mood : pending >= 0 ? pending : 0];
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
            mi = &moods[style][mood >= 0 ? mood : pending >= 0 ? pending : 0];
        }
        n = frames - pos;
        if (n > step_pos)
            n = (int)step_pos;
        if (n > BLOCK)
            n = BLOCK;
        memset(out, 0, (size_t)n * 2 * sizeof(float));
        memset(wet, 0, (size_t)n * sizeof(float));
        /* the heat: up over about 1.2 s, down over about 8 */
        if (fight_live && mood >= 0)
            heat = heat + n / (RATE * 1.2f) > 1 ? 1 : heat + n / (RATE * 1.2f);
        else
            heat = heat - n / (RATE * 8.0f) < 0 ? 0 : heat - n / (RATE * 8.0f);
        for (k = 0; k < N_INSTRUMENTS; k++) {
            instruments[k]->control(MCTL_CUTOFF, mi->pad_cut);
            instruments[k]->control(MCTL_HEAT, heat);
            instruments[k]->render(out, wet, n);
        }
        reverb.feedback = mi->reverb_fb;
        reverb.damp = style == MUSIC_STYLE_GRITTY ? 0.48f : 0.30f;
        for (i = 0; i < n; i++) {
            float wl, wr, l, r;
            /* overall fade in/out */
            if (gain < gain_target)
                gain = gain + glide > gain_target ? gain_target : gain + glide;
            else if (gain > gain_target)
                gain = gain - glide < gain_target ? gain_target : gain - glide;
            dsp_reverb_tick(&reverb, wet[i] * 0.04f, &wl, &wr);
            l = (out[i * 2] + wl * 1.2f) * gain * 0.5f;
            r = (out[i * 2 + 1] + wr * 1.2f) * gain * 0.5f;
            if (style == MUSIC_STYLE_GRITTY) {  /* subtle dark bus glue */
                l = grit(l * 1.25f) * 0.85f;
                r = grit(r * 1.25f) * 0.85f;
            }
            out[i * 2]     = l;
            out[i * 2 + 1] = r;
        }
        bender_process(out, n);                 /* glitches, if any */
        for (i = 0; i < n * 2; i++)
            dry[pos * 2 + i] += out[i];
        step_pos -= n;
        pos += n;
    }
}
