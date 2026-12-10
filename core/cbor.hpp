#pragma once
#include "protocol.hpp"
#include <string_view>

namespace pl::cbor {
inline void head(Bytes& out, unsigned type, std::uint64_t value) {
    if (value < 24) {
        out.push_back(static_cast<std::uint8_t>(type * 32 + value));
        return;
    }
    const unsigned width = value <= 0xff ? 1 : value <= 0xffff ? 2 : value <= 0xffffffff ? 4 : 8;
    out.push_back(static_cast<std::uint8_t>(type * 32 + 24 + (width == 8 ? 3 : width == 4 ? 2 : width - 1)));
    for (unsigned i = width; i > 0; --i) out.push_back(static_cast<std::uint8_t>(value >> ((i - 1) * 8)));
}
inline std::uint64_t head(Reader& reader, unsigned type) {
    const auto value = reader.number(1);
    require(value >> 5 == type, "wrong CBOR type");
    const auto additional = value & 31;
    if (additional < 24) return additional;
    require(additional <= 27, "unsupported CBOR encoding");
    const unsigned width = 1u << (additional - 24);
    auto bytes = reader.take(width);
    std::uint64_t result = 0;
    for (auto byte : bytes) result = (result << 8) | byte;
    constexpr std::uint64_t minimum[] = {24,256,65536,0x100000000ull};
    require(result >= minimum[additional - 24], "nonminimal CBOR integer");
    return result;
}
inline View utf8(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()),s.size()}; }
inline void bytes(Bytes& out, unsigned type, View v) {
    head(out,type,v.size());
    append(out,v);
}
template<std::size_t N> auto byte_field(Reader& r) {
    require(head(r,2) == N,"invalid manifest field length");
    return r.array<N>();
}
inline std::string string_field(Reader& r, unsigned cap) {
    const auto n = head(r,3);
    require(n && n <= cap, "invalid manifest string length");
    const auto span = r.take(static_cast<std::size_t>(n));
    require(valid_utf8(span),"invalid UTF-8");
    return {reinterpret_cast<const char*>(span.data()),span.size()};
}
}
