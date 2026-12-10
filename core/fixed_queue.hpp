#pragma once
#include <array>
#include <cstddef>

namespace pl {
// Callers check full() before committing a slot and empty() before reading one.
template<class T, std::size_t Capacity>
class FixedQueue {
    std::array<T,Capacity> entries_{};
    std::size_t head_{}, size_{};
public:
    bool empty() const noexcept { return size_ == 0; }
    bool full() const noexcept { return size_ == Capacity; }
    const T& front() const noexcept { return entries_[head_]; }
    T& next_slot() noexcept { return entries_[(head_ + size_) % Capacity]; }
    void push_back() noexcept { ++size_; }
    void pop_front() noexcept {
        head_ = (head_ + 1) % Capacity;
        --size_;
    }
    void clear() noexcept { head_ = size_ = 0; }
};
}
