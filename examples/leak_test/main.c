// Proves repeated Start()/Stop() cycles don't grow the process's resource
// footprint - the concrete worry being tested is "the containing engine gets
// stuck forgetting and recreating capture sessions," which on this side of
// the P/Invoke boundary looks like many Start()/Stop() cycles in a row. A
// per-cycle leak (like the readyEvent_ HANDLE the self-heal path in Start()
// used to leak - see wasapi_loopback_capture.cpp) would show up as handle
// count climbing roughly linearly with cycle count; this measures the real
// OS handle count via GetProcessHandleCount() rather than reasoning about it
// in the abstract.
//
// Scope note: this exercises the common clean Start()->Stop()->Start() path,
// not the specific timed-out-then-self-resolved-then-retried interleaving
// the readyEvent_ fix targets - that one still can't be forced deterministically
// without either genuine multi-second WASAPI slowness or a test-only seam in
// production code (see the conversation this test came out of). What this
// does prove: ordinary session churn has a flat, constant resource cost, not
// one that grows with how many times it churns.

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

static DWORD HandleCount(void) {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

int main(void) {
    printf("GetAudioBytes leak_test - %d Start()/Stop() cycles must not grow the process's handle count.\n\n",
           20);

    const int kCycles = 20;
    // Tolerance absorbs incidental, one-off handles unrelated to capture
    // (e.g. COM lazily loading a DLL the first time some code path runs) -
    // what actually distinguishes a real per-cycle leak is growth that scales
    // *with* the cycle count, which a fixed tolerance across 20 cycles still
    // catches easily (a 1-handle-per-cycle leak would blow past this by
    // cycle 10).
    const LONG kToleranceHandles = 10;

    // Warm-up cycle: absorb genuine first-run cost (first CoCreateInstance()
    // loading a DLL, CRT lazily touching something, etc.) before establishing
    // the baseline, so that cost isn't mistaken for per-cycle growth.
    CHECK(GAB_Start() == 0);
    GAB_Stop();

    DWORD baseline = HandleCount();
    printf("Baseline handle count after warm-up cycle: %lu\n", (unsigned long)baseline);

    for (int i = 1; i <= kCycles; i++) {
        CHECK(GAB_Start() == 0);
        GAB_Stop();

        DWORD current = HandleCount();
        LONG delta = (LONG)current - (LONG)baseline;
        printf("  cycle %2d: handles=%lu (delta=%+ld)\n", i, (unsigned long)current, (long)delta);
        CHECK(delta <= kToleranceHandles);
    }

    DWORD final = HandleCount();
    printf("\nFinal handle count: %lu (baseline was %lu)\n", (unsigned long)final, (unsigned long)baseline);
    printf("No per-cycle handle growth detected across %d Start()/Stop() cycles.\n", kCycles);
    return 0;
}
