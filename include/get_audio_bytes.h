#ifndef GET_AUDIO_BYTES_H
#define GET_AUDIO_BYTES_H

#if defined(_WIN32)
    #if defined(GetAudioBytes_EXPORTS)
        #define GAB_API __declspec(dllexport)
    #else
        #define GAB_API __declspec(dllimport)
    #endif
#else
    #define GAB_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Starts capturing whatever is currently playing on the default Windows output
 * device (WASAPI loopback - system audio, not the microphone). Returns 0 on
 * success; on failure, returns a non-zero code and GAB_GetLastErrorCode()
 * holds the underlying HRESULT (or ERROR_BUSY if a previous GAB_Start() is
 * still starting up - see below). Calling this while already capturing is a
 * no-op that returns 0. Safe to call from multiple threads/concurrently.
 *
 * Self-heals from a prior session that ended on its own (e.g. the default
 * device changed/disappeared, or another app grabbed exclusive mode) without
 * anyone calling GAB_Stop() first - this call detects that the old capture
 * thread has already exited and quietly cleans up before starting fresh, so
 * a caller that lost track of a previous session (e.g. Unity regenerating
 * its managed wrapper across a domain reload) doesn't need to know to call
 * GAB_Stop() to recover. ERROR_BUSY is reserved for a previous GAB_Start()
 * that's still genuinely in flight. */
GAB_API int GAB_Start(void);

/* Stops capturing and releases the underlying audio device. Safe to call
 * even if not currently capturing, and safe to call concurrently with
 * itself or GAB_Start(). Call this explicitly before your process exits or
 * unloads this DLL - don't rely on process/DLL teardown to do it for you,
 * since that can run at a point where blocking on another thread is
 * unsafe. */
GAB_API void GAB_Stop(void);

/* Copies the most recent up-to-maxSamples interleaved float samples
 * (oldest-first, at GAB_GetChannelCount() channels per frame) into buffer.
 * This is a peek, not a drain - repeated calls return overlapping windows of
 * whatever has most recently arrived, which is what callers doing fixed-size
 * FFT windows want. Returns the number of samples actually written - fewer
 * than maxSamples (possibly 0) if capture hasn't accumulated that much
 * history yet, or if not currently capturing. Use
 * GAB_GetMillisecondsSinceLastData() to detect a silent/stalled source,
 * since a peek alone can't distinguish "quiet" from "stopped". */
GAB_API int GAB_GetLatestSamples(float* buffer, int maxSamples);

/* Copies up to maxSamples interleaved float samples (oldest-first, at
 * GAB_GetChannelCount() channels per frame) into buffer, advancing an
 * internal read cursor so each sample is returned exactly once across calls
 * - a true consuming read, independent of GAB_GetLatestSamples()'s peek.
 * Intended for callers streaming continuous playback (e.g. feeding a Unity
 * AudioClip's PCMReaderCallback) rather than taking fixed-size FFT
 * snapshots. Returns the number of samples actually written - fewer than
 * maxSamples (possibly 0) if capture hasn't produced that much new data yet,
 * or if not currently capturing; callers should zero-fill the remainder
 * rather than leaving it stale. If the caller falls behind by more than the
 * capture's internal buffer capacity, the backlog is dropped rather than
 * ever replaying stale or overwritten samples. */
GAB_API int GAB_DrainSamples(float* buffer, int maxSamples);

/* Sample rate and channel count of the capture format, valid once GAB_Start()
 * has succeeded. Both return 0 if not currently capturing. */
GAB_API int GAB_GetSampleRate(void);
GAB_API int GAB_GetChannelCount(void);

/* Milliseconds since the capture thread last received audio data. WASAPI
 * loopback simply stops delivering packets when the output device goes
 * idle/silent, so this is how callers tell "quiet" apart from "stalled".
 * Returns a large sentinel value if not currently capturing or no data has
 * arrived yet. */
GAB_API unsigned int GAB_GetMillisecondsSinceLastData(void);

/* HRESULT of the most recent internal failure, for diagnostics. */
GAB_API unsigned int GAB_GetLastErrorCode(void);

#ifdef __cplusplus
}
#endif

#endif /* GET_AUDIO_BYTES_H */
