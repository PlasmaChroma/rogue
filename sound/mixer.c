/*
 * mixer.c -- voices, buses and the room reverb; see mixer.h.
 */
#include <math.h>
#include <string.h>
#include "sound_backend.h"
#include "dsp.h"
#include "mixer.h"

#define RATE ((float)SND_RATE)

typedef struct {
    int    active;
    const mix_sample *smp;      /* sample voice, or NULL ... */
    mix_gen_fn gen;             /* ... for a generator */
    union { double align; unsigned char bytes[MIX_GEN_STATE]; } state;
    long   pos, frac, step;     /* sample position: 16.16 fixed point */
    float  gain_l, gain_r, send;
    int    bus, priority;
    long   delay;               /* frames left before it starts */
    long   age;                 /* frames played, for voice stealing */
    int    filtered;
    dsp_onepole lp_l, lp_r;
} voice;

typedef struct {
    float dry[MIX_CHUNK * 2], send[MIX_CHUNK * 2];
    float gain, target, step;   /* step: per-frame glide towards target */
    mix_source_fn source;
} bus;

static voice      voices[MIX_VOICES];
static bus        buses[BUS_COUNT];
static dsp_room   room;
static int        room_ready;
static float      room_level;
static long       room_quiet = 1L << 30;    /* frames since anything was sent */
static float      gen_buf[MIX_CHUNK];

void
mix_reset(void)
{
    int b;

    memset(voices, 0, sizeof voices);
    for (b = 0; b < BUS_COUNT; b++) {
        buses[b].gain = buses[b].target = 1;
        buses[b].step = 0;
    }
    if (!room_ready) {
        dsp_room_init(&room, RATE);
        room_ready = 1;
    } else
        dsp_room_clear(&room);
    room_quiet = 1L << 30;
}

/* a free voice, else the lowest-priority one that has played longest */
static voice *
grab_voice(int priority)
{
    int v, slot = -1;

    for (v = 0; v < MIX_VOICES; v++)
        if (!voices[v].active)
            return &voices[v];
    for (v = 0; v < MIX_VOICES; v++)
        if (voices[v].priority <= priority &&
            (slot < 0 || voices[v].priority < voices[slot].priority ||
             (voices[v].priority == voices[slot].priority &&
              voices[v].age > voices[slot].age)))
            slot = v;
    return slot < 0 ? NULL : &voices[slot];
}

static voice *
start(const mix_voice_params *p)
{
    voice *vc = grab_voice(p->priority);
    float pan = p->pan < -1 ? -1 : p->pan > 1 ? 1 : p->pan;

    if (vc == NULL)
        return NULL;
    memset(vc, 0, sizeof *vc);
    vc->active = 1;
    vc->bus = p->bus >= 0 && p->bus < BUS_COUNT ? p->bus : BUS_EFFECTS;
    vc->gain_l = p->gain * (1 - (pan > 0 ? pan : 0));
    vc->gain_r = p->gain * (1 + (pan < 0 ? pan : 0));
    vc->send = p->send < 0 ? 0 : p->send > 1 ? 1 : p->send;
    vc->delay = p->delay > 0 ? p->delay : 0;
    vc->priority = p->priority;
    if (p->lowpass_hz > 0 && p->lowpass_hz < RATE / 2) {
        vc->filtered = 1;
        dsp_onepole_set(&vc->lp_l, p->lowpass_hz, RATE);
        vc->lp_r = vc->lp_l;
    }
    return vc;
}

int
mix_play_sample(const mix_sample *s, const mix_voice_params *p)
{
    voice *vc;
    float pitch = p->pitch > 0 ? p->pitch : 1;

    if (s == NULL || s->data == NULL || s->frames < 1 || (vc = start(p)) == NULL)
        return 0;
    vc->smp = s;
    vc->step = (long)(pitch * 65536.0f + 0.5f);
    return 1;
}

void *
mix_play_gen(mix_gen_fn fn, const mix_voice_params *p)
{
    voice *vc;

    if (fn == NULL || (vc = start(p)) == NULL)
        return NULL;
    vc->gen = fn;
    return vc->state.bytes;
}

void
mix_set_source(int bus_id, mix_source_fn fn)
{
    if (bus_id >= 0 && bus_id < BUS_COUNT)
        buses[bus_id].source = fn;
}

void
mix_set_bus_gain(int bus_id, float gain, float seconds)
{
    bus *b;

    if (bus_id < 0 || bus_id >= BUS_COUNT)
        return;
    b = &buses[bus_id];
    if (gain < 0)
        gain = 0;
    if (gain == b->target)
        return;
    b->target = gain;
    if (seconds <= 0) {
        b->gain = gain;
        b->step = 0;
    } else
        b->step = (gain - b->gain) / (seconds * RATE);
}

float
mix_get_bus_gain(int bus_id)
{
    return bus_id >= 0 && bus_id < BUS_COUNT ? buses[bus_id].target : 0;
}

void
mix_set_room(float size_m, float decay_s, float predelay_s, float absorb_hz,
             float tilt, float glide_s, float level)
{
    if (!room_ready) {
        dsp_room_init(&room, RATE);
        room_ready = 1;
    }
    dsp_room_set(&room, size_m, decay_s, predelay_s, absorb_hz, tilt, glide_s);
    room_level = level < 0 ? 0 : level;
}

