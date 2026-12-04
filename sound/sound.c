/*
 * sound.c -- portable half of the Rogue sound system: WAV loading,
 * event -> sample lookup, ambience scheduling, live strikes and settings.
 *
 * Samples are converted at load time to SND_RATE stereo 16-bit.  The
 * mixing itself (voices, buses, room reverb) is in mixer.c; the music
 * in music.c.  Each game event plays on the effects bus, ambience on
 * the ambience bus and the music on its own, and the volume sliders are
 * those buses' gains.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sound.h"
#include "sound_backend.h"
#include "mixer.h"
#include "modal.h"
#include "music.h"

#define MAX_VARIANTS  8
#define MAX_PATH_LEN  512

typedef mix_sample sample;

/* snd_body is passed straight to modal.c: keep the two lists in step */
typedef char body_order_check[(SND_BODY_DRUM == MODAL_MEMBRANE &&
                               SND_BODY_GLASS == MODAL_GLASS &&
                               SND_BODIES == MODAL_KINDS) ? 1 : -1];

/* ---- ambience ---------------------------------------------------- */

#define AMB_TIERS   4
#define AMB_KINDS   6
#define FADE_FRAMES (SND_RATE * 3)          /* 3 s crossfade */

static const char *const bed_names[AMB_TIERS] = {
    "amb_bed_shallow", "amb_bed_deep", "amb_bed_abyss", "amb_bed_depths"
};
static const char *const kind_names[AMB_KINDS] = {
    "amb_drip", "amb_gust", "amb_rumble", "amb_creak", "amb_stone", "amb_eerie"
};

/*
 * How each tier sounds: the one-shot gap range and how likely each kind
 * is.  Upper levels drip; deeper ones gust and rumble; the bottom is
 * sparse, low and unsettling.  echo_pct is how often a sound gets cave
 * reflections, which grows with depth.
 */
typedef struct {
    int min_gap_s, max_gap_s;
    int weight[AMB_KINDS];      /* drip gust rumble creak stone eerie */
    int gain;                   /* 0..256 one-shot level */
    int echo_pct;               /* chance of echoes */
    int lull_pct;               /* chance a gap is a long lull (x2.5) */
} amb_tier;

static const amb_tier tiers[AMB_TIERS] = {
    {  7, 20, { 10, 1, 0, 1, 3, 0 }, 150, 30, 15 },   /* shallow: 1-6   */
    {  8, 22, {  7, 1, 2, 2, 3, 0 }, 170, 45, 15 },   /* deep:    7-13  */
    {  9, 25, {  4, 1, 5, 3, 2, 2 }, 190, 55, 20 },   /* abyss:   14-20 */
    { 10, 28, {  3, 1, 5, 2, 1, 5 }, 200, 65, 25 },   /* depths:  21+   */
};

/*
 * Per-kind variation: pitch range, whether it tends to come in clusters
 * (a few drips from the same spot, a trickle of pebbles), and how far
 * away it can sound (far = quieter, duller, narrower).
 */
typedef struct {
    int pitch_pct;              /* +/- random pitch */
    int cluster_pct;            /* chance of 2-4 repeats */
    int cluster_gap_ms;         /* longest gap inside a cluster */
    int max_dist;               /* 0..100 farthest it can be placed */
} amb_kind;

static const amb_kind kind_info[AMB_KINDS] = {
    { 22, 45, 1400,  55 },      /* drip: near enough to hear the plink */
    { 25,  0,    0,  80 },      /* gust   */
    { 15,  0,    0, 100 },      /* rumble */
    { 20, 20,  900,  90 },      /* creak  */
    { 15, 40,  700, 100 },      /* stone  */
    { 12,  0,    0, 100 },      /* eerie  */
};
static int           amb_last_kind = -1;

typedef struct {
    const sample *smp;
    long   pos;             /* frame position, wraps */
    long   gain;            /* 0..FADE_FRAMES */
    int    dir;             /* +1 fading in, -1 fading out, 0 steady */
} bed;

static sample        beds[AMB_TIERS];
static sample        kinds[AMB_KINDS][MAX_VARIANTS];
static int           nkinds[AMB_KINDS];
static bed           bedslot[2];
static int           amb_tier_now = -1;     /* -1 = off; audio thread reads */
static long          amb_countdown;         /* frames to next one-shot */
static int           amb_volume = 60;       /* 0..100 */
static int           music_volume = 40;     /* 0..100 */
static int           music_depth;           /* SND_DEPTH_xxx */
static int           music_style;           /* SND_STYLE_xxx */
static int           fx_volume = 100;       /* 0..100, event sounds */
static unsigned long amb_rng = 0x6C078965UL;

typedef struct {
    const char *name;
    int   gain;             /* 0..256 mix level for this event */
    int   pitch_jitter;     /* +/- percent of random pitch variation */
    int   min_gap_ms;       /* drop repeats closer together than this */
    int   priority;         /* higher steals voices from lower */
} event_info;

/*
 * How much of each game event goes to the room reverb (0..1).  The room
 * is the space the player stands in (snd_room, see acoustics_locked).
 */
static const float event_send = 0.25f;
/* ambient one-shots: a little, and more the farther away they sound */
#define AMB_SEND_NEAR 0.15f
#define AMB_SEND_FAR  0.45f
/* the looping beds: enough that the room around them follows the player */
#define BED_SEND      0.20f
/* the room's return level */
#define ROOM_LEVEL    1.0f

/* the space the player is in (snd_room) */
static int space_kind = SND_SPACE_ROOM, space_w = 12, space_h = 6;
static void acoustics_locked(float glide_s);

