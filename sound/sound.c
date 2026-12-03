/*
 * sound.c -- portable half of the Rogue sound system: WAV loading,
 * event -> sample lookup, and a small software mixer.
 *
 * Samples are converted at load time to SND_RATE stereo 16-bit, so the
 * mixer only has to step through them (with a little random pitch shift
 * for repeated sounds such as combat hits) and sum the voices.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sound.h"
#include "sound_backend.h"

#define MAX_VARIANTS  8
#define MAX_VOICES    16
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
 * sparse, low and unsettling.
 */
typedef struct {
    int min_gap_s, max_gap_s;
    int weight[AMB_KINDS];      /* drip gust rumble creak stone eerie */
    int gain;                   /* 0..256 one-shot level */
} amb_tier;

static const amb_tier tiers[AMB_TIERS] = {
    {  3,  9, { 10, 3, 0, 1, 2, 0 }, 150 },   /* shallow: 1-6   */
    {  4, 11, {  6, 5, 2, 2, 3, 0 }, 170 },   /* deep:    7-13  */
    {  5, 13, {  2, 5, 5, 3, 2, 2 }, 190 },   /* abyss:   14-20 */
    {  6, 16, {  1, 3, 5, 2, 1, 5 }, 200 },   /* depths:  21+   */
};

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
                   int priority, int ambient)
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
    voice_priority[slot] = priority;
}

static unsigned long
amb_rand(void)
{
    amb_rng ^= (amb_rng << 13) & 0xFFFFFFFFUL;
    amb_rng ^= amb_rng >> 17;
    amb_rng ^= (amb_rng << 5) & 0xFFFFFFFFUL;
    return amb_rng & 0xFFFFFFFFUL;
}

static long
amb_next_gap(const amb_tier *t)
{
    long span = (long)(t->max_gap_s - t->min_gap_s) * SND_RATE;
    return (long)t->min_gap_s * SND_RATE +
           (span > 0 ? (long)(amb_rand() % (unsigned long)span) : 0);
}

/* audio thread, lock held: maybe fire an ambient one-shot */
static void
amb_tick_locked(int frames)
{
    const amb_tier *t;
    int k, total = 0, roll;

    if (amb_tier_now < 0)
        return;
    t = &tiers[amb_tier_now];
    if ((amb_countdown -= frames) > 0)
        return;
    amb_countdown = amb_next_gap(t);
    for (k = 0; k < AMB_KINDS; k++)
        if (nkinds[k])
            total += t->weight[k];
    if (total == 0)
        return;
    roll = (int)(amb_rand() % (unsigned long)total);
    for (k = 0; k < AMB_KINDS; k++) {
        if (!nkinds[k])
            continue;
        if ((roll -= t->weight[k]) < 0)
            break;
    }
    start_voice_locked(&kinds[k][amb_rand() % (unsigned long)nkinds[k]],
                       t->gain * (60 + (int)(amb_rand() % 41)) / 100,  /* 60-100% */
                       (int)(amb_rand() % 161) - 80,                   /* wide pan */
                       65536L + 65536L * ((int)(amb_rand() % 13) - 6) / 100,
                       0, 1);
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
    long vol, avol;

    while (frames > 0) {
        chunk = frames > 2048 ? 2048 : frames;
        memset(acc, 0, (size_t)chunk * 2 * sizeof(long));
        snd_backend_lock();
        vol = enabled ? master : 0;
        avol = amb_volume;              /* applied on top of master */
        amb_tick_locked(chunk);
        mix_beds_locked(acc, chunk, avol);
        for (v = 0; v < MAX_VOICES; v++) {
            voice *vc = &voices[v];
            long gl, gr;
            if (vc->smp == NULL)
                continue;
            gl = vc->ambient ? vc->gain_l * avol / 100 : vc->gain_l;
            gr = vc->ambient ? vc->gain_r * avol / 100 : vc->gain_r;
            for (i = 0; i < chunk; i++) {
                /* 12-bit fraction keeps (diff * frac) inside 32-bit long */
                long f = vc->pos, frac = vc->frac >> 4, nf;
                const short *s;
                if (f >= vc->smp->frames) {
                    vc->smp = NULL;
                    break;
                }
                nf = f + 1 < vc->smp->frames ? f + 1 : f;
                s = vc->smp->data;
                acc[i*2]   += ((s[f*2]   + (((long)(s[nf*2]   - s[f*2])   * frac) >> 12)) * gl) >> 8;
                acc[i*2+1] += ((s[f*2+1] + (((long)(s[nf*2+1] - s[f*2+1]) * frac) >> 12)) * gr) >> 8;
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
    if (total == 0 || !snd_backend_open(mix)) {
        snd_shutdown();
        return 0;
    }
    running = 1;
    return 1;
}

int
snd_init_default(void)
{
    char exe[300], list[3 * 320 + 8];
    const char *env = getenv("ROGUE_SOUND_DIR");

    if (env != NULL && *env != '\0')
        return snd_init(env);
    snd_backend_exe_dir(exe, (int)sizeof exe);
    sprintf(list, "%.299s/sounds/custom;%.299s/sounds/kenney;%.299s/sounds/placeholder",
            exe, exe, exe);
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
    unsigned long now;
    int pick, jitter;

    if (!running || !enabled || master == 0 ||
        (int)ev < 0 || ev >= SND_COUNT || nvariants[ev] == 0)
        return;
    ei = &events[ev];
    now = snd_backend_millis();
    if (last_played[ev] != 0 && now - last_played[ev] < (unsigned long)ei->min_gap_ms)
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
                       65536L + 65536L * jitter / 100, ei->priority, 0);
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
        if (tier >= 0)
            amb_countdown = (long)SND_RATE * 2;     /* first sound soon-ish */
    }
    snd_backend_unlock();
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
