#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace pl {
using Id = std::array<std::uint8_t,16>;
using Fingerprint = std::array<std::uint8_t,32>;
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
using MutableView = std::span<std::uint8_t>;
constexpr std::size_t max_body = 4096;
constexpr std::size_t wire_prefix = 2, record_header = 4, secure_overhead = 22;
constexpr std::size_t max_payload = max_body - record_header - secure_overhead;
constexpr unsigned plaintext_room_bit = 0x8000;
constexpr std::size_t max_room_fields = 1200, max_room_envelope = max_room_fields + 71;
inline unsigned frame_body_length(const std::uint8_t* prefix) noexcept {
    return (unsigned(prefix[0]) | (unsigned(prefix[1]) << 8)) & ~plaintext_room_bit;
}
inline bool is_plaintext_room_frame(const std::uint8_t* prefix) noexcept {
    return (unsigned(prefix[1]) << 8) & plaintext_room_bit;
}
struct ProtocolError : std::runtime_error { using std::runtime_error::runtime_error; };
inline void require(bool condition, const char* message) {
    if (!condition) throw ProtocolError(message);
}
struct Reader {
    View data;
    View take(std::size_t n) {
        require(n <= data.size(), "truncated field");
        const auto field = data.first(n);
        data = data.subspan(n);
        return field;
    }
    std::uint64_t number(unsigned size) {
        const auto field = take(size);
        std::uint64_t value{};
        for (unsigned i = 0; i < size; ++i) value |= std::uint64_t(field[i]) << (i * 8);
        return value;
    }
    template<std::size_t N> auto array() {
        std::array<std::uint8_t,N> value{};
        const auto field = take(N);
        std::copy(field.begin(), field.end(), value.begin());
        return value;
    }
    void end() const { require(data.empty(), "trailing bytes"); }
};
class PacketWriter {
    MutableView remaining_;
public:
    explicit PacketWriter(MutableView bytes) : remaining_(bytes) {}

    MutableView take(std::size_t size) {
        require(size <= remaining_.size(),"packet exceeds capacity");
        const auto field = remaining_.first(size);
        remaining_ = remaining_.subspan(size);
        return field;
    }
    void append(View bytes) {
        const auto field = take(bytes.size());
        std::copy(bytes.begin(),bytes.end(),field.begin());
    }
    void put(std::uint64_t value, unsigned size) {
        const auto field = take(size);
        for (unsigned i = 0; i < size; ++i) field[i] = static_cast<std::uint8_t>(value >> (8*i));
    }
    std::size_t remaining() const { return remaining_.size(); }
};
void append(Bytes& out, View field);
void put(Bytes& out, std::uint64_t value, unsigned size);
Bytes envelope(View);

class Framer {
    std::array<std::uint8_t,max_body + 2> buffer_{};
    std::size_t used_{}, target_{2};
public:
    bool partial() const noexcept { return used_ != 0; }

    template<class Receive>
    void feed(View bytes, Receive&& receive) {
        while (!bytes.empty()) {
            const auto count = std::min(target_ - used_, bytes.size());
            std::copy_n(bytes.begin(), count, buffer_.begin() + used_);
            used_ += count;
            bytes = bytes.subspan(count);
            if (used_ != target_) continue;
            if (target_ == 2) {
                const auto length = frame_body_length(buffer_.data());
                const bool plaintext = is_plaintext_room_frame(buffer_.data());
                require(length && length <= (plaintext ? max_room_envelope : max_body), "invalid outer length");
                target_ = 2 + length;
                continue;
            }
            const MutableView body(buffer_.data() + 2, target_ - 2);
            used_ = 0;
            target_ = 2;
            receive(body,is_plaintext_room_frame(buffer_.data()));
        }
    }
};

enum Opcode : std::uint8_t {
    identity = 1, hello = 2, ping = 3, pong = 4, error = 5, room_plaintext_subscription = 6,
    transfer_compression = 7,
    room_message = 0x10, room_inventory, room_request,
    offer = 0x20, accept, reject, data, ack, resume, finish, complete, cancel,
    call_offer = 0x30, call_accept, call_reject, upgrade_offer, upgrade_result,
    call_ready, audio_frame, call_end, call_stats
};
struct Record { unsigned type, flags, stream; View payload; };
Record decode_record(View);
void encode_record(MutableView, unsigned type, unsigned stream, View payload);

using Registry = std::map<Id,std::uint16_t>;
struct Hello {
    Registry services;
    std::uint16_t write_limit{20}, notify_limit{20};
    std::uint8_t roles{3}, peers{3}, audio_codecs{};
    std::uint64_t transfer_max{64ull * 1024 * 1024};
};
Bytes encode_hello(const Hello&);
Hello decode_hello(View);
class Utf8Validator {
    std::uint8_t min_{0x80}, max_{0xbf}, remaining_{};
    bool valid_{true};
public:
    void feed(View bytes);
    bool complete() const { return valid_ && remaining_ == 0; }
};
bool valid_utf8(View);
}
