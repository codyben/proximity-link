#include "protocol.hpp"

namespace pl {
void append(Bytes& out, View field) { out.insert(out.end(), field.begin(), field.end()); }
void put(Bytes& out, std::uint64_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
Bytes envelope(View body) {
    require(!body.empty() && body.size() <= max_body, "invalid envelope");
    Bytes result;
    result.reserve(body.size() + 2);
    put(result, body.size(), 2);
    append(result, body);
    return result;
}
void encode_record(MutableView bytes, unsigned type, unsigned stream, View payload) {
    require(payload.size() <= max_payload && bytes.size() == record_header + payload.size(),
            "invalid record size");
    PacketWriter out(bytes);
    out.put(type,1);
    out.put(type == room_plaintext_subscription || type == transfer_compression ? 1 : 0,1);
    out.put(stream,2);
    out.append(payload);
}
Record decode_record(View bytes) {
    require(bytes.size() <= max_body - secure_overhead, "plaintext exceeds cap");
    Reader reader{bytes};
    const auto type = static_cast<unsigned>(reader.number(1));
    const auto flags = static_cast<unsigned>(reader.number(1));
    const auto stream = static_cast<unsigned>(reader.number(2));
    require(flags <= 1 && stream <= 3, "unknown flag or stream");
    const bool control = type >= identity && type <= transfer_compression;
    const bool room = type >= room_message && type <= room_request;
    const bool object = type >= offer && type <= cancel;
    const bool call = type >= call_offer && type <= call_stats;
    require(control || room || object || call || flags == 1, "unknown mandatory opcode");
    require((type != room_plaintext_subscription && type != transfer_compression) || flags == 1,
            "missing optional control flag");
    require((!control || stream == 0) && (!room || stream == 1) &&
            (!object || stream == 1 || stream == 2) && (!call || stream == 3), "wrong opcode stream");
    return {type, flags, stream, reader.data};
}

Bytes encode_hello(const Hello& value) {
    require(value.services.size() <= 32, "registry exceeds cap");
    Bytes result;
    put(result, 2, 1); // Wire major
    put(result, 0, 1); // Wire minor
    put(result, value.roles, 1);
    put(result, max_body, 2);
    put(result, value.write_limit, 2);
    put(result, value.notify_limit, 2);
    put(result, 0, 1); // Transport upgrade bits
    put(result, value.audio_codecs, 1);
    put(result, value.peers, 1);
    put(result, value.transfer_max, 8);
    put(result, value.services.size(), 1);
    for (const auto& [id, major] : value.services) {
        append(result, id);
        put(result, major, 2);
    }
    return result;
}
Hello decode_hello(View bytes) {
    Reader r{bytes};
    require(r.number(1) == 2 && r.number(1) == 0, "unsupported wire version");
    Hello value;
    value.roles = static_cast<std::uint8_t>(r.number(1));
    const auto max_record = r.number(2);
    value.write_limit = static_cast<std::uint16_t>(r.number(2));
    value.notify_limit = static_cast<std::uint16_t>(r.number(2));
    const auto upgrades = r.number(1);
    value.audio_codecs = static_cast<std::uint8_t>(r.number(1));
    value.peers = static_cast<std::uint8_t>(r.number(1));
    value.transfer_max = r.number(8);
    const auto count = r.number(1);
    require(value.roles != 0 && value.roles <= 3 && max_record == max_body &&
            value.write_limit && value.notify_limit && !upgrades && value.audio_codecs <= 1 &&
            value.peers && value.transfer_max && count <= 32, "invalid HELLO capabilities");
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto id = r.array<16>();
        const auto major = static_cast<std::uint16_t>(r.number(2));
        require(id != Id{} && major && value.services.emplace(id, major).second, "invalid service entry");
    }
    r.end();
    return value;
}

void Utf8Validator::feed(View bytes) {
    if (!valid_) return;
    for (const auto byte : bytes) {
        if (remaining_) {
            if (byte < min_ || byte > max_) { valid_ = false; return; }
            --remaining_;
            min_ = 0x80;
            max_ = 0xbf;
        } else if (byte >= 0x80) {
            if (byte < 0xc2 || byte > 0xf4) { valid_ = false; return; }
            remaining_ = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
            if (byte == 0xe0) min_ = 0xa0;
            else if (byte == 0xed) max_ = 0x9f;
            else if (byte == 0xf0) min_ = 0x90;
            else if (byte == 0xf4) max_ = 0x8f;
        }
    }
}
bool valid_utf8(View bytes) {
    Utf8Validator validator;
    validator.feed(bytes);
    return validator.complete();
}
}
