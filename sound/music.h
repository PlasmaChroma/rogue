/*
 * music.h -- procedural music, internal to the sound module.
 *
 * The composer and synthesizer run on the audio thread inside the mixer
 * (sound.c calls music_render with the backend lock held), so all of
 * these are called with that lock held.
 */
#ifndef ROGUE_MUSIC_H
#define ROGUE_MUSIC_H

void music_reset(unsigned long seed);
/* mood from dungeon depth: 0..3 = shallow/deep/abyss/depths, -1 = stop */
void music_set_mood(int mood);
/* add `frames` stereo frames into acc (16-bit scale), at volume 0..100 */
void music_render(long *acc, int frames, int volume);

#endif
