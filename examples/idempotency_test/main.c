// Proves GAB_Start()/GAB_Stop() are idempotent through the real public API -
// the same P/Invoke surface Unity calls - rather than just asserting it.
// Repeated Start() while already capturing, and repeated Stop() while
// already stopped, must both be true no-ops: same result, no re-running the
// real (slow, blocking) init/teardown work. A hand-rolled CHECK is used
// instead of <assert.h> since assert() compiles to nothing under MSVC's
// Release config (the one actually built/run), which would silently stop
// checking anything.
//
// Not covered here: recovering after a session dies on its own mid-capture
// (device change, another app stealing exclusive mode, etc.) - the fix for
// that (see wasapi_loopback_capture.cpp's Start()) was instead proven at the
// mechanism level with a standalone repro, since reproducing it live would
// mean actually killing the machine's default audio device mid-run.

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#include "get_audio_bytes.h"

static void Check(int condition, const char* expr, const char* file, int line) {
    if (condition) return;
    fprintf(stderr, "CHECK FAILED: %s (%s:%d)\n", expr, file, line);
    exit(1);
}
#define CHECK(cond) Check((cond), #cond, __FILE__, __LINE__)

int main(void) {
    printf("GetAudioBytes idempotency_test\n\n");

    // A no-op call should return in well under this - real init/teardown
    // involves WASAPI setup or joining the ~500ms capture-loop wait, so a
    // no-op finishing under 50ms cleanly proves it skipped that work
    // entirely rather than just happening to run fast.
    const ULONGLONG kNoOpBudgetMs = 50;

    printf("--- Start() #1 (real init) ---\n");
    ULONGLONG t0 = GetTickCount64();
    int r1 = GAB_Start();
    ULONGLONG elapsed1 = GetTickCount64() - t0;
    CHECK(r1 == 0);
    printf("  result=%d elapsed=%llums SampleRate=%d Channels=%d\n",
           r1, elapsed1, GAB_GetSampleRate(), GAB_GetChannelCount());

    printf("--- Start() #2 (should be a no-op) ---\n");
    t0 = GetTickCount64();
    int r2 = GAB_Start();
    ULONGLONG elapsed2 = GetTickCount64() - t0;
    CHECK(r2 == 0);
    CHECK(elapsed2 < kNoOpBudgetMs);
    printf("  result=%d elapsed=%llums (must be <%llums)\n", r2, elapsed2, kNoOpBudgetMs);

    printf("--- Start() #3, concurrently redundant (should also be a no-op) ---\n");
    t0 = GetTickCount64();
    int r3 = GAB_Start();
    ULONGLONG elapsed3 = GetTickCount64() - t0;
    CHECK(r3 == 0);
    CHECK(elapsed3 < kNoOpBudgetMs);
    printf("  result=%d elapsed=%llums (must be <%llums)\n", r3, elapsed3, kNoOpBudgetMs);

    printf("--- Stop() #1 (real teardown - joins the capture thread) ---\n");
    t0 = GetTickCount64();
    GAB_Stop();
    ULONGLONG elapsedStop1 = GetTickCount64() - t0;
    printf("  elapsed=%llums\n", elapsedStop1);

    printf("--- Stop() #2 (should be a no-op) ---\n");
    t0 = GetTickCount64();
    GAB_Stop();
    ULONGLONG elapsedStop2 = GetTickCount64() - t0;
    CHECK(elapsedStop2 < kNoOpBudgetMs);
    printf("  elapsed=%llums (must be <%llums)\n", elapsedStop2, kNoOpBudgetMs);

    printf("--- Start() #4, fresh restart after a clean Stop() ---\n");
    int r4 = GAB_Start();
    CHECK(r4 == 0);
    printf("  result=%d SampleRate=%d Channels=%d\n", r4, GAB_GetSampleRate(), GAB_GetChannelCount());

    GAB_Stop();

    printf("\nAll idempotency checks passed.\n");
    return 0;
}
