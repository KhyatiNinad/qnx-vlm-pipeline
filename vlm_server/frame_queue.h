/*
 * frame_queue.h - Bounded ring-buffer FrameQueue (drop-oldest on overflow).
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace vlm {

struct Frame {
    std::uint64_t frame_id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t channels = 3;
    std::uint64_t timestamp_ns = 0;
    std::vector<std::uint8_t> pixels;
};

class FrameQueue {
public:
    explicit FrameQueue(std::size_t capacity);
    ~FrameQueue() = default;

    FrameQueue(const FrameQueue&) = delete;
    FrameQueue& operator=(const FrameQueue&) = delete;

    // Push a frame; if full, drops the oldest frame and returns false (true if no drop).
    bool push(Frame frame);

    // Blocking pop; returns false only when closed and empty.
    bool pop(Frame& out);

    // Non-blocking pop; returns false if empty.
    bool try_pop(Frame& out);

    void close();

    std::size_t size() const;
    std::size_t capacity() const noexcept { return capacity_; }
    std::uint64_t dropped_count() const;
    bool is_closed() const;

private:
    const std::size_t capacity_;
    std::vector<Frame> ring_;
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    std::size_t count_ = 0;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;

    mutable std::mutex mtx_;
    std::condition_variable cv_;
};

} // namespace vlm
