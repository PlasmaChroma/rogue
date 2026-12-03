/*
 * snd_demo.c -- console test bench for the sound module.
 *
 *     snd_demo <sound-dir>            play every event once, in order
 *     snd_demo <sound-dir> fight      simulate a busy fight (mixing, rate limit)
 *     snd_demo <sound-dir> <event>    play one event, e.g. "gold"
 *     snd_demo <sound-dir> check      load only; report what was found
 *     snd_demo <sound-dir> descend [secs-per-tier]   tour ambience tiers
 *     snd_demo <sound-dir> amb <depth> [secs]        hold one depth
 *     snd_demo <sound-dir> silent [secs]             soak test at volume 0
 *     snd_demo musicwav <out.wav> [secs-per-mood]    render the music for
 *         each depth mood into a WAV file (no audio device; prints levels)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "../sound.h"
#include "../sound_backend.h"
#include "../music.h"

#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include <unistd.h>
#define sleep_ms(ms) usleep((ms) * 1000)
#endif

static void
put16(FILE *fp, unsigned v) { fputc((int)(v & 255), fp); fputc((int)((v >> 8) & 255), fp); }
static void
put32(FILE *fp, unsigned long v) { put16(fp, (unsigned)(v & 0xFFFF)); put16(fp, (unsigned)(v >> 16)); }

/* offline: run the music engine for each mood, write it to a WAV file */
static int
music_wav(const char *path, int secs)
{
    static long acc[1024 * 2];
    static const char *const names[] = { "shallow", "deep", "abyss", "depths", "fadeout" };
    FILE *fp = fopen(path, "wb");
    long frames = (long)secs * SND_RATE, done, total = 4 * frames + 4L * SND_RATE;
    int mood, i;
    clock_t t0 = clock();

    if (fp == NULL) {
        perror(path);
        return 1;
    }
    fwrite("RIFF", 1, 4, fp); put32(fp, 36 + (unsigned long)total * 4);
    fwrite("WAVEfmt ", 1, 8, fp); put32(fp, 16);
    put16(fp, 1); put16(fp, 2); put32(fp, SND_RATE); put32(fp, SND_RATE * 4UL);
    put16(fp, 4); put16(fp, 16);
    fwrite("data", 1, 4, fp); put32(fp, (unsigned long)total * 4);
    music_reset(12345);
    for (mood = 0; mood <= 4; mood++) {
        long peak = 0, len = mood < 4 ? frames : 4L * SND_RATE;
        double sq = 0;
        music_set_mood(mood < 4 ? mood : -1);       /* last: fade out */
        for (done = 0; done < len; done += 1024) {
            int n = len - done < 1024 ? (int)(len - done) : 1024;
            memset(acc, 0, sizeof acc);
            music_render(acc, n, 100);
            for (i = 0; i < n * 2; i++) {
                long v = acc[i] * 80 / 100;         /* default master volume */
                long a = v < 0 ? -v : v;
                if (a > peak) peak = a;
                sq += (double)v * v;
                v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
                put16(fp, (unsigned)(short)v & 0xFFFF);
            }
        }
        printf("  %-8s peak %6ld  rms %7.0f%s\n",
               names[mood],
               peak, sqrt(sq / (2.0 * len)), peak > 32767 ? "  CLIPS" : "");
    }
    fclose(fp);
    printf("wrote %s: %.0f s of audio in %.2f s CPU\n", path, (double)total / SND_RATE,
           (double)(clock() - t0) / CLOCKS_PER_SEC);
    return 0;
}

static void
report(void)
{
    int ev, silent = 0;

    for (ev = 0; ev < SND_COUNT; ev++) {
        int n = snd_variant_count((snd_event)ev);
        printf("  %-13s %d variant%s\n", snd_event_name((snd_event)ev), n,
               n == 1 ? "" : "s");
        if (n == 0)
            silent++;
    }
    printf("%d of %d events have no sound\n", silent, SND_COUNT);
}

