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
 *     snd_demo render <sound-dir> <out.wav>          render a scripted game
 *         session (every event, fights and live strikes on each depth, then
 *         death) through the full mixer into a WAV file, with no audio
 *         device; prints the levels of each part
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

/* WAV header for `frames` stereo 16-bit frames; NULL on failure */
static FILE *
wav_open(const char *path, long frames)
{
    FILE *fp = fopen(path, "wb");

    if (fp == NULL) {
        perror(path);
        return NULL;
    }
    fwrite("RIFF", 1, 4, fp); put32(fp, 36 + (unsigned long)frames * 4);
    fwrite("WAVEfmt ", 1, 8, fp); put32(fp, 16);
    put16(fp, 1); put16(fp, 2); put32(fp, SND_RATE); put32(fp, SND_RATE * 4UL);
    put16(fp, 4); put16(fp, 16);
    fwrite("data", 1, 4, fp); put32(fp, (unsigned long)frames * 4);
    return fp;
}

/* levels of one stretch of output */
typedef struct { long peak; double sq; long frames, clipped; } levels;

static void
measure(levels *lv, const short *buf, int frames)
{
    int i;

    for (i = 0; i < frames * 2; i++) {
        long a = buf[i] < 0 ? -(long)buf[i] : buf[i];
        if (a > lv->peak)
            lv->peak = a;
        if (a >= 32767)
            lv->clipped++;
        lv->sq += (double)buf[i] * buf[i];
    }
    lv->frames += frames;
}

static void
print_levels(const char *name, levels *lv)
{
    printf("  %-16s peak %6ld  rms %7.0f%s\n", name, lv->peak,
           lv->frames ? sqrt(lv->sq / (2.0 * lv->frames)) : 0.0,
           lv->clipped ? "  CLIPS" : "");
    memset(lv, 0, sizeof *lv);
}

