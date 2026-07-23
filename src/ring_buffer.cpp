#include "ring_buffer.h"

#include <algorithm>

namespace gab {

RingBuffer::RingBuffer(size_t capacity) : buffer_(capacity, 0.0f) {}

void RingBuffer::Write(const float* samples, size_t count) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t capacity = buffer_.size();

    // If the caller handed us more samples than the buffer can hold, only
    // the tail (most recent) portion matters - older samples would be
    // overwritten again before anyone could read them anyway.
    if (count > capacity) {
        samples += (count - capacity);
        count = capacity;
    }

    for (size_t i = 0; i < count; ++i) {
        buffer_[writePos_] = samples[i];
        writePos_ = (writePos_ + 1) % capacity;
    }

    available_ = std::min(available_ + count, capacity);

    // Drain-side overrun: if this write would push unread-for-drain past
    // capacity, the oldest undrained samples just got overwritten above -
    // snap the drain cursor forward so Drain() never reads stale/overwritten
    // data. Same clamp available_ gets above, applied to the drain cursor.
    if (unreadForDrain_ + count > capacity) {
        readPos_ = writePos_;
        unreadForDrain_ = capacity;
    } else {
        unreadForDrain_ += count;
    }
}

size_t RingBuffer::ReadLatest(float* destination, size_t maxSamples) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t capacity = buffer_.size();
    const size_t count = std::min({maxSamples, available_, capacity});

    const size_t start = (writePos_ + capacity - count) % capacity;
    for (size_t i = 0; i < count; ++i) {
        destination[i] = buffer_[(start + i) % capacity];
    }

    return count;
}

size_t RingBuffer::Drain(float* destination, size_t maxSamples) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t capacity = buffer_.size();
    const size_t count = std::min({maxSamples, unreadForDrain_, capacity});

    for (size_t i = 0; i < count; ++i) {
        destination[i] = buffer_[(readPos_ + i) % capacity];
    }

    readPos_ = (readPos_ + count) % capacity;
    unreadForDrain_ -= count;

    return count;
}

void RingBuffer::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    writePos_ = 0;
    available_ = 0;
    readPos_ = 0;
    unreadForDrain_ = 0;
}

} // namespace gab