/*
 * Mix levels and behaviour per event.  Combat sounds get pitch jitter so
 * a long fight does not sound like a machine gun; UI-ish sounds don't.
 */
static const event_info events[SND_COUNT] = {
    { "player_hit",   230, 6,  40, 2 },
    { "player_crit",  250, 4,  40, 3 },
    { "player_miss",  170, 8,  40, 1 },
    { "monster_hit",  240, 6,  40, 3 },
    { "monster_miss", 150, 8,  40, 1 },
    { "monster_die",  230, 5,  60, 3 },
    { "throw",        180, 8,  30, 1 },
    { "shoot",        200, 5,  30, 2 },
    { "missile_hit",  220, 7,  40, 2 },
    { "arrow_hit",    220, 3,  40, 2 },
    { "missile_miss", 170, 9,  40, 1 },
    { "pickup",       200, 3,  60, 2 },
    { "gold",         200, 3,  60, 2 },
    { "drop",         180, 4,  60, 1 },
    { "equip",        200, 3, 100, 2 },
    { "unequip",      190, 3, 100, 2 },
    { "quaff",        210, 2, 100, 2 },
    { "read",         200, 2, 100, 2 },
    { "zap",          220, 3, 100, 2 },
    { "eat",          200, 4, 100, 2 },
    { "stairs",       220, 0, 300, 3 },
    { "door",         140, 4, 150, 0 },
    { "secret",       210, 0, 200, 2 },
    { "trap",         240, 2, 150, 3 },
    { "teleport",     230, 0, 200, 3 },
    { "level_up",     240, 0, 500, 4 },
    { "death",        256, 0, 500, 5 },
    { "win",          256, 0, 500, 5 },
};

/* combat sounds are staggered so simultaneous blows stay distinct */
#define COMBAT_GAP_MS        140
#define COMBAT_MAX_DELAY_MS  450
static unsigned long combat_next;           /* earliest start for the next one */

static int
is_combat(snd_event ev)
{
    return ev >= SND_PLAYER_HIT && ev <= SND_MISSILE_MISS;
}

/*
 * The fight music: a combat sound starts it, and it holds while monsters
 * are in sight.  It ends once none are, and none has been in a fight for
 * FIGHT_GRACE turns: one hit by something unseen keeps it a moment.
 */
#define FIGHT_GRACE 3
static long fight_turn, fight_last = -1000;     /* in turns (snd_threat calls) */
static int  fight_on;

/* events that land a blow, and so can carry an armed strike */
static int
is_blow(snd_event ev)
{
    return ev == SND_PLAYER_HIT || ev == SND_PLAYER_CRIT || ev == SND_MONSTER_HIT ||
           ev == SND_MISSILE_HIT || ev == SND_ARROW_HIT;
}

/* a strike waiting for the next blow (snd_arm_strike) */
#define ARM_TIMEOUT_MS 250
#define STRIKE_LAYER   0.6f        /* under the recorded thud, not over it */
static struct {
    int           armed;
    snd_body      body;
    float         freq, decay, hardness, amp;
    unsigned long at;
} pending_strike;

static void strike_locked(snd_body body, float freq, float decay, float hardness,
                          float amp, int pan, long delay);

static sample        variants[SND_COUNT][MAX_VARIANTS];
static int           nvariants[SND_COUNT];
static int           last_variant[SND_COUNT];
static unsigned long last_played[SND_COUNT];
static int           running;
static int           offline;               /* snd_init_offline: no device */
static unsigned long offline_frames;        /* its clock */
static int           enabled = 1;
static int           master = 80;           /* 0..100 */
static unsigned long rng = 0x2545F491UL;

/* offline there is no audio thread to guard against, and the clock is
   the number of frames rendered so far */
static void
lock(void)
{
    if (!offline)
        snd_backend_lock();
}

static void
unlock(void)
{
    if (!offline)
        snd_backend_unlock();
}

static unsigned long
now_ms(void)
{
    return offline ? (unsigned long)((double)offline_frames * 1000.0 / SND_RATE)
                   : snd_backend_millis();
}

static unsigned long
snd_rand(void)
{
    /* xorshift32: private so we never disturb the game's own RNG */
    rng ^= (rng << 13) & 0xFFFFFFFFUL;
    rng ^= rng >> 17;
    rng ^= (rng << 5) & 0xFFFFFFFFUL;
    return rng & 0xFFFFFFFFUL;
}

/* ------------------------------------------------------------------ */
/* WAV loading                                                         */
/* ------------------------------------------------------------------ */

static unsigned long
rd_u32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned
rd_u16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

/* read one channel of one source frame as a float in -1..1 */
static float
src_value(const unsigned char *p, int fmt, int bits)
{
    if (fmt == 3 && bits == 32) {
        float f;
        memcpy(&f, p, sizeof f);
        return f;
    }
    switch (bits) {
    case 8:  return ((int)p[0] - 128) / 128.0f;
    case 16: return (short)rd_u16(p) / 32768.0f;
    case 24: {
        long v = (long)p[0] | ((long)p[1] << 8) | ((long)p[2] << 16);
        if (v & 0x800000L)
            v -= 0x1000000L;
        return v / 8388608.0f;
    }
    case 32: return (float)((double)(long)rd_u32(p) / 2147483648.0);
    }
    return 0.0f;
}

static short
to_s16(float f)
{
    if (f > 1.0f)  f = 1.0f;
    if (f < -1.0f) f = -1.0f;
    return (short)(f * 32767.0f);
}

