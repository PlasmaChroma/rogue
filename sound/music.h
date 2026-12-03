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
/* mood from dungeon depth: 0..3 = shallow/deep/abyss/depths, -1 = stop;
   MUSIC_TITLE for the title screen */
#define MUSIC_TITLE 4
void music_set_mood(int mood);
/*
 * 1 while there's a fight: the music steps up (harder drums, a shaker,
 * hotter pumping pads, faster chords) from the next beat, and steps back
 * down from a bar line once this is 0 again.
 */
void music_set_fight(int on);
/*
 * The music bus's source (mixer.h): add `frames` stereo frames (-1..1)
 * to dry.  The music has its own reverb, so it leaves send alone; its
 * volume is the bus gain.
 */
void music_render(float *dry, float *send, int frames);

#endif
