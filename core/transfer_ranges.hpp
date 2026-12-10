#pragma once
#include "protocol.hpp"

namespace pl {
class TransferRanges {
    struct Range {
        std::uint64_t first{},second{};
        bool operator==(const Range&) const = default;
    };
public:
    static constexpr std::size_t capacity = 32;

private:
    std::array<Range,capacity> ranges_{};
    std::size_t size_{};

    auto lower(std::uint64_t offset) const {
        return std::lower_bound(begin(),end(),offset,[](const Range& item,std::uint64_t value) {
            return item.first < value;
        });
    }
public:
    const Range* begin() const { return ranges_.data(); }
    const Range* end() const { return begin()+size_; }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    void clear() { size_ = 0; }
    const Range* upper_bound(std::uint64_t offset) const {
        return std::upper_bound(begin(),end(),offset,[](std::uint64_t value,const Range& item) {
            return value < item.first;
        });
    }
    const Range* find(std::uint64_t offset) const {
        const auto item = lower(offset);
        return item != end() && item->first == offset ? item : end();
    }
    void erase(const Range* item) {
        std::move(item+1,end(),ranges_.data()+(item-begin()));
        --size_;
    }
    void insert(std::uint64_t start,std::uint64_t stop) {
        require(size_ < capacity,"too many received ranges");
        auto* item = ranges_.data()+(lower(start)-begin());
        require(item == end() || item->first != start,"duplicate received range");
        std::move_backward(item,ranges_.data()+size_,ranges_.data()+size_+1);
        *item = {start,stop};
        ++size_;
    }
    bool operator==(const TransferRanges& other) const {
        return std::ranges::equal(*this,other);
    }
};
}
