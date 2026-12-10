#include "manifest.hpp"
#include "cbor.hpp"

namespace pl {
using namespace cbor;
namespace {
auto ascii(const std::string& s) {
    return std::ranges::all_of(s,[](unsigned char c) { return c >= 33 && c <= 126; });
}
void validate(const Manifest& m) {
    require(m.id != Id{} && m.service != Id{} && m.kind >= text &&
            m.kind <= application_binary && m.total <= (m.kind == text ? 64 * 1024 : 64ull * 1024 * 1024) &&
            m.preferred_chunk && m.preferred_chunk <= 2048, "invalid manifest bounds");
    require(!m.mime.empty() && m.mime.size() <= 128 && ascii(m.mime), "invalid MIME");
    require(m.name.size() <= 255 && valid_utf8(utf8(m.name)) &&
            m.name != "." && m.name != ".." &&
            std::ranges::none_of(m.name,[](unsigned char c) {
                return c < 32 || c == 127 || c == '/' || c == '\\' || c == ':';
            }), "invalid display name");
    require(m.schema.size() <= 128 && ascii(m.schema) &&
            (m.schema.empty() == (m.schema_version == 0)), "invalid schema");
    require(m.kind != application_binary || !m.schema.empty(), "application schema required");
    if (m.encoded_size) {
        require((m.kind == file || m.kind == application_binary) && m.encoded_size < m.total &&
                m.encoded_size > compressed_index_size(m.total), "invalid compressed size");
    }
}
}
Bytes encode_manifest(const Manifest& m) {
    validate(m);
    Bytes out;
    head(out,5,7 + !m.name.empty() + m.created.has_value() + (m.schema.empty() ? 0 : 2) +
                  (m.encoded_size ? 2 : 0));
    const auto field = [&](unsigned key, unsigned type, View v) { head(out,0,key); bytes(out,type,v); };
    const auto number = [&](unsigned key, std::uint64_t n) { head(out,0,key); head(out,0,n); };
    field(1,2,m.id);
    number(2,m.kind);
    number(3,m.total);
    field(4,2,m.digest);
    field(5,3,utf8(m.mime));
    if (!m.name.empty()) field(6,3,utf8(m.name));
    if (m.created) number(7,*m.created);
    number(8,m.preferred_chunk);
    field(9,2,m.service);
    if (!m.schema.empty()) {
        field(10,3,utf8(m.schema));
        number(11,m.schema_version);
    }
    if (m.encoded_size) {
        number(12,1);
        number(13,m.encoded_size);
    }
    return out;
}
Manifest decode_manifest(View bytes) {
    Reader r{bytes};
    Manifest m;
    const auto count = head(r,5);
    require(count >= 7 && count <= 13,"invalid manifest map size");
    std::uint64_t previous = 0;
    unsigned keys = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto key = head(r,0);
        require(key > previous && key <= 13, "unordered, duplicate, or unknown manifest field");
        previous = key;
        keys |= 1u << key;
        switch (key) {
        case 1: m.id = byte_field<16>(r); break;
        case 2: {
            const auto value = head(r,0);
            require(value <= application_binary, "unknown object kind");
            m.kind = static_cast<unsigned>(value);
            break;
        }
        case 3: m.total = head(r,0); break;
        case 4: m.digest = byte_field<32>(r); break;
        case 5: m.mime = string_field(r,128); break;
        case 6: m.name = string_field(r,255); break;
        case 7: m.created = head(r,0); break;
        case 8: {
            const auto n = head(r,0);
            require(n <= 2048, "invalid chunk preference");
            m.preferred_chunk = static_cast<unsigned>(n);
            break;
        }
        case 9: m.service = byte_field<16>(r); break;
        case 10: m.schema = string_field(r,128); break;
        case 11: {
            const auto n = head(r,0);
            require(n && n <= 0xffffffff, "invalid schema version");
            m.schema_version = static_cast<std::uint32_t>(n);
            break;
        }
        case 12: require(head(r,0) == 1,"unsupported object compression"); break;
        case 13: m.encoded_size = head(r,0); require(m.encoded_size != 0,"missing encoded bytes"); break;
        }
    }
    constexpr unsigned required = (1<<1)|(1<<2)|(1<<3)|(1<<4)|(1<<5)|(1<<8)|(1<<9);
    require((keys & required) == required,"missing required manifest field");
    constexpr unsigned compression = (1<<12)|(1<<13);
    require(!(keys & compression) || (keys & compression) == compression,"incomplete compression fields");
    r.end();
    validate(m);
    return m;
}
}
