/*
 * music.c -- procedural background music; see music.h.
 *
 * A slow composer picks chords (a random walk over a short list per mood)
 * and plays them as a soft detuned pad over a sine bass; above that a
 * melody wanders the mode's scale in phrases with rests, landing on chord
 * tones on strong beats, and the odd bell marks a bar.  Melody and bells
 * are struck physical models (modal.c): marimba near the surface, soft
 * bars deeper, glass in the abyss, bells in the depths.  Everything goes
 * through a small Freeverb-style reverb.
 *
 * The four moods follow the ambience tiers:
 *   shallow  D dorian,   76 bpm, marimba, most active
 *   deep     A aeolian,  62 bpm, soft bars
 *   abyss    E phrygian, 52 bpm, glass, long chords
 *   depths   C locrian,  44 bpm, bells, sparse and low
 */
#include <math.h>
#include <string.h>
#include "sound_backend.h"
#include "modal.h"
#include "music.h"

#define RATE   ((float)SND_RATE)
#define PI_F   3.14159265f
#define STEPS_PER_BAR 8                 /* eighth notes in 4/4 */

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
    int         kind;           /* melody instrument (MODAL_*) */
    float       hard, decay, tone, bright;
    float       mel_level;
    int         chords[5];      /* scale degrees of chord roots */
    int         nchords;
    int         bars_per_chord;
    float       bell_prob;      /* per bar */
    int         bell_kind;
    float       pad_cut;        /* Hz */
    float       pad_level, bass_level;
    float       reverb_fb;
} mood_info;

static const mood_info moods[4] = {
    { 50, dorian,   76, 0.50f, MODAL_MARIMBA, 1400, 1.4f, 1.0f, 0.40f, 0.50f,
      { 0, 3, 4, 6, 2 }, 5, 2, 0.10f, MODAL_GLASS, 1400, 0.10f, 0.16f, 0.82f },
    { 45, aeolian,  62, 0.32f, MODAL_BAR,      900, 2.2f, 0.6f, 0.35f, 0.50f,
      { 0, 5, 3, 4, 6 }, 5, 2, 0.15f, MODAL_GLASS, 1000, 0.12f, 0.18f, 0.85f },
    { 40, phrygian, 52, 0.18f, MODAL_GLASS,   2500, 2.5f, 0.5f, 0.50f, 0.40f,
      { 0, 1, 0, 6 },    4, 4, 0.25f, MODAL_BELL,   700, 0.13f, 0.20f, 0.88f },
    { 36, locrian,  44, 0.08f, MODAL_BELL,    1200, 4.0f, 0.6f, 0.50f, 0.45f,
      { 0, 1, 4 },       3, 4, 0.35f, MODAL_PLATE,  450, 0.14f, 0.22f, 0.90f },
};

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

#define PAD_SLOTS 8             /* two chords' worth (3 + bass) while crossfading */
#define STRUCK    6             /* melody + bell voices */

typedef struct {
    float freq, ph1, ph2, env, target, lp_l, lp_r, level;
    int   bass;
} pad_slot;

typedef struct {
    modal_res    m;
    modal_mallet e;
    int          busy;
    float        gain_l, gain_r;
    long         age;
} struck_voice;

static unsigned long rng = 0x9E3779B9UL;
static int    mood = -1, pending = -1;
static float  gain, gain_target;
static long   step_frames, step_pos;
static int    step, bar;
static int    chord_deg;            /* current chord root, scale degree */
static int    mel_deg = 7;          /* melody position, scale degrees above the root */
static int    phrase_left, in_phrase;
static pad_slot     pads[PAD_SLOTS];
static struck_voice struck[STRUCK];
static float  lfo;

/* reverb: 4 combs + 2 allpasses per side (Freeverb tunings) */
static const int comb_len[4] = { 1116, 1188, 1277, 1356 };
static const int ap_len[2]   = { 556, 441 };
#define STEREO_SPREAD 23
static float comb_buf[2][4][1356 + STEREO_SPREAD];
static float ap_buf[2][2][556 + STEREO_SPREAD];
static int   comb_pos[2][4], ap_pos[2][2];
static float comb_filt[2][4];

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
/* Voices                                                              */
/* ------------------------------------------------------------------ */

