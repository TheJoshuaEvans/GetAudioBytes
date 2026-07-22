#include <stdio.h>
#include <math.h>
#include <windows.h>

#include "get_audio_bytes.h"

static void RunOneCycle(int cycleNumber) {
    printf("--- Cycle %d: GAB_Start() ---\n", cycleNumber);

    int startResult = GAB_Start();
    if (startResult != 0) {
        printf("FAILED to start. HRESULT=0x%08X\n", GAB_GetLastErrorCode());
        return;
    }

    printf("Started. SampleRate=%d Channels=%d\n", GAB_GetSampleRate(), GAB_GetChannelCount());

    float buffer[4096];
    for (int i = 0; i < 20; i++) {
        Sleep(200);

        int count = GAB_GetLatestSamples(buffer, 4096);
        unsigned int msSinceData = GAB_GetMillisecondsSinceLastData();

        double sumSquares = 0.0;
        for (int s = 0; s < count; s++) {
            sumSquares += (double)buffer[s] * (double)buffer[s];
        }
        double rms = count > 0 ? sqrt(sumSquares / count) : 0.0;

        printf("  samples=%-5d msSinceData=%-6u rms=%.5f\n", count, msSinceData, rms);
    }

    GAB_Stop();
    printf("Stopped cleanly.\n\n");
}

int main(void) {
    printf("GetAudioBytes console_test - play some system audio during this run.\n\n");

    for (int cycle = 1; cycle <= 3; cycle++) {
        RunOneCycle(cycle);
    }

    printf("Done. If rms stayed near 0.00000 throughout, no audio was captured -\n");
    printf("make sure something was actually playing through the default output device.\n");
    return 0;
}
