/*
 * sound.c -- portable half of the Rogue sound system: WAV loading,
 * event -> sample lookup, and a small software mixer.
 *
 * Samples are converted at load time to SND_RATE stereo 16-bit, so the
 * mixer only has to step through them (with a little random pitch shift
 * for repeated sounds such as combat hits) and sum the voices.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sound.h"
#include "sound_backend.h"
#include "music.h"

#define MAX_VARIANTS  8
#define MAX_VOICES    24
#define MAX_PATH_LEN  512

typedef struct {
    short *data;            /* interleaved stereo frames */
    long   frames;
} sample;

typedef struct {
    const sample *smp;
    long   pos;             /* whole frames played */
    long   frac;            /* fractional frame, 0..65535 */
    long   step;            /* 16.16 fixed-point increment (65536 = 1x);
                               kept apart from pos so long samples cannot
                               overflow a 32-bit long */
    int    gain_l, gain_r;  /* 0..256 per-side gain (pan baked in) */
    int    ambient;         /* scaled by ambience volume, not master only */
    long   delay;           /* frames of silence before it starts */
    long   lp;              /* one-pole lowpass coefficient, 0..4096
                               (4096 = no filtering) */
    long   lp_l, lp_r;      /* lowpass state */
} voice;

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
    {  7, 20, { 10, 3, 0, 1, 3, 0 }, 150, 30, 15 },   /* shallow: 1-6   */
    {  8, 22, {  6, 5, 2, 2, 3, 0 }, 170, 45, 15 },   /* deep:    7-13  */
    {  9, 25, {  2, 5, 5, 3, 2, 2 }, 190, 55, 20 },   /* abyss:   14-20 */
    { 10, 28, {  1, 3, 5, 2, 1, 5 }, 200, 65, 25 },   /* depths:  21+   */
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
    { 22, 45, 1400, 100 },      /* drip   */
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

static sample        variants[SND_COUNT][MAX_VARIANTS];
static int           nvariants[SND_COUNT];
static int           last_variant[SND_COUNT];
static unsigned long last_played[SND_COUNT];
static voice         voices[MAX_VOICES];
static int           voice_priority[MAX_VOICES];
static int           running;
static int           enabled = 1;
static int           master = 80;           /* 0..100 */
static unsigned long rng = 0x2545F491UL;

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
 * Start a sample on a free voice, or steal the lowest-priority one that
 * has played longest.  pan is -100 (left) .. 100 (right).
 * Caller holds snd_backend_lock.
 */
static void
start_voice_locked(const sample *smp, int gain, int pan, long step,
                   int priority, int ambient, long delay, long lp)
{
    int v, slot = -1;

    for (v = 0; v < MAX_VOICES; v++)
        if (voices[v].smp == NULL) {
            slot = v;
            break;
        }
    if (slot < 0)
        for (v = 0; v < MAX_VOICES; v++)
            if (voice_priority[v] <= priority &&
                (slot < 0 || voice_priority[v] < voice_priority[slot] ||
                 (voice_priority[v] == voice_priority[slot] &&
                  voices[v].pos > voices[slot].pos)))
                slot = v;
    if (slot < 0)
        return;
    voices[slot].smp     = smp;
    voices[slot].pos     = 0;
    voices[slot].frac    = 0;
    voices[slot].step    = step;
    voices[slot].gain_l  = gain * (100 - (pan > 0 ? pan : 0)) / 100;
    voices[slot].gain_r  = gain * (100 + (pan < 0 ? pan : 0)) / 100;
    voices[slot].ambient = ambient;
    voices[slot].delay   = delay;
    voices[slot].lp      = lp < 1 ? 1 : lp > 4096 ? 4096 : lp;
    voices[slot].lp_l    = 0;
    voices[slot].lp_r    = 0;
    voice_priority[slot] = priority;
}

