#pragma once

#include <mutex>
#include <vector>

namespace gab {

// Thread-safe circular float buffer. One writer (the capture thread) and one
// reader (whatever thread polls GAB_GetLatestSamples) share it under a mutex;
// capture callbacks are infrequent (~every 10ms) so a plain mutex is fine -
// no need for anything lock-free here.
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity);

    void Write(const float* samples, size_t count);

    // Copies up to maxSamples of the most recently written, not-yet-read
    // samples into destination (oldest-first). Returns the number written.
    size_t ReadLatest(float* destination, size_t maxSamples);

private:
    std::mutex mutex_;
    std::vector<float> buffer_;
    size_t writePos_ = 0;
    size_t available_ = 0;
};

} // namespace gab
