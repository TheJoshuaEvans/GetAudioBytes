#include "get_audio_bytes.h"

#include "wasapi_loopback_capture.h"

namespace {
// Single global capture instance - this library is deliberately scoped to
// "capture the one default output device," not a multi-session API.
//
// Its destructor calls Stop(), which joins the capture thread, as a safety
// net if a caller forgets to call GAB_Stop(). That join is bounded to
// roughly 500ms (the capture loop's wait period), so it shouldn't hang, but
// running any blocking synchronization from a global object's destructor is
// inherently risky on Windows: for a DLL, that destructor can run during
// DLL_PROCESS_DETACH, where blocking on another thread is documented as
// unsafe (loader-lock deadlock risk if that thread touches COM/other DLLs).
// Don't rely on this - callers must call GAB_Stop() explicitly before the
// process exits or the DLL is unloaded.
gab::WasapiLoopbackCapture g_capture;
}

extern "C" {

GAB_API int GAB_Start(void) {
    return g_capture.Start();
}

GAB_API void GAB_Stop(void) {
    g_capture.Stop();
}

GAB_API int GAB_GetLatestSamples(float* buffer, int maxSamples) {
    if (!buffer || maxSamples <= 0) return 0;
    return static_cast<int>(g_capture.GetLatestSamples(buffer, static_cast<size_t>(maxSamples)));
}

GAB_API int GAB_DrainSamples(float* buffer, int maxSamples) {
    if (!buffer || maxSamples <= 0) return 0;
    return static_cast<int>(g_capture.DrainSamples(buffer, static_cast<size_t>(maxSamples)));
}

GAB_API int GAB_GetSampleRate(void) {
    return g_capture.GetSampleRate();
}

GAB_API int GAB_GetChannelCount(void) {
    return g_capture.GetChannelCount();
}

GAB_API unsigned int GAB_GetMillisecondsSinceLastData(void) {
    return g_capture.GetMillisecondsSinceLastData();
}

GAB_API unsigned int GAB_GetLastErrorCode(void) {
    return g_capture.GetLastErrorCode();
}

} // extern "C"
