#include "get_audio_bytes.h"

#include "wasapi_loopback_capture.h"

namespace {
// Single global capture instance - this library is deliberately scoped to
// "capture the one default output device," not a multi-session API.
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