static void
pad_note(float freq, float level, int bass)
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
    pads[pick].freq = freq;
    pads[pick].level = level;
    pads[pick].target = 1;
    pads[pick].env = 0;
    pads[pick].bass = bass;
    pads[pick].ph1 = frand();
    pads[pick].ph2 = frand();
}

static void
pads_release(void)
{
    int i;

    for (i = 0; i < PAD_SLOTS; i++)
        pads[i].target = 0;
}

static void
strike(int kind, float freq, float amp, float hard, float decay, float tone,
       float bright, float pan)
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
    p.freq = freq;
    p.decay = decay;
    p.tone = tone;
    p.position = 0.15f + 0.2f * frand();
    p.bright = bright;
    p.stretch = 0;
    p.modes = 10;
    modal_setup(&v->m, kind, &p, RATE, 0);
    memset(&v->e, 0, sizeof v->e);
    mallet_strike(&v->e, amp, hard, RATE);
    v->gain_l = (float)sqrt(0.5f - pan * 0.5f);
    v->gain_r = (float)sqrt(0.5f + pan * 0.5f);
    v->busy = 1;
    v->age = 0;
}

/* ------------------------------------------------------------------ */
/* Composer                                                            */
/* ------------------------------------------------------------------ */

static void
new_chord(const mood_info *mi, int force_tonic)
{
    int deg = chord_deg, tries = 0, k;

    if (force_tonic)
        deg = 0;
    else
        while (deg == chord_deg && tries++ < 8)
            deg = mi->chords[xrand() % (unsigned long)mi->nchords];
    chord_deg = deg;
    pads_release();
    for (k = 0; k < 3; k++)
        pad_note(midi_hz(degree_note(mi, deg + 2 * k, 1)), mi->pad_level, 0);
    pad_note(midi_hz(degree_note(mi, deg, 0)), mi->bass_level, 1);
}

static int
is_chord_tone(int deg)
{
    int d = ((deg - chord_deg) % 7 + 7) % 7;
    return d == 0 || d == 2 || d == 4;
}

static void
melody_step(const mood_info *mi)
{
    static const int moves[] = { -2, -1, -1, -1, 1, 1, 1, 2, 3, -3, 0 };
    int strong = step % 4 == 0;
    float p;

    if (phrase_left <= 0) {
        in_phrase = !in_phrase;
        if (in_phrase)
            phrase_left = 8 + (int)(xrand() % 9);
        else
            phrase_left = 4 + (int)(xrand() % 9) + (int)((1 - mi->density) * 8);
    }
    phrase_left--;
    if (!in_phrase)
        return;
    p = mi->density * (strong ? 1.5f : step % 2 == 0 ? 1.0f : 0.5f);
    if (frand() >= p)
        return;
    mel_deg += moves[xrand() % (sizeof moves / sizeof moves[0])];
    if (mel_deg < 4)
        mel_deg = 4 + (4 - mel_deg);
    if (mel_deg > 14)
        mel_deg = 14 - (mel_deg - 14);
    if ((strong || phrase_left == 0) && !is_chord_tone(mel_deg))
        mel_deg += is_chord_tone(mel_deg + 1) ? 1 : -1;
    strike(mi->kind, midi_hz(degree_note(mi, mel_deg, 1)),
           mi->mel_level * (strong ? 1.0f : 0.6f + 0.3f * frand()),
           mi->hard * (0.8f + 0.4f * frand()), mi->decay, mi->tone, mi->bright,
           (frand() - 0.5f) * 0.6f);
}

static void
on_step(void)
{
    const mood_info *mi;

    if (step == 0) {                        /* bar line */
        if (pending != mood) {
            mood = pending;
            if (mood < 0) {
                gain_target = 0;
                pads_release();
                return;
            }
            gain_target = 1;
            bar = 0;
            mel_deg = 7;
            in_phrase = 0;
            phrase_left = STEPS_PER_BAR;    /* listen to the chord first */
            step_frames = (long)(RATE * 60 / moods[mood].bpm / 2);
            new_chord(&moods[mood], 1);
        } else if (mood >= 0 && bar % moods[mood].bars_per_chord == 0)
            new_chord(&moods[mood], 0);
        if (mood >= 0 && frand() < moods[mood].bell_prob) {
            mi = &moods[mood];
            strike(mi->bell_kind,
                   midi_hz(degree_note(mi, chord_deg + (xrand() & 1 ? 4 : 0), 2)),
                   0.25f, 2000, 3.5f, 0.5f, 0.5f, (frand() - 0.5f));
        }
    }
    if (mood >= 0)
        melody_step(&moods[mood]);
}

