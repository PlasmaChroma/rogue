/*
 * sound_win32.c -- waveOut audio device for the Rogue sound system.
 *
 * waveOut ships with every Windows version and needs only winmm.lib, so
 * this adds no third-party dependency.  A worker thread keeps NBUF small
 * buffers queued (~70 ms total latency) and refills each one from the
 * mixer as the device hands it back.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <string.h>
#include "sound_backend.h"

#ifdef _MSC_VER
#pragma comment(lib, "winmm.lib")
#endif

#define NBUF        4
#define BUF_FRAMES  768             /* ~17 ms at 44.1 kHz */

static HWAVEOUT          dev;
static HANDLE            thread, wake;
static volatile LONG     quitting;
static CRITICAL_SECTION  lock;
static WAVEHDR           hdr[NBUF];
static short             pcm[NBUF][BUF_FRAMES * SND_CHANNELS];
static snd_mix_fn        mixer;

static void
submit(int i)
{
    mixer(pcm[i], BUF_FRAMES);
    hdr[i].dwFlags &= ~WHDR_DONE;
    waveOutWrite(dev, &hdr[i], sizeof hdr[i]);
}

static DWORD WINAPI
audio_thread(LPVOID unused)
{
    int i;

    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    for (i = 0; i < NBUF; i++)
        submit(i);
    while (!quitting) {
        WaitForSingleObject(wake, 100);
        for (i = 0; i < NBUF && !quitting; i++)
            if (hdr[i].dwFlags & WHDR_DONE)
                submit(i);
    }
    return 0;
}

int
snd_backend_open(snd_mix_fn mix)
{
    WAVEFORMATEX wf;
    int i;

    ZeroMemory(&wf, sizeof wf);
    wf.wFormatTag      = WAVE_FORMAT_PCM;
    wf.nChannels       = SND_CHANNELS;
    wf.nSamplesPerSec  = SND_RATE;
    wf.wBitsPerSample  = 16;
    wf.nBlockAlign     = (WORD)(SND_CHANNELS * 2);
    wf.nAvgBytesPerSec = SND_RATE * wf.nBlockAlign;

    if ((wake = CreateEvent(NULL, FALSE, FALSE, NULL)) == NULL)
        return 0;
    if (waveOutOpen(&dev, WAVE_MAPPER, &wf, (DWORD_PTR)wake, 0,
                    CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        CloseHandle(wake);
        wake = NULL;
        return 0;
    }
    InitializeCriticalSection(&lock);
    mixer = mix;
    for (i = 0; i < NBUF; i++) {
        ZeroMemory(&hdr[i], sizeof hdr[i]);
        hdr[i].lpData = (LPSTR)pcm[i];
        hdr[i].dwBufferLength = sizeof pcm[i];
        waveOutPrepareHeader(dev, &hdr[i], sizeof hdr[i]);
    }
    quitting = 0;
    if ((thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL)) == NULL) {
        snd_backend_close();
        return 0;
    }
    return 1;
}

void
snd_backend_close(void)
{
    int i;

    if (dev == NULL)
        return;
    InterlockedExchange(&quitting, 1);
    if (thread != NULL) {
        SetEvent(wake);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        thread = NULL;
    }
    waveOutReset(dev);
    for (i = 0; i < NBUF; i++)
        waveOutUnprepareHeader(dev, &hdr[i], sizeof hdr[i]);
    waveOutClose(dev);
    dev = NULL;
    CloseHandle(wake);
    wake = NULL;
    DeleteCriticalSection(&lock);
}

void
snd_backend_lock(void)
{
    EnterCriticalSection(&lock);
}

void
snd_backend_unlock(void)
{
    LeaveCriticalSection(&lock);
}

unsigned long
snd_backend_millis(void)
{
    return (unsigned long)GetTickCount();
}

void
snd_backend_exe_dir(char *buf, int size)
{
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)size);
    char *slash;

    if (n == 0 || n >= (DWORD)size) {
        lstrcpynA(buf, ".", size);
        return;
    }
    slash = strrchr(buf, '\\');
    if (slash == NULL)
        lstrcpynA(buf, ".", size);
    else
        *slash = '\0';
}

#endif /* _WIN32 */