int
main(int argc, char **argv)
{
    int ev, i;
    const char *mode = argc > 2 ? argv[2] : "all";

    setvbuf(stdout, NULL, _IONBF, 0);       /* keep progress visible in pipes */
    if (argc > 2 && strcmp(argv[1], "musicwav") == 0)
        return music_wav(argv[2], argc > 3 ? atoi(argv[3]) : 45);
    if (argc < 2) {
        fprintf(stderr, "usage: %s <sound-dir> [all|fight|check|descend [s]|amb <depth> [s]|<event>]\n",
                argv[0]);
        return 2;
    }
    /* "--default" uses the game's own search list (sounds\ beside the exe) */
    if (!(strcmp(argv[1], "--default") == 0 ? snd_init_default() : snd_init(argv[1]))) {
        printf("audio unavailable (no device, or no .wav files in %s)\n", argv[1]);
        report();
        return 1;
    }
    report();

    if (strcmp(mode, "check") == 0) {
        /* nothing more */
    } else if (strcmp(mode, "all") == 0) {
        for (ev = 0; ev < SND_COUNT; ev++) {
            printf("> %s\n", snd_event_name((snd_event)ev));
            snd_play((snd_event)ev);
            sleep_ms(ev >= SND_DEATH ? 1900 : 700);
        }
    } else if (strcmp(mode, "fight") == 0) {
        /* exchanges of blows a few ms apart, as the game emits them */
        static const snd_event seq[] = {
            SND_PLAYER_HIT, SND_MONSTER_MISS, SND_PLAYER_MISS, SND_MONSTER_HIT,
            SND_PLAYER_CRIT, SND_MONSTER_HIT, SND_PLAYER_HIT, SND_MONSTER_DIE,
            SND_GOLD
        };
        for (i = 0; i < 3; i++) {
            size_t k;
            for (k = 0; k < sizeof seq / sizeof seq[0]; k++) {
                snd_play(seq[k]);
                snd_play(seq[k]);          /* duplicate: should be rate-limited */
                sleep_ms(k % 2 ? 260 : 15);
            }
            sleep_ms(400);
        }
    } else if (strcmp(mode, "descend") == 0) {
        /* tour the four ambience tiers, with a little action on each */
        static const int depths[] = { 1, 8, 15, 22 };
        int secs = argc > 3 ? atoi(argv[3]) : 15;
        for (i = 0; i < 4; i++) {
            printf("> level %d\n", depths[i]);
            snd_play(SND_STAIRS);
            snd_ambience(depths[i]);
            sleep_ms(secs * 500);
            snd_play(SND_PLAYER_HIT);
            sleep_ms(secs * 500);
        }
        printf("> death (ambience fades out)\n");
        snd_ambience(0);
        snd_play(SND_DEATH);
        sleep_ms(3500);
    } else if (strcmp(mode, "silent") == 0) {
        /* master volume 0: the mixer and ambience scheduler run for real,
           but nothing reaches the speakers -- a crash/soak test */
        int secs = argc > 3 ? atoi(argv[3]) : 60;
        snd_set_volume(0);
        for (i = 0; i < secs; i++) {
            snd_ambience(1 + (i / 5) % 24);     /* walk the tiers */
            sleep_ms(1000);
        }
        snd_ambience(0);
        printf("silent soak: %d s ok\n", secs);
    } else if (strcmp(mode, "amb") == 0) {
        int depth = argc > 3 ? atoi(argv[3]) : 1;
        int secs = argc > 4 ? atoi(argv[4]) : 30;
        printf("> ambience at depth %d for %d s\n", depth, secs);
        snd_ambience(depth);
        sleep_ms(secs * 1000);
        snd_ambience(0);
        sleep_ms(3200);
    } else {
        for (ev = 0; ev < SND_COUNT; ev++)
            if (strcmp(mode, snd_event_name((snd_event)ev)) == 0)
                break;
        if (ev == SND_COUNT) {
            fprintf(stderr, "unknown event '%s'\n", mode);
            snd_shutdown();
            return 2;
        }
        snd_play((snd_event)ev);
        sleep_ms(2000);
    }
    sleep_ms(300);
    snd_shutdown();
    return 0;
}
