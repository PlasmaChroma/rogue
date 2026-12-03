/*
 * sound_backend.h -- the small contract between the portable mixer
 * (sound.c) and a platform audio device (sound_win32.c, sound_null.c).
 *
 * The backend owns a device that pulls interleaved stereo signed 16-bit
 * frames at SND_RATE by calling the mixer callback from its own thread.
 * snd_backend_lock/unlock guard state shared with that thread.
 */
#ifndef ROGUE_SOUND_BACKEND_H
#define ROGUE_SOUND_BACKEND_H

#define SND_RATE      44100
#define SND_CHANNELS  2

typedef void (*snd_mix_fn)(short *out, int frames);

int  snd_backend_open(snd_mix_fn mix);   /* 1 on success */
void snd_backend_close(void);
void snd_backend_lock(void);
void snd_backend_unlock(void);
unsigned long snd_backend_millis(void);  /* monotonic ms, for rate limiting */
/* folder holding the running executable, no trailing slash; "." if unknown */
void snd_backend_exe_dir(char *buf, int size);

#endif
