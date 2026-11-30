/*
 * frame_queue.cpp - Bounded ring-buffer FrameQueue implementation.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */
#include "frame_queue.h"

#include <utility>

namespace vlm {

FrameQueue::FrameQueue(std::size_t capacity)
    : capacity_(capacity > 0 ? capacity : 1), ring_(capacity_) {}

bool FrameQueue::push(Frame frame) {
    bool dropped_oldest = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (closed_) {
            return false;
        }
        if (count_ == capacity_) {
            // Drop oldest frame at head_
            head_ = (head_ + 1) % capacity_;
            --count_;
            ++dropped_;
            dropped_oldest = true;
        }
        ring_[tail_] = std::move(frame);
        tail_ = (tail_ + 1) % capacity_;
        ++count_;
    }
    cv_.notify_one();
    return !dropped_oldest;
}

bool FrameQueue::pop(Frame& out) {
    std::unique_lock<std::mutex> lock(mtx_);
    cv_.wait(lock, [this] { return closed_ || count_ > 0; });
    if (count_ == 0) {
        return false;
    }
    out = std::move(ring_[head_]);
    ring_[head_] = Frame{};
    head_ = (head_ + 1) % capacity_;
    --count_;
    return true;
}

bool FrameQueue::try_pop(Frame& out) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (count_ == 0) {
        return false;
    }
    out = std::move(ring_[head_]);
    ring_[head_] = Frame{};
    head_ = (head_ + 1) % capacity_;
    --count_;
    return true;
}

void FrameQueue::close() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        closed_ = true;
    }
    cv_.notify_all();
}

std::size_t FrameQueue::size() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return count_;
}

std::uint64_t FrameQueue::dropped_count() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return dropped_;
}

bool FrameQueue::is_closed() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return closed_;
}

} // namespace vlm
