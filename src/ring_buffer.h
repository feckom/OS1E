#pragma once

#include <atomic>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace os1e {

enum class AssistantState : int {
    IDLE = 0,
    LISTENING = 1,
    THINKING = 2,
    SPEAKING = 3,
    INTERRUPTED = 4
};

template <size_t Capacity>
class LockFreeRingBuffer {
public:
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");

    LockFreeRingBuffer() : write_idx_(0), read_idx_(0) {
        buffer_.fill(0.0f);
    }

    size_t write(const float* data, size_t count) {
        const size_t w = write_idx_.load(std::memory_order_relaxed);
        const size_t r = read_idx_.load(std::memory_order_acquire);
        const size_t avail = Capacity - (w - r);
        const size_t to_write = (std::min)(count, avail);
        for (size_t i = 0; i < to_write; ++i) {
            buffer_[(w + i) & (Capacity - 1)] = data[i];
        }
        write_idx_.store(w + to_write, std::memory_order_release);
        return to_write;
    }

    size_t read(float* out, size_t count) {
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t to_read = (std::min)(count, avail);
        for (size_t i = 0; i < to_read; ++i) {
            out[i] = buffer_[(r + i) & (Capacity - 1)];
        }
        read_idx_.store(r + to_read, std::memory_order_release);
        return to_read;
    }

    // Non-destructive peek of the most recent N samples for UI waveform rendering
    size_t peek_latest(float* out, size_t count) const {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t n = (std::min)(count, Capacity);
        const size_t start = (w >= n) ? (w - n) : 0;
        for (size_t i = 0; i < n; ++i) {
            out[i] = buffer_[(start + i) & (Capacity - 1)];
        }
        return n;
    }

    void clear() {
        read_idx_.store(write_idx_.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    std::array<float, Capacity> buffer_;
    std::atomic<size_t> write_idx_;
    std::atomic<size_t> read_idx_;
};

} // namespace os1e
