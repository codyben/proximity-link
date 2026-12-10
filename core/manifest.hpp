#pragma once
#include "protocol.hpp"
#include <optional>

namespace pl {
enum Kind : unsigned { text = 1, file = 2, voice_clip = 3, application_binary = 4 };
inline constexpr std::size_t compression_block = 65536;
inline constexpr std::uint64_t compressed_index_size(std::uint64_t total) noexcept {
    return total ? 4 * ((total - 1) / compression_block) : 0;
}
struct Manifest {
    Id id{}, service{};
    Fingerprint digest{};
    unsigned kind{}, preferred_chunk{512};
    std::uint64_t total{}, encoded_size{};
    std::string mime, name, schema;
    std::optional<std::uint64_t> created;
    std::uint32_t schema_version{};
    std::uint64_t wire_size() const noexcept { return encoded_size ? encoded_size : total; }
};
Bytes encode_manifest(const Manifest&);
Manifest decode_manifest(View);
}
