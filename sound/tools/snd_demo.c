/*
 * snd_demo.c -- console test bench for the sound module.
 *
 *     snd_demo <sound-dir>            play every event once, in order
 *     snd_demo <sound-dir> fight      simulate a busy fight (mixing, rate limit)
 *     snd_demo <sound-dir> <event>    play one event, e.g. "gold"
 *     snd_demo <sound-dir> check      load only; report what was found
 *     snd_demo <sound-dir> descend [secs-per-tier]   tour ambience tiers
 *     snd_demo <sound-dir> amb <depth> [secs]        hold one depth
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sound.h"

#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include <unistd.h>
#define sleep_ms(ms) usleep((ms) * 1000)
#endif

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
