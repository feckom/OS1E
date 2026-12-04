#pragma once

#include <array>
#include <cstddef>
#include <mutex>

namespace os1e {

// The latest Capacity samples, for the waveform and level meters. Any thread may
// write, read or clear; the critical sections are a few microseconds.
template <size_t Capacity>
class SampleWindow {
public:
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");

    void write(const float* data, size_t count) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count > Capacity) {
            data += count - Capacity;
            count = Capacity;
        }
        for (size_t i = 0; i < count; ++i) buffer_[end_++ & (Capacity - 1)] = data[i];
    }

    // Copies the newest `count` samples (zeros where nothing was written yet).
    void peek_latest(float* out, size_t count) const {
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < count; ++i) {
            const size_t back = count - i;
            out[i] = back <= Capacity && back <= end_ ? buffer_[(end_ - back) & (Capacity - 1)] : 0.0f;
        }
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        buffer_.fill(0.0f);
    }

private:
    mutable std::mutex mutex_;
    std::array<float, Capacity> buffer_{};
    size_t end_ = 0;
};

} // namespace os1e