/* add one voice's next `frames` to its bus */
static void
render_voice(voice *vc, int frames)
{
    bus *b = &buses[vc->bus];
    float *dry = b->dry, *snd = b->send;
    int i = 0, n;

    if (vc->delay > 0) {                    /* scheduled for later */
        if (vc->delay >= frames) {
            vc->delay -= frames;
            return;
        }
        i = (int)vc->delay;
        vc->delay = 0;
    }
    if (vc->gen != NULL) {
        int i0 = i;
        n = frames - i0;
        if (!vc->gen(vc->state.bytes, gen_buf, n))
            vc->active = 0;                 /* this block is its last */
        for (; i < frames; i++) {
            float x = gen_buf[i - i0], xl = x, xr = x;
            if (vc->filtered) {
                xl = dsp_onepole_lp(&vc->lp_l, x);
                xr = xl;
            }
            dry[i * 2]     += xl * vc->gain_l;
            dry[i * 2 + 1] += xr * vc->gain_r;
            if (vc->send > 0) {
                snd[i * 2]     += xl * vc->gain_l * vc->send;
                snd[i * 2 + 1] += xr * vc->gain_r * vc->send;
            }
        }
        vc->age += n;
        return;
    }
    for (; i < frames; i++) {
        /* linear interpolation with a 12-bit fraction */
        long f = vc->pos, nf;
        float t = (float)(vc->frac >> 4) * (1.0f / 4096.0f), xl, xr;
        const short *s;
        if (f >= vc->smp->frames) {
            vc->active = 0;
            break;
        }
        nf = f + 1 < vc->smp->frames ? f + 1 : f;
        s = vc->smp->data;
        xl = (s[f * 2]     + (s[nf * 2]     - s[f * 2])     * t) * (1.0f / 32768.0f);
        xr = (s[f * 2 + 1] + (s[nf * 2 + 1] - s[f * 2 + 1]) * t) * (1.0f / 32768.0f);
        if (vc->filtered) {                 /* distance muffling */
            xl = dsp_onepole_lp(&vc->lp_l, xl);
            xr = dsp_onepole_lp(&vc->lp_r, xr);
        }
        xl *= vc->gain_l;
        xr *= vc->gain_r;
        dry[i * 2]     += xl;
        dry[i * 2 + 1] += xr;
        if (vc->send > 0) {
            snd[i * 2]     += xl * vc->send;
            snd[i * 2 + 1] += xr * vc->send;
        }
        vc->frac += vc->step;
        vc->pos  += vc->frac >> 16;
        vc->frac &= 0xFFFF;
        vc->age++;
    }
}

/*
 * The output stage: untouched up to 3/4 of full scale, then a tanh knee
 * that bends the rest under full scale instead of clipping.  Only a rare
 * pile-up (three blows landing at once over the music) ever reaches it.
 */
#define KNEE  24576.0f
#define KNEE_SPAN  (32767.0f - KNEE)

static short
soft_limit(float x)
{
    if (x > KNEE)
        x = KNEE + KNEE_SPAN * tanhf((x - KNEE) / KNEE_SPAN);
    else if (x < -KNEE)
        x = -KNEE - KNEE_SPAN * tanhf((-x - KNEE) / KNEE_SPAN);
    return (short)x;
}

void
mix_render(short *out, int frames, float master)
{
    int b, v, i, sending = 0;

    if (frames > MIX_CHUNK)
        frames = MIX_CHUNK;
    for (b = 0; b < BUS_COUNT; b++) {
        memset(buses[b].dry, 0, (size_t)frames * 2 * sizeof(float));
        memset(buses[b].send, 0, (size_t)frames * 2 * sizeof(float));
        if (buses[b].source != NULL)
            buses[b].source(buses[b].dry, buses[b].send, frames);
    }
    for (v = 0; v < MIX_VOICES; v++)
        if (voices[v].active)
            render_voice(&voices[v], frames);

    for (i = 0; i < frames; i++) {
        float l = 0, r = 0, sl = 0, sr = 0;
        for (b = 0; b < BUS_COUNT; b++) {
            bus *bs = &buses[b];
            if (bs->step != 0) {            /* gliding to a new gain */
                bs->gain += bs->step;
                if ((bs->step > 0 && bs->gain >= bs->target) ||
                    (bs->step < 0 && bs->gain <= bs->target)) {
                    bs->gain = bs->target;
                    bs->step = 0;
                }
            }
            l += bs->dry[i * 2] * bs->gain;
            r += bs->dry[i * 2 + 1] * bs->gain;
            sl += bs->send[i * 2] * bs->gain;
            sr += bs->send[i * 2 + 1] * bs->gain;
        }
        if (sl != 0 || sr != 0)
            sending = 1;
        if (room_quiet < (long)SND_RATE * 12 || sending) {  /* room rings on */
            float wl, wr;
            dsp_room_tick(&room, (sl + sr) * 0.5f, &wl, &wr);
            l += wl * room_level;
            r += wr * room_level;
        }
        l *= master * 32768.0f;
        r *= master * 32768.0f;
        out[i * 2]     = soft_limit(l);
        out[i * 2 + 1] = soft_limit(r);
    }
    room_quiet = sending ? 0 : room_quiet < (1L << 30) ? room_quiet + frames : room_quiet;
}
