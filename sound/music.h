/*
 * music.h -- procedural music, internal to the sound module.
 *
 * The composer and synthesizer run on the audio thread inside the mixer
 * (mixer.c calls music_render with the backend lock held), so all of
 * these are called with that lock held.
 */
#ifndef ROGUE_MUSIC_H
#define ROGUE_MUSIC_H

/* outside the audio thread: (re)starts the composer; the first call
   creates the singing bowls */
void music_reset(unsigned long seed);
/* outside the audio thread, once it has stopped: frees the bowls */
void music_free(void);
/* mood from dungeon depth: 0..3 = shallow/deep/abyss/depths, -1 = stop */
void music_set_mood(int mood);
/*
 * The music bus's source (mixer.h): add `frames` stereo frames (-1..1)
 * to dry.  The music has its own reverb, so it leaves send alone; its
 * volume is the bus gain.
 */
void music_render(float *dry, float *send, int frames);

#endif