/*
 * Load a RIFF WAVE file (PCM 8/16/24/32-bit or 32-bit float, any channel
 * count, any rate) and convert it to SND_RATE stereo 16-bit.
 */
static int
load_wav(const char *path, sample *out)
{
    FILE *fp;
    long size;
    unsigned char *buf = NULL, *p, *end, *pcm = NULL;
    unsigned long pcm_len = 0;
    int fmt = 0, chans = 0, bits = 0, align = 0;
    unsigned long rate = 0;
    long src_frames, dst_frames, i;
    short *dst;

    out->data = NULL;
    out->frames = 0;
    if ((fp = fopen(path, "rb")) == NULL)
        return 0;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 44 || size > 16L * 1024 * 1024 ||
        (buf = (unsigned char *)malloc((size_t)size)) == NULL ||
        fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp);
        free(buf);
        return 0;
    }
    fclose(fp);

    if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0)
        goto fail;
    p = buf + 12;
    end = buf + size;
    while (p + 8 <= end) {
        unsigned long len = rd_u32(p + 4);
        unsigned char *body = p + 8;
        if (len > (unsigned long)(end - body))
            len = (unsigned long)(end - body);
        if (memcmp(p, "fmt ", 4) == 0 && len >= 16) {
            fmt   = (int)rd_u16(body);
            chans = (int)rd_u16(body + 2);
            rate  = rd_u32(body + 4);
            align = (int)rd_u16(body + 12);
            bits  = (int)rd_u16(body + 14);
            if (fmt == 0xFFFE && len >= 26)     /* WAVE_FORMAT_EXTENSIBLE */
                fmt = (int)rd_u16(body + 24);
        } else if (memcmp(p, "data", 4) == 0) {
            pcm = body;
            pcm_len = len;
        }
        p = body + len + (len & 1);
    }
    if (pcm == NULL || (fmt != 1 && fmt != 3) || chans < 1 || chans > 8 ||
        rate < 4000 || rate > 192000 || align != chans * (bits / 8) ||
        (bits != 8 && bits != 16 && bits != 24 && bits != 32))
        goto fail;

    src_frames = (long)(pcm_len / (unsigned long)align);
    if (src_frames < 1)
        goto fail;
    dst_frames = (long)((double)src_frames * SND_RATE / rate);
    if (dst_frames < 1)
        dst_frames = 1;
    if ((dst = (short *)malloc((size_t)dst_frames * 2 * sizeof(short))) == NULL)
        goto fail;

    /* linear-interpolating resample; mono duplicated to both sides,
       anything past 2 channels dropped */
    for (i = 0; i < dst_frames; i++) {
        double sp = (double)i * rate / SND_RATE;
        long   s0 = (long)sp;
        long   s1 = s0 + 1 < src_frames ? s0 + 1 : s0;
        float  t  = (float)(sp - s0);
        int    bps = bits / 8, c;
        for (c = 0; c < 2; c++) {
            int sc = c < chans ? c : 0;
            float a = src_value(pcm + s0 * align + sc * bps, fmt, bits);
            float b = src_value(pcm + s1 * align + sc * bps, fmt, bits);
            dst[i * 2 + c] = to_s16(a + (b - a) * t);
        }
    }
    free(buf);
    out->data = dst;
    out->frames = dst_frames;
    return 1;

fail:
    free(buf);
    return 0;
}

/* load <name>.wav and <name>_1.wav .. _8.wav into set[]; returns count */
static int
load_set(const char *dir, const char *name, sample *set)
{
    char path[MAX_PATH_LEN];
    int  n, count = 0;

    sprintf(path, "%.400s/%s.wav", dir, name);
    if (load_wav(path, &set[0]))
        count = 1;
    for (n = 1; n <= MAX_VARIANTS && count < MAX_VARIANTS; n++) {
        sprintf(path, "%.400s/%s_%d.wav", dir, name, n);
        if (load_wav(path, &set[count]))
            count++;
    }
    return count;
}

/* ------------------------------------------------------------------ */
/* Voices                                                              */
/* ------------------------------------------------------------------ */

/*
 * Start a sample on the ambience bus: gain 0..256, pan -100 (left) ..
 * 100 (right), pitch in percent off, lowpass cutoff in Hz.
 * Caller holds the lock.
 */
static void
amb_voice_locked(const sample *smp, int gain, int pan, int pitch_pct,
                 long delay, double lowpass_hz, double dist)
{
    mix_voice_params p;

    p.bus = BUS_AMBIENCE;
    p.gain = gain / 256.0f;
    p.pan = pan / 100.0f;
    p.pitch = 1.0f + pitch_pct / 100.0f;
    p.lowpass_hz = (float)lowpass_hz;
    p.send = AMB_SEND_NEAR + (AMB_SEND_FAR - AMB_SEND_NEAR) * (float)dist;
    p.delay = delay;
    p.priority = 0;
    mix_play_sample(smp, &p);
}

static unsigned long
amb_rand(void)
{
    amb_rng ^= (amb_rng << 13) & 0xFFFFFFFFUL;
    amb_rng ^= amb_rng >> 17;
    amb_rng ^= (amb_rng << 5) & 0xFFFFFFFFUL;
    return amb_rng & 0xFFFFFFFFUL;
}

/* uniform integer in lo..hi inclusive */
static int
amb_range(int lo, int hi)
{
    return hi <= lo ? lo : lo + (int)(amb_rand() % (unsigned long)(hi - lo + 1));
}

static long
amb_next_gap(const amb_tier *t)
{
    long gap = (long)amb_range(t->min_gap_s * 10, t->max_gap_s * 10) * SND_RATE / 10;
    if (amb_range(1, 100) <= t->lull_pct)
        gap = gap * 5 / 2;                  /* a long quiet stretch */
    return gap;
}

