/*
 * mixer.h -- the sound module's float mixer: voices, buses and a shared
 * room reverb.  Internal to the sound module (sound.c drives it).
 *
 *   voices ──► bus (effects | ambience | music) ──► bus gain ──► master
 *        └─ send ─► room reverb ──────────────────────────────────┘
 *
 * A voice is either a sample (stepped with pitch, like a tape) or a
 * generator: a function that synthesizes it live (e.g. a modal strike),
 * so a sound can be shaped per event instead of read from a file.
 * Every voice has gain, pan, an optional lowpass (distance), a start
 * delay and a send amount to the room reverb.  A bus can also have a
 * source: a function that renders a continuous stream into it (the
 * ambience beds, the music).  Bus gains glide to new values, so a
 * volume change or a duck never clicks.  The send is taken after the
 * bus gain, so turning a bus down also turns down its reverb.
 *
 * Everything here runs on the audio thread or is called with
 * snd_backend_lock held.
 */
#ifndef ROGUE_MIXER_H
#define ROGUE_MIXER_H

#define MIX_CHUNK      2048     /* most frames per mix_render call */
#define MIX_VOICES     24
#define MIX_GEN_STATE  1024     /* bytes of state a generator may use */

enum { BUS_EFFECTS, BUS_AMBIENCE, BUS_MUSIC, BUS_COUNT };

typedef struct {
    short *data;                /* interleaved stereo frames, SND_RATE */
    long   frames;
} mix_sample;

/*
 * A generator writes `frames` mono samples (-1..1) to out and returns
 * nonzero while it still has more to play; returning 0 frees the voice.
 */
typedef int (*mix_gen_fn)(void *state, float *out, int frames);

/* Fills the bus's dry (stereo) and send (stereo) buffers; both start at 0. */
typedef void (*mix_source_fn)(float *dry, float *send, int frames);

typedef struct {
    int    bus;                 /* BUS_* */
    float  gain;                /* linear, 1 = as recorded */
    float  pan;                 /* -1 left .. 1 right (balance) */
    float  pitch;               /* samples: playback rate, 1 = as recorded */
    float  lowpass_hz;          /* 0 = no filtering */
    float  send;                /* 0..1 of the voice into the room reverb */
    long   delay;               /* frames of silence before it starts */
    int    priority;            /* higher steals voices from lower */
} mix_voice_params;

void  mix_reset(void);                      /* silence every voice and tail */
/* both return 0 if every voice is busy with higher-priority sounds */
int   mix_play_sample(const mix_sample *s, const mix_voice_params *p);
/* returns the generator's state (zeroed, MIX_GEN_STATE bytes) to fill in */
void *mix_play_gen(mix_gen_fn fn, const mix_voice_params *p);

void  mix_set_source(int bus, mix_source_fn fn);
/* glide the bus gain (linear) to `gain` over `seconds` */
void  mix_set_bus_gain(int bus, float gain, float seconds);
float mix_get_bus_gain(int bus);
/*
 * The room reverb (dsp_room): mean free path in metres, T60 seconds,
 * pre-delay seconds, absorb Hz, tilt -1..1, glide seconds; level is the
 * return's gain.
 */
void  mix_set_room(float size_m, float decay_s, float predelay_s, float absorb_hz,
                   float tilt, float glide_s, float level);

/* render `frames` (<= MIX_CHUNK) to 16-bit stereo, master gain 0..1 */
void  mix_render(short *out, int frames, float master);

#endif