/* one-pole lowpass coefficient (0..4096) for a cutoff frequency */
static long
lp_coef(double hz)
{
    if (hz >= SND_RATE / 2)
        return 4096;
    return (long)(4096.0 * (1.0 - exp(-2.0 * 3.14159265358979 * hz / SND_RATE)));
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

    start_voice_locked(smp, gain, pan, 65536L + 65536L * cents / 100,
                       0, 1, 0, lp_coef(cutoff));

    /* a few more from the same spot: drip... drip... drip */
    at = 0;
    if (ki->cluster_pct && amb_range(1, 100) <= ki->cluster_pct)
        for (n = amb_range(1, 3); n > 0; n--) {
            at += (long)amb_range(180, ki->cluster_gap_ms) * SND_RATE / 1000;
            if (amb_range(1, 3) == 1)
                var = (int)(amb_rand() % (unsigned long)nkinds[k]);
            start_voice_locked(&kinds[k][var], gain * amb_range(55, 100) / 100,
                               pan + amb_range(-10, 10),
                               65536L + 65536L * (cents + amb_range(-4, 4)) / 100,
                               0, 1, at, lp_coef(cutoff));
        }

    /* cave reflections: later, quieter, darker, from the other side */
    if (amb_range(1, 100) <= t->echo_pct) {
        long base = (long)amb_range(120, 300 + amb_tier_now * 90) * SND_RATE / 1000;
        int  echoes = amb_tier_now >= 2 ? amb_range(1, 2) : 1;
        for (n = 1; n <= echoes; n++)
            start_voice_locked(smp, gain * (n == 1 ? 35 : 18) / 100,
                               -pan * 7 / 10, 65536L + 65536L * cents / 100,
                               0, 1, base * n, lp_coef(cutoff * (n == 1 ? 0.5 : 0.3)));
    }
}