/* ------------------------------------------------------------------ */
/* Reverb                                                              */
/* ------------------------------------------------------------------ */

static float
reverb_side(int s, float in, float fb)
{
    float out = 0;
    int k;

    for (k = 0; k < 4; k++) {
        int len = comb_len[k] + s * STEREO_SPREAD;
        float *b = comb_buf[s][k];
        float y = b[comb_pos[s][k]];
        comb_filt[s][k] = y * 0.7f + comb_filt[s][k] * 0.3f;
        b[comb_pos[s][k]] = in + comb_filt[s][k] * fb;
        if (++comb_pos[s][k] >= len)
            comb_pos[s][k] = 0;
        out += y;
    }
    for (k = 0; k < 2; k++) {
        int len = ap_len[k] + s * STEREO_SPREAD;
        float *b = ap_buf[s][k];
        float y = b[ap_pos[s][k]];
        b[ap_pos[s][k]] = out + y * 0.5f;
        out = y - out;
        if (++ap_pos[s][k] >= len)
            ap_pos[s][k] = 0;
    }
    return out;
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
    memset(pads, 0, sizeof pads);
    memset(struck, 0, sizeof struck);
    memset(comb_buf, 0, sizeof comb_buf);
    memset(ap_buf, 0, sizeof ap_buf);
    memset(comb_filt, 0, sizeof comb_filt);
    memset(comb_pos, 0, sizeof comb_pos);
    memset(ap_pos, 0, sizeof ap_pos);
}

void
music_set_mood(int m)
{
    pending = m < -1 ? -1 : m > 3 ? 3 : m;
}

void
music_render(long *acc, int frames, int volume)
{
    const mood_info *mi = &moods[mood >= 0 ? mood : pending >= 0 ? pending : 0];
    float cut = 1 - (float)exp(-2 * PI_F * mi->pad_cut / RATE);
    float env_rate = 1.0f / (RATE * 1.2f);     /* pad swell, ~1.2 s */
    float glide = 1.0f / (RATE * 1.5f);        /* overall fade */
    float scale = 32767.0f * 0.5f * (float)volume / 100.0f;
    int i, k;

    if (mood < 0 && pending < 0 && gain <= 0)
        return;                                 /* silent and idle */
    for (i = 0; i < frames; i++) {
        float dl = 0, dr = 0, wet_in, wl, wr, c;

        if (step_pos-- <= 0) {
            step_pos = step_frames;
            on_step();
            if (++step >= STEPS_PER_BAR) {
                step = 0;
                bar++;
            }
        }
        /* overall fade in/out */
        if (gain < gain_target)
            gain = gain + glide > gain_target ? gain_target : gain + glide;
        else if (gain > gain_target)
            gain = gain - glide < gain_target ? gain_target : gain - glide;

        /* pad + bass: two detuned triangles per note, lowpassed */
        lfo += 0.07f / RATE;
        if (lfo >= 1)
            lfo -= 1;
        c = cut * (0.8f + 0.2f * (float)sin(2 * PI_F * lfo));
        for (k = 0; k < PAD_SLOTS; k++) {
            pad_slot *p = &pads[k];
            float a, b;
            if (p->env < 1e-5f && p->target == 0)
                continue;
            p->env += (p->target - p->env) * env_rate * 3;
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
        wet_in = (dl + dr) * 0.3f;

        /* struck voices */
        for (k = 0; k < STRUCK; k++) {
            struck_voice *v = &struck[k];
            float y;
            if (!v->busy)
                continue;
            y = modal_tick(&v->m, mallet_tick(&v->e)) * 0.35f;
            dl += y * v->gain_l;
            dr += y * v->gain_r;
            wet_in += y;
            if ((++v->age & 1023) == 0 && !modal_active(&v->m))
                v->busy = 0;
        }

        wet_in = wet_in * 0.04f + 1e-20f;
        wl = reverb_side(0, wet_in, mi->reverb_fb);
        wr = reverb_side(1, wet_in, mi->reverb_fb);
        dl = (dl + wl * 1.2f) * gain;
        dr = (dr + wr * 1.2f) * gain;
        acc[i * 2]     += (long)(dl * scale);
        acc[i * 2 + 1] += (long)(dr * scale);
    }
}