static int
amb_pick_kind(const amb_tier *t)
{
    int k, total = 0, roll;

    for (k = 0; k < AMB_KINDS; k++)
        if (nkinds[k])
            total += t->weight[k];
    if (total == 0)
        return -1;
    roll = (int)(amb_rand() % (unsigned long)total);
    for (k = 0; k < AMB_KINDS; k++) {
        if (!nkinds[k])
            continue;
        if ((roll -= t->weight[k]) < 0)
            return k;
    }
    return -1;
}

/*
 * audio thread, lock held: when the countdown runs out, place one
 * ambient sound somewhere in the cave -- with a random distance (far is
 * quieter, duller and narrower), pitch and pan -- plus sometimes a short
 * cluster of repeats and cave echoes.
 */
static void
amb_tick_locked(int frames)
{
    const amb_tier *t;
    const amb_kind *ki;
    const sample *smp;
    int    k, n, gain, pan, cents, var;
    double dist, cutoff;
    long   at;

    if (amb_tier_now < 0)
        return;
    t = &tiers[amb_tier_now];
    if ((amb_countdown -= frames) > 0)
        return;
    amb_countdown = amb_next_gap(t);
    if ((k = amb_pick_kind(t)) < 0)
        return;
    if (k == amb_last_kind)                 /* avoid the same kind twice */
        k = amb_pick_kind(t);
    amb_last_kind = k;
    ki = &kind_info[k];

    /* distance 0..1, biased towards far so most sounds sit back */
    dist = (double)(amb_range(0, ki->max_dist) > amb_range(0, ki->max_dist)
                    ? amb_range(ki->max_dist / 2, ki->max_dist)
                    : amb_range(0, ki->max_dist)) / 100.0;
    cutoff = 12000.0 * pow(0.06, dist);     /* 12 kHz near .. ~700 Hz far */
    gain = (int)(t->gain * (1.0 - 0.65 * dist)) * amb_range(75, 100) / 100;
    pan = (int)(amb_range(-85, 85) * (1.0 - 0.5 * dist));
    cents = amb_range(-ki->pitch_pct, ki->pitch_pct);
    var = (int)(amb_rand() % (unsigned long)nkinds[k]);
    smp = &kinds[k][var];

    amb_voice_locked(smp, gain, pan, cents, 0, cutoff, dist);

    /* a few more from the same spot: drip... drip... drip */
    at = 0;
    if (ki->cluster_pct && amb_range(1, 100) <= ki->cluster_pct)
        for (n = amb_range(1, 3); n > 0; n--) {
            at += (long)amb_range(180, ki->cluster_gap_ms) * SND_RATE / 1000;
            if (amb_range(1, 3) == 1)
                var = (int)(amb_rand() % (unsigned long)nkinds[k]);
            amb_voice_locked(&kinds[k][var], gain * amb_range(55, 100) / 100,
                             pan + amb_range(-10, 10), cents + amb_range(-4, 4),
                             at, cutoff, dist);
        }

    /* cave reflections: later, quieter, darker, from the other side */
    if (amb_range(1, 100) <= t->echo_pct) {
        long base = (long)amb_range(120, 300 + amb_tier_now * 90) * SND_RATE / 1000;
        int  echoes = amb_tier_now >= 2 ? amb_range(1, 2) : 1;
        for (n = 1; n <= echoes; n++)
            amb_voice_locked(smp, gain * (n == 1 ? 35 : 18) / 100, -pan * 7 / 10,
                             cents, base * n, cutoff * (n == 1 ? 0.5 : 0.3), dist);
    }
}

/*
 * The beds come and go rather than play all the time: the wind fades in
 * over about BED_RISE_S, holds for a while, fades out over BED_FALL_S and
 * is gone for a while, then comes back.  One envelope over both slots, so
 * a tier crossfade inside it still works.  A new game starts it rising.
 */
#define BED_RISE_S          8
#define BED_FALL_S          10
#define BED_ON_S_MIN        20
#define BED_ON_S_MAX        45
#define BED_OFF_S_MIN       15
#define BED_OFF_S_MAX       40
enum { BED_OFF, BED_RISING, BED_ON, BED_FALLING };
static int           bed_phase = BED_RISING;
static long          bed_left = (long)SND_RATE * BED_RISE_S;    /* frames left in the phase */

/* audio thread, lock held: the envelope now, 0..1 (raised cosine fades) */
static float
bed_env(void)
{
    float t;

    switch (bed_phase) {
    case BED_OFF:     return 0;
    case BED_ON:      return 1;
    case BED_RISING:  t = 1 - (float)bed_left / ((float)SND_RATE * BED_RISE_S); break;
    default:          t = (float)bed_left / ((float)SND_RATE * BED_FALL_S);    break;
    }
    return 0.5f - 0.5f * cosf(3.14159265f * t);
}

/* audio thread, lock held: move the envelope on by `frames` */
static void
bed_env_advance(long frames)
{
    while (frames > 0) {
        long n = frames < bed_left ? frames : bed_left;
        bed_left -= n;
        frames -= n;
        if (bed_left > 0)
            break;
        bed_phase = (bed_phase + 1) % 4;
        bed_left = (long)SND_RATE * (bed_phase == BED_RISING  ? BED_RISE_S :
                                     bed_phase == BED_FALLING ? BED_FALL_S :
                                     bed_phase == BED_ON ? amb_range(BED_ON_S_MIN, BED_ON_S_MAX) :
                                     amb_range(BED_OFF_S_MIN, BED_OFF_S_MAX));
    }
}