/* audio thread, lock held: add looping beds (with crossfade) to acc */
static void
mix_beds_locked(long *acc, int frames, long vol)
{
    int b, i;

    for (b = 0; b < 2; b++) {
        bed *bd = &bedslot[b];
        if (bd->smp == NULL)
            continue;
        for (i = 0; i < frames; i++) {
            const short *s = bd->smp->data + bd->pos * 2;
            /* squared fade: gentler start, equal-ish power crossfade */
            long g = (long)((double)bd->gain * bd->gain / FADE_FRAMES * 256 / FADE_FRAMES);
            acc[i*2]   += s[0] * g * vol / (256L * 100);
            acc[i*2+1] += s[1] * g * vol / (256L * 100);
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
/* Mixer (runs on the backend's audio thread, under snd_backend_lock)  */
/* ------------------------------------------------------------------ */

static void
mix(short *out, int frames)
{
    static long acc[2048 * 2];
    int  i, v, chunk;
    long vol, avol, mvol, fvol;

    while (frames > 0) {
        chunk = frames > 2048 ? 2048 : frames;
        memset(acc, 0, (size_t)chunk * 2 * sizeof(long));
        snd_backend_lock();
        vol = enabled ? master : 0;
        avol = amb_volume;              /* applied on top of master */
        mvol = music_volume;
        fvol = fx_volume;
        amb_tick_locked(chunk);
        mix_beds_locked(acc, chunk, avol);
        music_render(acc, chunk, (int)mvol);
        for (v = 0; v < MAX_VOICES; v++) {
            voice *vc = &voices[v];
            long gl, gr;
            if (vc->smp == NULL)
                continue;
            gl = vc->gain_l * (vc->ambient ? avol : fvol) / 100;
            gr = vc->gain_r * (vc->ambient ? avol : fvol) / 100;
            i = 0;
            if (vc->delay > 0) {            /* scheduled for later */
                if (vc->delay >= chunk) {
                    vc->delay -= chunk;
                    continue;
                }
                i = (int)vc->delay;
                vc->delay = 0;
            }
            for (; i < chunk; i++) {
                /* 12-bit fraction keeps (diff * frac) inside 32-bit long */
                long f = vc->pos, frac = vc->frac >> 4, nf, xl, xr;
                const short *s;
                if (f >= vc->smp->frames) {
                    vc->smp = NULL;
                    break;
                }
                nf = f + 1 < vc->smp->frames ? f + 1 : f;
                s = vc->smp->data;
                xl = s[f*2]   + (((long)(s[nf*2]   - s[f*2])   * frac) >> 12);
                xr = s[f*2+1] + (((long)(s[nf*2+1] - s[f*2+1]) * frac) >> 12);
                if (vc->lp < 4096) {        /* distance muffling */
                    vc->lp_l += ((xl - vc->lp_l) * vc->lp) >> 12;
                    vc->lp_r += ((xr - vc->lp_r) * vc->lp) >> 12;
                    xl = vc->lp_l;
                    xr = vc->lp_r;
                }
                acc[i*2]   += (xl * gl) >> 8;
                acc[i*2+1] += (xr * gr) >> 8;
                vc->frac += vc->step;
                vc->pos  += vc->frac >> 16;
                vc->frac &= 0xFFFF;
            }
        }
        snd_backend_unlock();
        for (i = 0; i < chunk * 2; i++) {
            long s = acc[i] * vol / 100;
            out[i] = (short)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        }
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

int
snd_init(const char *dir)
{
    char dirs[MAX_DIRS][MAX_PATH_LEN];
    int  ndirs = 0, ev, k, d, total = 0;
    const char *p;

    if (running)
        return 1;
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
    rng ^= (unsigned long)snd_backend_millis() * 2654435761UL;
    amb_rng ^= rng;
    if (rng == 0)
        rng = 1;
    if (amb_rng == 0)
        amb_rng = 1;
    for (ev = 0; ev < SND_COUNT; ev++) {
        nvariants[ev] = load_set_dirs(dirs, ndirs, events[ev].name, variants[ev]);
        last_variant[ev] = -1;
        total += nvariants[ev];
    }
    for (k = 0; k < AMB_TIERS; k++)
        for (d = 0; d < ndirs; d++) {
            char path[MAX_PATH_LEN];
            sprintf(path, "%.400s/%s.wav", dirs[d], bed_names[k]);
            if (load_wav(path, &beds[k])) {
                total++;
                break;
            }
        }
    for (k = 0; k < AMB_KINDS; k++)
        total += nkinds[k] = load_set_dirs(dirs, ndirs, kind_names[k], kinds[k]);
    memset(voices, 0, sizeof voices);
    memset(bedslot, 0, sizeof bedslot);
    amb_tier_now = -1;
    music_reset(rng);
    /* the music needs no files, so start even when no samples were found */
    (void)total;
    if (!snd_backend_open(mix)) {
        snd_shutdown();
        return 0;
    }
    running = 1;
    return 1;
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
        snd_backend_close();
        running = 0;
    }
    memset(voices, 0, sizeof voices);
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
    unsigned long now, start = 0;
    long delay = 0;
    int pick, jitter;

    if (!running || !enabled || master == 0 ||
        (int)ev < 0 || ev >= SND_COUNT || nvariants[ev] == 0)
        return;
    ei = &events[ev];
    now = snd_backend_millis();
    if (is_combat(ev)) {
        /*
         * A round of combat fires the player's and every monster's
         * result within the same millisecond, and similar thuds started
         * together blur into one.  Line them up a beat apart instead,
         * dropping any that would lag too far behind the action.
         */
        start = combat_next != 0 && (long)(combat_next - now) > 0 ? combat_next : now;
        if (start - now > COMBAT_MAX_DELAY_MS)
            return;
        delay = (long)(start - now) * SND_RATE / 1000;
        combat_next = start + COMBAT_GAP_MS;
    } else if (last_played[ev] != 0 &&
               now - last_played[ev] < (unsigned long)ei->min_gap_ms)
        return;
    last_played[ev] = now ? now : 1;

    /* random variant, avoiding an immediate repeat when there is a choice */
    pick = (int)(snd_rand() % (unsigned long)nvariants[ev]);
    if (nvariants[ev] > 1 && pick == last_variant[ev])
        pick = (pick + 1 + (int)(snd_rand() % (unsigned long)(nvariants[ev] - 1)))
               % nvariants[ev];
    last_variant[ev] = pick;

    jitter = ei->pitch_jitter
             ? (int)(snd_rand() % (unsigned long)(ei->pitch_jitter * 2 + 1)) - ei->pitch_jitter
             : 0;

    snd_backend_lock();
    start_voice_locked(&variants[ev][pick], ei->gain, 0,
                       65536L + 65536L * jitter / 100, ei->priority, 0, delay, 4096);
    snd_backend_unlock();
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

void
snd_ambience(int depth)
{
    int tier = depth_to_tier(depth), b;

    if (!running)
        return;
    snd_backend_lock();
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
        music_set_mood(tier);
        if (tier >= 0)
            amb_countdown = (long)SND_RATE * 2;     /* first sound soon-ish */
    }
    snd_backend_unlock();
}

int
snd_load_settings(const char *path)
{
    FILE *fp;
    char line[128];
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
