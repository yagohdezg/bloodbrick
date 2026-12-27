// Writes what the default Windows microphone hears to standard output, as raw 16-bit mono sound at 16 kHz, until it is stopped.
#include <windows.h>
#include <mmsystem.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>

#define PARTS 4
#define SAMPLES 1600 // a tenth of a second

int main(void) {
    static short sound[PARTS][SAMPLES];
    static WAVEHDR part[PARTS];
    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0 };
    HWAVEIN mic;
    HANDLE ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    _setmode(_fileno(stdout), _O_BINARY);
    if (!ready || waveInOpen(&mic, WAVE_MAPPER, &format, (DWORD_PTR)ready, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        fputs("No microphone is available. Check that it is connected and that Windows lets desktop apps use it.\n", stderr);
        return 1;
    }
    for (int i = 0; i < PARTS; i++) {
        part[i].lpData = (LPSTR)sound[i];
        part[i].dwBufferLength = sizeof sound[i];
        waveInPrepareHeader(mic, &part[i], sizeof part[i]);
        waveInAddBuffer(mic, &part[i], sizeof part[i]);
    }
    waveInStart(mic);
    for (int i = 0;; i = (i + 1) % PARTS) {
        while (!(part[i].dwFlags & WHDR_DONE)) WaitForSingleObject(ready, INFINITE);
        if (fwrite(sound[i], 1, part[i].dwBytesRecorded, stdout) != part[i].dwBytesRecorded || fflush(stdout)) return 0;
        waveInAddBuffer(mic, &part[i], sizeof part[i]);
    }
}
