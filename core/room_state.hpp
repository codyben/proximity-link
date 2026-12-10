#pragma once
#include "protocol.hpp"
#include "security.hpp"
#include <optional>
#include <set>

namespace pl {
using RoomScope = std::pair<Id,Id>;
constexpr unsigned rooms_per_service = 16;
struct RoomKey {
    Id service, room;
    Fingerprint origin;
    Id message;
    auto operator<=>(const RoomKey&) const = default;
};
struct RoomMessage {
    RoomKey key;
    SigningKey signing;
    std::uint64_t created{}, lifetime{};
    Bytes content, signed_fields, signature;
    unsigned hops{};
    std::uint64_t accepted{};
    bool local{}, plaintext{};
};
struct RoomBook {
    std::map<RoomKey,RoomMessage> messages;
    std::map<RoomKey,std::uint64_t> seen;
    struct Bucket {
        std::uint64_t updated{}, touched{};
        unsigned tokens{5000};
    };
    std::map<std::pair<Id,Fingerprint>,Bucket> limits;
    std::uint64_t revision{1}, subscriptions_revision{}, next_prune{};
    std::size_t bytes{};
};
struct RoomSync {
    static constexpr std::size_t envelope_cap = 8192;
    std::array<std::uint8_t,envelope_cap> envelope{};
    Id envelope_id{};
    std::size_t envelope_size{}, envelope_used{};
    std::uint64_t envelope_started{};
    bool envelope_plaintext{};
    std::vector<std::pair<RoomKey,bool>> pending_messages;
    std::uint64_t revision{}, subscriptions_revision{};
    std::optional<RoomKey> cursor;
    std::set<std::pair<RoomKey,bool>> requested;
    std::set<RoomScope> local_plaintext, remote_plaintext;
    bool sent_all{};
};
}
