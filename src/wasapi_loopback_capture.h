#pragma once

#include <windows.h>
#include <atomic>
#include <mutex>
#include <thread>

#include "ring_buffer.h"

namespace gab {

// WASAPI loopback capture of the default render (output) device, running on
// its own dedicated thread. All COM/WASAPI calls stay entirely inside this
// thread - callers only ever touch plain ints/floats.
class WasapiLoopbackCapture {
public:
    WasapiLoopbackCapture();
    ~WasapiLoopbackCapture();

    WasapiLoopbackCapture(const WasapiLoopbackCapture&) = delete;
    WasapiLoopbackCapture& operator=(const WasapiLoopbackCapture&) = delete;

    // Starts the capture thread and blocks until it's confirmed running or
    // failed. Returns 0 on success, non-zero on failure (see GetLastErrorCode).
    // A no-op returning 0 if already capturing. Safe to call concurrently
    // with itself/Stop() from multiple threads - internally serialized. If a
    // previous Start() timed out but its WASAPI init call is still in
    // flight, this returns failure immediately (ERROR_BUSY) rather than
    // racing a second capture thread into existence.
    int Start();

    // Signals the capture thread to stop and joins it. Safe to call even if
    // not currently capturing, and safe to call concurrently with itself or
    // Start(). Note: if a previous Start() timed out while WASAPI init was
    // merely slow rather than hung, Stop() may block until that init call
    // finally returns - there's no way to cancel a COM call in flight.
    void Stop();

    size_t GetLatestSamples(float* destination, size_t maxSamples);
    size_t DrainSamples(float* destination, size_t maxSamples);

    int GetSampleRate() const { return sampleRate_.load(); }
    int GetChannelCount() const { return channelCount_.load(); }
    unsigned int GetMillisecondsSinceLastData() const;
    unsigned int GetLastErrorCode() const { return lastError_.load(); }

private:
    // ~2.7s at 48kHz stereo. Rounded down to a multiple of 24 - lcm(1,2,4,6,8)
    // - rather than a bare 1<<18: RingBuffer::Drain()/ReadLatest() cap their
    // returned count at capacity on overrun, and if that count isn't a whole
    // number of frames, an overrun would leave the drain cursor mid-frame,
    // silently swapping channel order for the rest of the stream on anything
    // other than a stereo device (e.g. a PC set to 5.1/7.1 output).
    static constexpr size_t kRingBufferCapacity = (1 << 18) / 24 * 24;

    void CaptureThreadMain();

    // Guards thread_/readyEvent_ against concurrent Start()/Stop() calls.
    // The capture thread itself never takes this lock - it only touches the
    // atomics below - so it can never deadlock against a caller blocked in
    // Stop().
    std::mutex controlMutex_;
    std::thread thread_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> capturing_{false};
    HANDLE readyEvent_ = nullptr;

    RingBuffer ringBuffer_{kRingBufferCapacity};
    std::atomic<int> sampleRate_{0};
    std::atomic<int> channelCount_{0};
    std::atomic<unsigned int> lastError_{0};
    std::atomic<ULONGLONG> lastDataTickMs_{0};
};

} // namespace gab
