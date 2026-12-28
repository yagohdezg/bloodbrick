// Records what the default Windows microphone hears as raw 16-bit mono PCM at 16 kHz.
// The functions are called from Blood through `extern service MicFfi`.
// On other systems the same symbols exist as harmless stubs so every build links cleanly.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BB_PARTS 4
#define BB_SAMPLES 1600 // a tenth of a second
#define BB_ERROR_MAX 512

static SRWLOCK g_lock = SRWLOCK_INIT;
static HWAVEIN g_wave = NULL;
static HANDLE g_event = NULL;
static HANDLE g_thread = NULL;
static volatile LONG g_running = 0;
static volatile LONG g_stopping = 0;
static uint8_t *g_pcm = NULL;
static size_t g_len = 0;
static size_t g_cap = 0;
static char g_error[BB_ERROR_MAX];

static void set_error(const char *msg) {
    size_t n = strlen(msg);
    if (n >= BB_ERROR_MAX) n = BB_ERROR_MAX - 1;
    memcpy(g_error, msg, n);
    g_error[n] = '\0';
}

static void clear_error(void) { g_error[0] = '\0'; }

static int append_pcm(const void *data, size_t n) {
    if (n == 0) return 1;
    int ok = 1;
    AcquireSRWLockExclusive(&g_lock);
    if (g_len + n > g_cap) {
        size_t want = g_cap ? g_cap : 65536u;
        while (want < g_len + n) {
            if (want > ((size_t)-1) / 2) {
                want = g_len + n;
                break;
            }
            want *= 2;
        }
        uint8_t *next = (uint8_t *)realloc(g_pcm, want);
        if (!next) {
            ok = 0;
        } else {
            g_pcm = next;
            g_cap = want;
        }
    }
    if (ok) {
        memcpy(g_pcm + g_len, data, n);
        g_len += n;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

static DWORD WINAPI record_thread(LPVOID unused) {
    (void)unused;
    short *sound[BB_PARTS];
    WAVEHDR part[BB_PARTS];
    int queued[BB_PARTS];
    for (int i = 0; i < BB_PARTS; i++) {
        sound[i] = NULL;
        memset(&part[i], 0, sizeof part[i]);
        queued[i] = 0;
    }
    int failed = 0;
    for (int i = 0; i < BB_PARTS; i++) {
        sound[i] = (short *)calloc(BB_SAMPLES, sizeof(short));
        if (!sound[i]) {
            failed = 1;
            break;
        }
        part[i].lpData = (LPSTR)sound[i];
        part[i].dwBufferLength = (DWORD)(BB_SAMPLES * sizeof(short));
        if (waveInPrepareHeader(g_wave, &part[i], sizeof part[i]) != MMSYSERR_NOERROR) {
            failed = 1;
            break;
        }
        if (waveInAddBuffer(g_wave, &part[i], sizeof part[i]) != MMSYSERR_NOERROR) {
            failed = 1;
            break;
        }
        queued[i] = 1;
    }
    if (!failed && waveInStart(g_wave) != MMSYSERR_NOERROR) failed = 1;
    if (failed) {
        AcquireSRWLockExclusive(&g_lock);
        set_error("No microphone is available. Check that it is connected and that Windows lets desktop apps use it.");
        ReleaseSRWLockExclusive(&g_lock);
        InterlockedExchange(&g_running, 0);
        InterlockedExchange(&g_stopping, 1);
        for (int i = 0; i < BB_PARTS; i++) {
            if (sound[i]) {
                if (part[i].dwFlags & WHDR_PREPARED) waveInUnprepareHeader(g_wave, &part[i], sizeof part[i]);
                free(sound[i]);
            }
        }
        return 0;
    }
    while (InterlockedCompareExchange(&g_stopping, 0, 0) == 0) {
        WaitForSingleObject(g_event, 50);
        for (int i = 0; i < BB_PARTS; i++) {
            if (!queued[i] || !(part[i].dwFlags & WHDR_DONE)) continue;
            if (part[i].dwBytesRecorded > 0) {
                if (!append_pcm(sound[i], (size_t)part[i].dwBytesRecorded)) {
                    AcquireSRWLockExclusive(&g_lock);
                    set_error("Not enough memory to record the sound.");
                    ReleaseSRWLockExclusive(&g_lock);
                    InterlockedExchange(&g_stopping, 1);
                    queued[i] = 0;
                    break;
                }
            }
            part[i].dwFlags &= ~WHDR_DONE;
            part[i].dwBytesRecorded = 0;
            if (InterlockedCompareExchange(&g_stopping, 0, 0) == 0) {
                if (waveInAddBuffer(g_wave, &part[i], sizeof part[i]) != MMSYSERR_NOERROR) queued[i] = 0;
            } else {
                queued[i] = 0;
            }
        }
    }
    waveInStop(g_wave);
    waveInReset(g_wave);
    // After reset every queued buffer is returned as done; keep the sound it held.
    for (int i = 0; i < BB_PARTS; i++) {
        if (queued[i] && (part[i].dwFlags & WHDR_DONE) && part[i].dwBytesRecorded > 0) {
            (void)append_pcm(sound[i], (size_t)part[i].dwBytesRecorded);
        }
        queued[i] = 0;
    }
    for (int i = 0; i < BB_PARTS; i++) {
        if (sound[i]) {
            if (part[i].dwFlags & WHDR_PREPARED) waveInUnprepareHeader(g_wave, &part[i], sizeof part[i]);
            free(sound[i]);
        }
    }
    InterlockedExchange(&g_running, 0);
    return 0;
}

int32_t bb_mic_start(void) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_thread != NULL || g_running) {
        set_error("The microphone is already recording.");
        ReleaseSRWLockExclusive(&g_lock);
        return -1;
    }
    clear_error();
    free(g_pcm);
    g_pcm = NULL;
    g_len = 0;
    g_cap = 0;
    InterlockedExchange(&g_stopping, 0);
    InterlockedExchange(&g_running, 1);
    WAVEFORMATEX format;
    memset(&format, 0, sizeof format);
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = 16000;
    format.nAvgBytesPerSec = 32000;
    format.nBlockAlign = 2;
    format.wBitsPerSample = 16;
    format.cbSize = 0;
    g_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g_event) {
        InterlockedExchange(&g_running, 0);
        set_error("No microphone is available. Check that it is connected and that Windows lets desktop apps use it.");
        ReleaseSRWLockExclusive(&g_lock);
        return -1;
    }
    g_wave = NULL;
    if (waveInOpen(&g_wave, WAVE_MAPPER, &format, (DWORD_PTR)g_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR || !g_wave) {
        CloseHandle(g_event);
        g_event = NULL;
        InterlockedExchange(&g_running, 0);
        set_error("No microphone is available. Check that it is connected and that Windows lets desktop apps use it.");
        ReleaseSRWLockExclusive(&g_lock);
        return -1;
    }
    g_thread = CreateThread(NULL, 0, record_thread, NULL, 0, NULL);
    if (!g_thread) {
        waveInClose(g_wave);
        g_wave = NULL;
        CloseHandle(g_event);
        g_event = NULL;
        InterlockedExchange(&g_running, 0);
        set_error("The microphone could not be started.");
        ReleaseSRWLockExclusive(&g_lock);
        return -1;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return 0;
}

int32_t bb_mic_is_running(void) { return InterlockedCompareExchange(&g_running, 0, 0) != 0 ? 1 : 0; }

static size_t stop_capture(void) {
    AcquireSRWLockExclusive(&g_lock);
    InterlockedExchange(&g_stopping, 1);
    HANDLE event = g_event;
    HANDLE thread = g_thread;
    g_thread = NULL;
    ReleaseSRWLockExclusive(&g_lock);
    if (thread != NULL) {
        if (event != NULL) SetEvent(event);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    AcquireSRWLockExclusive(&g_lock);
    if (g_wave != NULL) {
        waveInClose(g_wave);
        g_wave = NULL;
    }
    if (g_event != NULL) {
        CloseHandle(g_event);
        g_event = NULL;
    }
    InterlockedExchange(&g_running, 0);
    size_t n = g_len;
    ReleaseSRWLockExclusive(&g_lock);
    return n;
}

uint64_t bb_mic_stop_len(void) { return (uint64_t)stop_capture(); }

uint64_t bb_mic_copy_and_clear(uint8_t *dst, uint64_t cap) {
    AcquireSRWLockExclusive(&g_lock);
    size_t n = g_len;
    if ((uint64_t)n > cap) n = (size_t)cap;
    if (dst == NULL) n = 0;
    if (n > 0) memcpy(dst, g_pcm, n);
    free(g_pcm);
    g_pcm = NULL;
    g_len = 0;
    g_cap = 0;
    ReleaseSRWLockExclusive(&g_lock);
    return (uint64_t)n;
}

void bb_mic_abort(void) {
    (void)stop_capture();
    AcquireSRWLockExclusive(&g_lock);
    free(g_pcm);
    g_pcm = NULL;
    g_len = 0;
    g_cap = 0;
    ReleaseSRWLockExclusive(&g_lock);
}

uint64_t bb_mic_last_error(uint8_t *dst, uint64_t cap) {
    AcquireSRWLockExclusive(&g_lock);
    size_t n = strlen(g_error);
    if ((uint64_t)n > cap) n = (size_t)cap;
    if (dst == NULL) n = 0;
    if (n > 0) memcpy(dst, g_error, n);
    ReleaseSRWLockExclusive(&g_lock);
    return (uint64_t)n;
}

#else

#include <stdint.h>
#include <string.h>

static const char *const STUB_ERROR = "The microphone is only available on Windows.";

int32_t bb_mic_start(void) { return -1; }

int32_t bb_mic_is_running(void) { return 0; }

uint64_t bb_mic_stop_len(void) { return 0; }

uint64_t bb_mic_copy_and_clear(uint8_t *dst, uint64_t cap) {
    (void)dst;
    (void)cap;
    return 0;
}

void bb_mic_abort(void) {}

uint64_t bb_mic_last_error(uint8_t *dst, uint64_t cap) {
    if (dst == NULL || cap == 0) return 0;
    size_t n = strlen(STUB_ERROR);
    if ((uint64_t)n > cap) n = (size_t)cap;
    memcpy(dst, STUB_ERROR, n);
    return (uint64_t)n;
}

#endif
