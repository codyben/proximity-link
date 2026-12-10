#pragma once
#include <proximitylink.h>
#include "security.hpp"
#include "store.hpp"
#include "room_state.hpp"
#include "fixed_queue.hpp"
#include <set>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace pl {
template<class Array, class CStruct>
Array from_c(const CStruct& value) {
    Array result{};
    std::copy(std::begin(value.bytes), std::end(value.bytes), result.begin());
    return result;
}
constexpr auto max_object = 64ull * 1024 * 1024;
constexpr auto default_quota = 64ull * 1024 * 1024;
constexpr unsigned max_services = 32;
struct Connection;
template<class CStruct, class Array>
CStruct to_c(const Array& value) {
    CStruct result{};
    std::copy(value.begin(), value.end(), std::begin(result.bytes));
    return result;
}

template<class Action>
pl_result boundary(Action action) noexcept {
    try { return action(); }
    catch (const std::bad_alloc&) { return PL_BACKPRESSURE; }
    catch (...) { return PL_IO; }
}
}

struct pl_service {
    pl_runtime* owner{};
    pl::Id id{};
    std::uint16_t major{};
    std::uint64_t quota{};
    unsigned receive_flags{};
    bool visible{};
    bool overflow{};
    pl::FixedQueue<pl_event,128> events;
    std::set<pl::Fingerprint> verified, blocked;
    std::map<pl::Id,unsigned> rooms;
    std::map<std::string, std::uint32_t, std::less<>> schemas;
};
struct pl_runtime {
    pl_simulator* simulator{};
    std::filesystem::path storage;
    std::map<pl::Id,std::unique_ptr<pl_service>> services;
    std::unique_ptr<pl::Identity> identity;
    std::unique_ptr<pl::Store> store;
    pl::RoomBook room_book;
    std::uint64_t node{};
    unsigned roles{3};
    bool host_transport{};
    std::uint64_t native_time{}, next_link{1};
    std::map<std::uint64_t,std::unique_ptr<pl::Connection>> native_links;
    pl_runtime();
    ~pl_runtime();
    bool running{};
};
