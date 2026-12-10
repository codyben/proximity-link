#include "allocations.hpp"
#include <cstdlib>
#include <new>
#ifdef _WIN32
#include <malloc.h>
#endif

namespace {
thread_local std::size_t* active{};
void counted(void* pointer) {
    if (!pointer) throw std::bad_alloc{};
    if (active) ++*active;
}
}

benchmark::AllocationCount::AllocationCount(std::size_t& count) noexcept : count_(count) {
    active = &count_;
}
benchmark::AllocationCount::~AllocationCount() { stop(); }
void benchmark::AllocationCount::stop() noexcept { if (active == &count_) active = nullptr; }

void* operator new(std::size_t size) {
    auto* pointer = std::malloc(size ? size : 1);
    counted(pointer);
    return pointer;
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

void* operator new(std::size_t size, std::align_val_t alignment) {
    void* pointer{};
#ifdef _WIN32
    pointer = _aligned_malloc(size ? size : 1, static_cast<std::size_t>(alignment));
#else
    if (posix_memalign(&pointer,static_cast<std::size_t>(alignment),size ? size : 1)) pointer = nullptr;
#endif
    counted(pointer);
    return pointer;
}
void* operator new[](std::size_t size, std::align_val_t alignment) { return ::operator new(size,alignment); }
void operator delete(void* pointer, std::align_val_t) noexcept {
#ifdef _WIN32
    _aligned_free(pointer);
#else
    std::free(pointer);
#endif
}
void operator delete[](void* pointer, std::align_val_t alignment) noexcept { ::operator delete(pointer,alignment); }
void operator delete(void* pointer, std::size_t, std::align_val_t alignment) noexcept {
    ::operator delete(pointer,alignment);
}
void operator delete[](void* pointer, std::size_t, std::align_val_t alignment) noexcept {
    ::operator delete(pointer,alignment);
}
