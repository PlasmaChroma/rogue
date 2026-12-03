/*
 * sound_null.c -- no-audio backend for platforms without one yet
 * (the Unix curses build).  snd_init() fails cleanly, so every snd_*
 * call in the game becomes a no-op.
 */
#ifndef _WIN32
#include <time.h>
#include "sound_backend.h"

int  snd_backend_open(snd_mix_fn mix) { (void)mix; return 0; }
void snd_backend_close(void) { }
void snd_backend_lock(void) { }
void snd_backend_unlock(void) { }
void snd_backend_exe_dir(char *buf, int size)
{
    if (size > 1) { buf[0] = '.'; buf[1] = '\0'; }
}
unsigned long snd_backend_millis(void)
{
    return (unsigned long)clock() * 1000UL / CLOCKS_PER_SEC;
}
#else
typedef int snd_null_unused;    /* ISO C forbids an empty translation unit */
#endif
