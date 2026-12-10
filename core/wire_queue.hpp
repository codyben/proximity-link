#pragma once
#include "protocol.hpp"
#include <cstring>
#include <memory>

namespace pl {
// One fixed arena per endpoint. Complete frames stay contiguous, including the
// front frame's already accepted prefix until its final slice is acknowledged.
class WireQueue {
    static constexpr std::size_t capacity = 64 * 1024;
    std::unique_ptr<std::uint8_t[]> storage_ = std::make_unique_for_overwrite<std::uint8_t[]>(capacity);
    std::size_t head_{}, tail_{}, frame_size_{}, accepted_{};

    std::size_t read_frame_size() const noexcept {
        return wire_prefix + frame_body_length(storage_.get()+head_);
    }
public:
    bool empty() const noexcept { return head_ == tail_; }

    MutableView reserve(std::size_t size) {
        const auto queued = tail_ - head_;
        require(size <= capacity - queued,"ordered transmit queue full");
        if (size > capacity - tail_) {
            auto* bytes = storage_.get();
            std::memmove(bytes,bytes + head_,queued);
            head_ = 0;
            tail_ = queued;
        }
        return {storage_.get() + tail_,size};
    }
    void publish(std::size_t size) noexcept {
        if (empty()) frame_size_ = size;
        tail_ += size;
    }

    void push(View frame) {
        const auto slot = reserve(frame.size());
        std::copy(frame.begin(),frame.end(),slot.begin());
        publish(slot.size());
    }
    View pending() const noexcept {
        return {storage_.get()+head_+accepted_,frame_size_-accepted_};
    }

    void consume(std::size_t size) {
        if (size == 0) return;
        require(size <= frame_size_-accepted_,"invalid transmit consumption");
        accepted_ += size;
        if (accepted_ == frame_size_) {
            head_ += accepted_;
            accepted_ = 0;
            if (empty()) head_ = tail_ = frame_size_ = 0;
            else frame_size_ = read_frame_size();
        }
    }
};
}
