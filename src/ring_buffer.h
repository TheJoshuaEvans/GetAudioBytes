#pragma once

#include <mutex>
#include <vector>

namespace gab {

// Thread-safe circular float buffer. One writer (the capture thread) and up
// to two independent readers - a peek reader and a drain reader, see below -
// share it under a mutex; capture callbacks are infrequent (~every 10ms) so
// a plain mutex is fine - no need for anything lock-free here.
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity);

    void Write(const float* samples, size_t count);

    // Copies up to maxSamples of the most recently written, not-yet-read
    // samples into destination (oldest-first). Returns the number written.
    // This is a peek, not a drain - repeated calls return overlapping
    // windows of whatever has most recently arrived, independent of the
    // Drain() cursor below.
    size_t ReadLatest(float* destination, size_t maxSamples);

    // Copies up to maxSamples samples into destination (oldest-first),
    // advancing its own read cursor so each sample is returned exactly once
    // across calls - a true consuming read, independent of ReadLatest()'s
    // peek. Returns the number actually available (may be less than
    // maxSamples, including 0, if the writer hasn't produced that much new
    // data yet). If the caller falls behind by more than the buffer's
    // capacity, the backlog is dropped (cursor snaps forward) rather than
    // ever replaying stale or overwritten samples.
    size_t Drain(float* destination, size_t maxSamples);

    // Discards all buffered data and rewinds both read cursors, without
    // touching capacity. For starting a new capture session clean - old
    // samples sitting in the buffer from a previous session shouldn't leak
    // into ReadLatest()/Drain() calls made after that session ended.
    void Reset();

private:
    std::mutex mutex_;
    std::vector<float> buffer_;
    size_t writePos_ = 0;
    size_t available_ = 0;

    size_t readPos_ = 0;
    size_t unreadForDrain_ = 0;
};

} // namespace gab
