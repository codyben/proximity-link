#pragma once
#include <cstddef>

namespace benchmark {
class AllocationCount {
    std::size_t& count_;
public:
    explicit AllocationCount(std::size_t& count) noexcept;
    ~AllocationCount();
    AllocationCount(const AllocationCount&) = delete;
    void stop() noexcept;
};
}
