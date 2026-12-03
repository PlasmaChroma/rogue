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
#include <stdlib.h>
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

#define PAD_SLOTS 10            /* two chords' worth (up to 4 + bass) while crossfading */
#define STRUCK    8             /* melody, echo, arpeggio and bell voices */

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
    pads_release();
    notes = frand() < seventh_prob[mi - moods] ? 4 : 3;
    level = notes == 4 ? mi->pad_level * 0.8f : mi->pad_level;
    for (k = 0; k < notes; k++)
        pad_note(midi_hz(degree_note(mi, deg + 2 * k, 1)), level, 0);
    pad_note(midi_hz(degree_note(mi, deg, 0)), mi->bass_level, 1);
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
    strike(mi->kind, midi_hz(degree_note(mi, deg, 1)), mi->mel_level * amp,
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
            strike(mi->kind,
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