/* audio thread, lock held: the ambience bus's source -- the looping
   beds, crossfading between tiers, coming and going */
static void
beds_source(float *dry, float *send, int frames)
{
    int b, i;
    float env0 = bed_env(), env1, denv;

    bed_env_advance(frames);
    env1 = bed_env();
    denv = frames > 0 ? (env1 - env0) / frames : 0;
    for (b = 0; b < 2; b++) {
        bed *bd = &bedslot[b];
        if (bd->smp == NULL)
            continue;
        for (i = 0; i < frames; i++) {
            const short *s = bd->smp->data + bd->pos * 2;
            /* squared fade: gentler start, equal-ish power crossfade */
            float g = (float)bd->gain / FADE_FRAMES;
            g = g * g * (env0 + denv * i) * (1.0f / 32768.0f);
            dry[i*2]   += s[0] * g;
            dry[i*2+1] += s[1] * g;
            send[i*2]   += s[0] * g * BED_SEND;
            send[i*2+1] += s[1] * g * BED_SEND;
            if (++bd->pos >= bd->smp->frames)
                bd->pos = 0;
            bd->gain += bd->dir;
            if (bd->gain >= FADE_FRAMES) {
                bd->gain = FADE_FRAMES;
                bd->dir = 0;
            } else if (bd->gain <= 0) {
                bd->smp = NULL;
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Mixing (on the backend's audio thread; offline, from snd_render)    */
/* ------------------------------------------------------------------ */

/* the volume sliders are the bus gains; a change glides over 30 ms */
static void
apply_volumes_locked(float glide)
{
    mix_set_bus_gain(BUS_EFFECTS, fx_volume / 100.0f, glide);
    mix_set_bus_gain(BUS_AMBIENCE, amb_volume / 100.0f, glide);
    mix_set_bus_gain(BUS_MUSIC, music_volume / 100.0f, glide);
}

static void
mix(short *out, int frames)
{
    while (frames > 0) {
        int chunk = frames > MIX_CHUNK ? MIX_CHUNK : frames;
        lock();
        apply_volumes_locked(0.03f);
        amb_tick_locked(chunk);
        mix_render(out, chunk, enabled ? master / 100.0f : 0.0f);
        unlock();
        out += chunk * 2;
        frames -= chunk;
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

#define MAX_DIRS 4

/* first directory in the search list that has any file for `name` wins */
static int
load_set_dirs(char dirs[][MAX_PATH_LEN], int ndirs, const char *name, sample *set)
{
    int d, n;

    for (d = 0; d < ndirs; d++)
        if ((n = load_set(dirs[d], name, set)) > 0)
            return n;
    return 0;
}

/* load everything from the search list and reset the mixer and music */
static void
load_all(const char *dir)
{
    char dirs[MAX_DIRS][MAX_PATH_LEN];
    int  ndirs = 0, ev, k, d;
    const char *p;

    /* split "a;b;c" into a search list, earlier entries taking priority */
    for (p = dir ? dir : "."; *p && ndirs < MAX_DIRS; ) {
        size_t len = strcspn(p, ";");
        if (len > 0 && len < 400) {
            memcpy(dirs[ndirs], p, len);
            dirs[ndirs++][len] = '\0';
        }
        p += len;
        if (*p == ';')
            p++;
    }
    if (ndirs == 0)
        strcpy(dirs[ndirs++], ".");
    rng ^= (unsigned long)now_ms() * 2654435761UL;
    amb_rng ^= rng;
    if (rng == 0)
        rng = 1;
    if (amb_rng == 0)
        amb_rng = 1;
    for (ev = 0; ev < SND_COUNT; ev++) {
        nvariants[ev] = load_set_dirs(dirs, ndirs, events[ev].name, variants[ev]);
        last_variant[ev] = -1;
        last_played[ev] = 0;            /* a fresh start: no rate limits pending */
    }
    for (k = 0; k < AMB_TIERS; k++)
        for (d = 0; d < ndirs; d++) {
            char path[MAX_PATH_LEN];
            sprintf(path, "%.400s/%s.wav", dirs[d], bed_names[k]);
            if (load_wav(path, &beds[k]))
                break;
        }
    for (k = 0; k < AMB_KINDS; k++)
        nkinds[k] = load_set_dirs(dirs, ndirs, kind_names[k], kinds[k]);
    memset(bedslot, 0, sizeof bedslot);
    amb_tier_now = -1;
    bed_phase = BED_RISING;
    bed_left = (long)SND_RATE * BED_RISE_S;
    fight_on = 0;
    fight_last = fight_turn - 1000;
    combat_next = 0;
    pending_strike.armed = 0;
    mix_reset();
    mix_set_source(BUS_AMBIENCE, beds_source);
    mix_set_source(BUS_MUSIC, music_render);
    apply_volumes_locked(0);
    acoustics_locked(0);
    music_reset(rng);
    music_set_style(music_style);
}

int
snd_init(const char *dir)
{
    if (running)
        return 1;
    offline = 0;
    load_all(dir);
    /* the music needs no files, so start even when no samples were found */
    if (!snd_backend_open(mix)) {
        snd_shutdown();
        return 0;
    }
    running = 1;
    return 1;
}

int
snd_init_offline(const char *dir)
{
    if (running)
        return 1;
    offline = 1;
    offline_frames = 0;
    load_all(dir);
    running = 1;
    return 1;
}

void
snd_render(short *out, int frames)
{
    if (!running || !offline) {
        memset(out, 0, (size_t)frames * 2 * sizeof(short));
        return;
    }
    mix(out, frames);
    offline_frames += (unsigned long)frames;
}

int
snd_init_default(void)
{
    char exe[300], list[4 * 320 + 8];
    const char *env = getenv("ROGUE_SOUND_DIR");

    if (env != NULL && *env != '\0')
        return snd_init(env);
    snd_backend_exe_dir(exe, (int)sizeof exe);
    sprintf(list, "%.299s/sounds/custom;%.299s/sounds/modeled;%.299s/sounds/kenney;%.299s/sounds/placeholder",
            exe, exe, exe, exe);
    return snd_init(list);
}

void
snd_shutdown(void)
{
    int ev, n;

    if (running) {
        if (!offline)
            snd_backend_close();
        running = 0;
    }
    offline = 0;
    mix_reset();
    music_free();
    memset(bedslot, 0, sizeof bedslot);
    amb_tier_now = -1;
    for (ev = 0; ev < SND_COUNT; ev++) {
        for (n = 0; n < nvariants[ev]; n++)
            free(variants[ev][n].data);
        nvariants[ev] = 0;
    }
    for (n = 0; n < AMB_TIERS; n++) {
        free(beds[n].data);
        beds[n].data = NULL;
        beds[n].frames = 0;
    }
    for (ev = 0; ev < AMB_KINDS; ev++) {
        for (n = 0; n < nkinds[ev]; n++)
            free(kinds[ev][n].data);
        nkinds[ev] = 0;
    }
}

void
snd_play(snd_event ev)
{
    const event_info *ei;
    mix_voice_params p;
    unsigned long now, start = 0;
    long delay = 0;
    int pick, jitter, strike;

    if (!running || !enabled || master == 0 || (int)ev < 0 || ev >= SND_COUNT)
        return;
    ei = &events[ev];
    now = now_ms();
    /* claim an armed strike if this is a blow; any sound disarms it */
    strike = pending_strike.armed && is_blow(ev) &&
             now - pending_strike.at <= ARM_TIMEOUT_MS;
    pending_strike.armed = 0;
    if (is_combat(ev)) {
        fight_last = fight_turn;
        if (!fight_on) {
            fight_on = 1;
            lock();
            music_set_fight(1);
            unlock();
        }
    }
    if (nvariants[ev] == 0 && !strike)
        return;
    if (is_combat(ev)) {
        /*
         * A round of combat fires the player's and every monster's
         * result within the same millisecond, and similar thuds started
         * together blur into one.  Line them up a beat apart instead,
         * dropping any that would lag too far behind the action.
         */
        start = combat_next != 0 && (long)(combat_next - now) > 0 ? combat_next : now;
        if (start - now > COMBAT_MAX_DELAY_MS) {
            if (ev != SND_MONSTER_DIE)
                return;
            start = now + COMBAT_MAX_DELAY_MS;
        }
        delay = (long)(start - now) * SND_RATE / 1000;
        combat_next = start + COMBAT_GAP_MS;
    } else if (last_played[ev] != 0 &&
               now - last_played[ev] < (unsigned long)ei->min_gap_ms)
        return;
    last_played[ev] = now ? now : 1;

    if (strike) {
        float hard = pending_strike.hardness, amp = pending_strike.amp;
        if (ev == SND_PLAYER_CRIT) {            /* a telling blow */
            hard *= 1.3f;
            amp *= 1.4f;
        }
        lock();
        strike_locked(pending_strike.body, pending_strike.freq, pending_strike.decay,
                      hard, amp * STRIKE_LAYER, (int)(snd_rand() % 31) - 15, delay);
        unlock();
    }
    if (nvariants[ev] == 0)
        return;

    /* random variant, avoiding an immediate repeat when there is a choice */
    pick = (int)(snd_rand() % (unsigned long)nvariants[ev]);
    if (nvariants[ev] > 1 && pick == last_variant[ev])
        pick = (pick + 1 + (int)(snd_rand() % (unsigned long)(nvariants[ev] - 1)))
               % nvariants[ev];
    last_variant[ev] = pick;

    jitter = ei->pitch_jitter
             ? (int)(snd_rand() % (unsigned long)(ei->pitch_jitter * 2 + 1)) - ei->pitch_jitter
             : 0;

    p.bus = BUS_EFFECTS;
    p.gain = ei->gain / 256.0f;
    p.pan = 0;
    p.pitch = 1.0f + jitter / 100.0f;
    p.lowpass_hz = 0;
    p.send = event_send;
    p.delay = delay;
    p.priority = ei->priority;
    lock();
    mix_play_sample(&variants[ev][pick], &p);
    unlock();
}

/* ---- live modal strikes ------------------------------------------- */

typedef struct {
    modal_res    m;
    modal_mallet e;
} strike_state;

static int
strike_gen(void *state, float *out, int frames)
{
    strike_state *st = (strike_state *)state;
    int i;

    for (i = 0; i < frames; i++)
        out[i] = modal_tick(&st->m, mallet_tick(&st->e));
    return modal_active(&st->m);
}

/*
 * Struck at amp 1, the bodies peak anywhere from 0.6 (marimba) to 3.4
 * (bell); these bring each to about 0.7 near its low end, level with
 * the loudest recorded events.  Higher pitches come out a little softer.
 */
static const float body_norm[SND_BODIES] = {
    0.43f, 0.74f, 1.15f, 0.24f, 0.30f, 0.21f, 0.52f
};

/* caller holds the lock */
static void
strike_locked(snd_body body, float freq, float decay, float hardness, float amp,
              int pan, long delay)
{
    mix_voice_params p;
    modal_params mp;
    strike_state *st;

    if ((int)body < 0 || body >= SND_BODIES)
        return;
    p.bus = BUS_EFFECTS;
    p.gain = body_norm[body];
    p.pan = pan / 100.0f;
    p.pitch = 1;
    p.lowpass_hz = 0;
    p.send = event_send;
    p.delay = delay;
    p.priority = 2;
    mp.freq = freq;
    mp.decay = decay;
    mp.tone = body == SND_BODY_BAR || body == SND_BODY_MARIMBA || body == SND_BODY_DRUM
              ? 1.0f : 0.5f;             /* wood and skin go dull fast; metal rings */
    mp.position = 0.2f;
    mp.bright = 0.5f;
    mp.stretch = 0;
    mp.modes = 12;
    st = (strike_state *)mix_play_gen(strike_gen, &p);
    if (st != NULL) {
        modal_setup(&st->m, (int)body, &mp, (float)SND_RATE, 0);
        mallet_strike(&st->e, amp, hardness, (float)SND_RATE);
    }
}

void
snd_strike(snd_body body, float freq, float decay, float hardness, float amp, int pan)
{
    if (!running || !enabled || master == 0)
        return;
    lock();
    strike_locked(body, freq, decay, hardness, amp, pan, 0);
    unlock();
}

void
snd_arm_strike(snd_body body, float freq, float decay, float hardness, float amp)
{
    if (!running || (int)body < 0 || body >= SND_BODIES)
        return;
    pending_strike.armed = 1;
    pending_strike.body = body;
    pending_strike.freq = freq;
    pending_strike.decay = decay;
    pending_strike.hardness = hardness;
    pending_strike.amp = amp;
    pending_strike.at = now_ms();
}

/*
 * Room acoustics from the map.  A map cell is about 1.5 m wide and a row
 * about 3 m deep (characters are twice as tall as wide); ceilings rise
 * and the stone gets harder and wetter with depth.  From the volume V
 * and surface S: the mean free path 4V/S sets the reverb's size, and
 * Sabine's 0.161 V / (S a) its decay, a being how much the walls absorb.
 * Rooms get higher ceilings the wider they are.  Corridors are long,
 * low, narrow and rough, so short and tight; maze passages are short with
 * many corners, so drier still.
 */
static void
acoustics_locked(float glide_s)
{
    int   tier = amb_tier_now < 0 ? 0 : amb_tier_now;
    float w, d, h, a, v, s, mfp, t60, pre, absorb, m;

    switch (space_kind) {
    case SND_SPACE_CORRIDOR:            /* rough-hewn: rubble and timber */
        w = 1.5f; d = 14.0f; h = 2.4f; a = 0.16f - 0.02f * tier;
        break;
    case SND_SPACE_MAZE:
        w = 1.5f; d = 5.0f;  h = 2.4f; a = 0.20f - 0.02f * tier;
        break;
    default:                            /* bigger rooms have higher vaults */
        w = (space_w > 3 ? space_w - 2 : 1) * 1.5f;
        d = (space_h > 3 ? space_h - 2 : 1) * 3.0f;
        h = 3.0f + 0.12f * (w > d ? w : d) + 1.5f * tier;
        a = 0.14f - 0.02f * tier;
        break;
    }
    v = w * d * h;
    s = 2 * (w * d + w * h + d * h);
    mfp = 4 * v / s;
    t60 = 0.161f * v / (s * a);
    t60 = t60 < 0.3f ? 0.3f : t60 > 4.0f ? 4.0f : t60;
    m = w < d ? w : d;                  /* nearest walls set the first echo */
    if (h < m)
        m = h;
    pre = m / 343.0f;
    pre = pre < 0.002f ? 0.002f : pre > 0.04f ? 0.04f : pre;
    absorb = 7000.0f / (1 + mfp / 6) - 600.0f * tier;
    if (absorb < 1500)
        absorb = 1500;
    mix_set_room(mfp, t60, pre, absorb, -0.15f, glide_s, ROOM_LEVEL);
}

void
snd_room(snd_space kind, int width, int height)
{
    if (!running)
        return;
    lock();
    if ((int)kind != space_kind || width != space_w || height != space_h) {
        space_kind = (int)kind;
        space_w = width;
        space_h = height;
        acoustics_locked(0.9f);
    }
    unlock();
}

static int
depth_to_tier(int depth)
{
    if (depth <= 0)  return -1;
    if (depth <= 6)  return 0;
    if (depth <= 13) return 1;
    if (depth <= 20) return 2;
    return 3;
}

/* the music's mood for an ambience tier: the tier, or the forced one */
static int
music_mood(int tier)
{
    return tier < 0 || music_depth == SND_DEPTH_AUTO ? tier : music_depth - 1;
}

const char *
snd_zone_name(int depth)
{
    static const char *const names[AMB_TIERS] = { "Shallow", "Deep", "Abyss", "Depths" };
    int tier = depth_to_tier(depth);

    return tier < 0 ? NULL : names[tier];
}

void
snd_ambience(int depth)
{
    int tier = depth_to_tier(depth), b;

    if (!running)
        return;
    lock();
    if (tier != amb_tier_now) {
        /* fade out whatever is playing */
        for (b = 0; b < 2; b++)
            if (bedslot[b].smp != NULL)
                bedslot[b].dir = -1;
        /*
         * Fade in the new tier's bed, if it has one.  If that bed is still
         * fading out from a quick back-and-forth, just reverse it; else
         * take an empty slot, or replace the quieter of two fading ones.
         */
        if (tier >= 0 && beds[tier].data != NULL) {
            if (bedslot[0].smp == &beds[tier])
                b = 0;
            else if (bedslot[1].smp == &beds[tier])
                b = 1;
            else {
                b = bedslot[0].smp == NULL ? 0 : bedslot[1].smp == NULL ? 1 :
                    (bedslot[0].gain < bedslot[1].gain ? 0 : 1);
                bedslot[b].smp  = &beds[tier];
                bedslot[b].pos  = (long)(amb_rand() % (unsigned long)beds[tier].frames);
                bedslot[b].gain = 0;
            }
            bedslot[b].dir = 1;
        }
        amb_tier_now = tier;
        music_set_mood(music_mood(tier));
        if (tier >= 0)
            acoustics_locked(1.5f);     /* the same room, deeper stone */
        if (tier >= 0)
            amb_countdown = (long)SND_RATE * 2;     /* first sound soon-ish */
    }
    unlock();
}

int
snd_load_settings(const char *path)
{
    FILE *fp;
    char line[128], name[16];
    int  v;

    if ((fp = fopen(path, "r")) == NULL)
        return 0;
    while (fgets(line, sizeof line, fp) != NULL) {
        if (sscanf(line, " volume = %d", &v) == 1)
            snd_set_volume(v);
        else if (sscanf(line, " ambience = %d", &v) == 1)
            snd_set_ambience_volume(v);
        else if (sscanf(line, " music = %d", &v) == 1)
            snd_set_music_volume(v);
        else if (sscanf(line, " effects = %d", &v) == 1)
            snd_set_effects_volume(v);
        else if (sscanf(line, " musicdepth = %15s", name) == 1) {
            for (v = 0; v < SND_DEPTHS; v++)
                if (strcmp(name, snd_music_depth_name(v)) == 0)
                    snd_set_music_depth(v);
        } else if (sscanf(line, " musicstyle = %15s", name) == 1) {
            for (v = 0; v < SND_STYLES; v++)
                if (strcmp(name, snd_music_style_name(v)) == 0)
                    snd_set_music_style(v);
        }
    }
    fclose(fp);
    return 1;
}

int
snd_save_settings(const char *path)
{
    FILE *fp;

    if ((fp = fopen(path, "w")) == NULL)
        return 0;
    fprintf(fp, "# Rogue sound settings (0-100)\nvolume=%d\neffects=%d\nambience=%d\nmusic=%d\n",
            master, fx_volume, amb_volume, music_volume);
    fprintf(fp, "# auto, shallow, deep, abyss or depths\nmusicdepth=%s\n",
            snd_music_depth_name(music_depth));
    fprintf(fp, "# original or gritty\nmusicstyle=%s\n",
            snd_music_style_name(music_style));
    return fclose(fp) == 0;
}

void
snd_set_ambience_volume(int volume)
{
    amb_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

int
snd_get_ambience_volume(void)
{
    return amb_volume;
}

void
snd_set_music_volume(int volume)
{
    music_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

int
snd_get_music_volume(void)
{
    return music_volume;
}

void
snd_threat(int monsters_in_sight)
{
    if (!running)
        return;
    fight_turn++;
    if (fight_on && monsters_in_sight <= 0 && fight_turn - fight_last > FIGHT_GRACE) {
        fight_on = 0;
        lock();
        music_set_fight(0);
        unlock();
    }
}

void
snd_title_music(void)
{
    if (!running)
        return;
    lock();
    if (amb_tier_now < 0)               /* not once a game is under way */
        music_set_mood(MUSIC_TITLE);
    unlock();
}

void
snd_music_glitch(float intensity, int bars)
{
    if (!running)
        return;
    lock();
    music_glitch(intensity, bars);
    unlock();
}

void
snd_set_music_depth(int depth)
{
    if (depth < 0 || depth >= SND_DEPTHS)
        depth = SND_DEPTH_AUTO;
    if (!running) {
        music_depth = depth;
        return;
    }
    lock();
    music_depth = depth;
    music_set_mood(music_mood(amb_tier_now));
    unlock();
}

int
snd_get_music_depth(void)
{
    return music_depth;
}

const char *
snd_music_depth_name(int depth)
{
    static const char *const names[SND_DEPTHS] = {
        "auto", "shallow", "deep", "abyss", "depths"
    };
    return depth >= 0 && depth < SND_DEPTHS ? names[depth] : NULL;
}

void
snd_set_music_style(int style)
{
    if (style < 0 || style >= SND_STYLES)
        style = SND_STYLE_ORIGINAL;
    if (!running) {
        music_style = style;
        return;
    }
    lock();
    music_style = style;
    music_set_style(style);
    unlock();
}

int
snd_get_music_style(void)
{
    return music_style;
}

const char *
snd_music_style_name(int style)
{
    static const char *const names[SND_STYLES] = {
        "original", "gritty"
    };
    return style >= 0 && style < SND_STYLES ? names[style] : NULL;
}

void
snd_set_effects_volume(int volume)
{
    fx_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

int
snd_get_effects_volume(void)
{
    return fx_volume;
}

void
snd_set_volume(int volume)
{
    master = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

int
snd_get_volume(void)
{
    return master;
}

void
snd_set_enabled(int on)
{
    enabled = on != 0;
}

int
snd_get_enabled(void)
{
    return enabled;
}

const char *
snd_event_name(snd_event ev)
{
    return (int)ev >= 0 && ev < SND_COUNT ? events[ev].name : NULL;
}

int
snd_variant_count(snd_event ev)
{
    return (int)ev >= 0 && ev < SND_COUNT ? nvariants[ev] : 0;
}