/* offline: run the music engine for each mood, write it to a WAV file */
static int
music_wav(const char *path, int secs, int style, int fight)
{
    static float dry[1024 * 2], send[1024 * 2];
    static short buf[1024 * 2];
    static const char *const names[] = { "title", "shallow", "deep", "abyss", "depths", "fadeout" };
    static const int order[] = { MUSIC_TITLE, 0, 1, 2, 3, -1 };
    long frames = (long)secs * SND_RATE, done, total = 5 * frames + 4L * SND_RATE;
    FILE *fp = wav_open(path, total);
    levels lv;
    int idx, i;
    clock_t t0 = clock();

    if (fp == NULL)
        return 1;
    memset(&lv, 0, sizeof lv);
    music_reset(12345);
    music_set_style(style);
    music_set_fight(fight);
    for (idx = 0; idx <= 5; idx++) {
        long len = idx < 5 ? frames : 4L * SND_RATE;
        music_set_mood(order[idx]);
        for (done = 0; done < len; done += 1024) {
            int n = len - done < 1024 ? (int)(len - done) : 1024;
            memset(dry, 0, sizeof dry);
            music_render(dry, send, n);
            for (i = 0; i < n * 2; i++) {
                float v = dry[i] * 0.8f * 32768.0f;    /* default master volume */
                buf[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            measure(&lv, buf, n);
            fwrite(buf, sizeof(short), (size_t)n * 2, fp);
        }
        print_levels(names[idx], &lv);
    }
    fclose(fp);
    printf("wrote %s (%s%s): %.0f s of audio in %.2f s CPU\n", path,
           style == MUSIC_STYLE_GRITTY ? "gritty" : "original",
           fight ? ", fight" : "",
           (double)total / SND_RATE,
           (double)(clock() - t0) / CLOCKS_PER_SEC);
    return 0;
}

/* offline: a scripted session through snd_init_offline / snd_render */
static FILE  *render_fp;
static levels render_lv;
static long   render_total;

static void
render_for(double secs)
{
    static short buf[512 * 2];
    long n = (long)(secs * SND_RATE);

    while (n > 0) {
        int k = n > 512 ? 512 : (int)n;
        snd_render(buf, k);
        measure(&render_lv, buf, k);
        fwrite(buf, sizeof(short), (size_t)k * 2, render_fp);
        n -= k;
        render_total += k;
    }
}

static int
render_session(const char *dir, const char *path)
{
    static const int depths[] = { 1, 8, 15, 22 };
    char name[32];
    clock_t t0 = clock();
    int ev, d, i;

    if (!snd_init_offline(dir) || (render_fp = wav_open(path, 0)) == NULL)
        return 1;
    for (ev = 0; ev < SND_COUNT; ev++) {
        snd_play((snd_event)ev);
        render_for(ev >= SND_DEATH ? 1.9 : 0.7);
    }
    print_levels("every event", &render_lv);
    for (d = 0; d < 4; d++) {
        snd_ambience(depths[d]);
        snd_play(SND_STAIRS);
        render_for(3);
        for (i = 0; i < 4; i++) {           /* a fight: blows a beat apart */
            /* ...moving through a corridor, a small room, a hall, a maze */
            static const int kinds[4] = { SND_SPACE_CORRIDOR, SND_SPACE_ROOM,
                                          SND_SPACE_ROOM, SND_SPACE_MAZE };
            static const int widths[4] = { 0, 6, 25, 0 }, heights[4] = { 0, 4, 7, 0 };
            snd_room((snd_space)kinds[i], widths[i], heights[i]);
            /* as the game does it: each landed blow arms a strike first --
               a sword on an orc's hide, then an orc's blow on chain mail */
            snd_arm_strike(SND_BODY_DRUM, 240.0f / (1 + 5 * 0.35f), 0.22f, 5500, 0.75f);
            snd_play(SND_PLAYER_HIT);
            snd_play(SND_MONSTER_MISS);
            snd_arm_strike(SND_BODY_PLATE, 1300, 0.28f, 1150, 0.65f);
            snd_play(SND_MONSTER_HIT);
            snd_threat(1);                  /* a turn, the monster in sight */
            render_for(1.2);
            /* live strikes: a blade on a shield, a club on a hide */
            snd_strike(SND_BODY_PLATE, 420.0f + 60.0f * i, 0.6f, 5000, 0.5f, -30);
            render_for(0.4);
            snd_strike(SND_BODY_DRUM, 110.0f, 0.3f, 900, 0.7f, 30);
            render_for(1.4);
        }
        snd_play(SND_MONSTER_DIE);
        snd_play(SND_GOLD);
        for (i = 0; i < 8; i++) {           /* turns with nothing in sight */
            snd_threat(0);
            render_for(1);
        }
        sprintf(name, "depth %d", depths[d]);
        print_levels(name, &render_lv);
    }
    snd_ambience(0);
    snd_play(SND_DEATH);
    render_for(5);
    print_levels("death, fade out", &render_lv);
    snd_shutdown();
    /* now that the length is known, fix up the header */
    fseek(render_fp, 4, SEEK_SET);
    put32(render_fp, 36 + (unsigned long)render_total * 4);
    fseek(render_fp, 40, SEEK_SET);
    put32(render_fp, (unsigned long)render_total * 4);
    fclose(render_fp);
    printf("wrote %s: %.0f s of audio in %.2f s CPU\n", path,
           (double)render_total / SND_RATE, (double)(clock() - t0) / CLOCKS_PER_SEC);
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
    if (argc > 2 && strcmp(argv[1], "musicwav") == 0) {
        int secs = argc > 3 ? atoi(argv[3]) : 45;
        int st = argc > 4 && strcmp(argv[4], "gritty") == 0 ? MUSIC_STYLE_GRITTY : MUSIC_STYLE_ORIGINAL;
        int ft = argc > 5 && strcmp(argv[5], "fight") == 0;
        return music_wav(argv[2], secs, st, ft);
    }
    if (argc > 3 && strcmp(argv[1], "render") == 0)
        return render_session(argv[2], argv[3]);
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
