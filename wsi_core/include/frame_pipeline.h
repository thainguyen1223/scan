#pragma once

#include <opencv2/core.hpp>
#include <atomic>
#include <array>
#include <cstdint>

namespace wsi {

struct Frame {
    cv::Mat image;        // BGR, pre-allocated at camera resolution
    int64_t timestamp = 0; // Monotonic clock (microseconds)
    uint64_t sequence = 0; // Frame counter
};

// Lock-free Single-Producer Single-Consumer ring buffer.
// Camera thread is the producer. Stitcher thread is the consumer.
// No mutex, no condition_variable - uses atomic acquire/release only.
template<size_t N = 4>
class FrameRingBuffer {
    static_assert(N >= 2, "Ring buffer must have at least 2 slots");
    static_assert((N & (N - 1)) == 0, "Ring buffer size must be a power of 2");

public:
    FrameRingBuffer() = default;

    // Pre-allocate frame buffers at given resolution
    void allocate(int width, int height, int type = CV_8UC3) {
        for (auto& slot : slots_) {
            slot.image.create(height, width, type);
            slot.image.setTo(cv::Scalar(0, 0, 0));
            slot.timestamp = 0;
            slot.sequence = 0;
        }
    }

    // === Producer API (camera thread only) ===

    // Get a writable slot. Returns nullptr if buffer is full.
    Frame* tryBeginWrite() {
        size_t w = writeIdx_.load(std::memory_order_relaxed);
        size_t r = readIdx_.load(std::memory_order_acquire);

        // Full if write is N ahead of read
        if (w - r >= N) {
            return nullptr;
        }

        return &slots_[w & (N - 1)];
    }

    // Commit the written slot, making it available to the consumer.
    void endWrite() {
        writeIdx_.fetch_add(1, std::memory_order_release);
    }

    // === Consumer API (stitcher thread only) ===

    // Get the oldest readable slot. Returns nullptr if buffer is empty.
    const Frame* tryBeginRead() {
        size_t r = readIdx_.load(std::memory_order_relaxed);
        size_t w = writeIdx_.load(std::memory_order_acquire);

        if (r >= w) {
            return nullptr; // Empty
        }

        return &slots_[r & (N - 1)];
    }

    // Release the read slot, advancing the read pointer.
    void endRead() {
        readIdx_.fetch_add(1, std::memory_order_release);
    }

    // Skip to the newest available frame (drops intermediate frames).
    // Returns nullptr if buffer is empty.
    const Frame* readNewest() {
        size_t r = readIdx_.load(std::memory_order_relaxed);
        size_t w = writeIdx_.load(std::memory_order_acquire);

        if (r >= w) {
            return nullptr; // Empty
        }

        // Advance read pointer to just before the latest write
        size_t newest = w - 1;
        if (newest > r) {
            readIdx_.store(newest, std::memory_order_release);
        }

        return &slots_[newest & (N - 1)];
    }

    // Number of frames available to read
    size_t available() const {
        size_t w = writeIdx_.load(std::memory_order_acquire);
        size_t r = readIdx_.load(std::memory_order_acquire);
        return (w >= r) ? (w - r) : 0;
    }

    bool empty() const { return available() == 0; }
    bool full() const { return available() >= N; }

    // Reset (only call when both threads are stopped)
    void reset() {
        writeIdx_.store(0, std::memory_order_relaxed);
        readIdx_.store(0, std::memory_order_relaxed);
    }

private:
    std::array<Frame, N> slots_;
    alignas(64) std::atomic<size_t> writeIdx_{0};  // Cache-line aligned
    alignas(64) std::atomic<size_t> readIdx_{0};
};

} // namespace wsi
