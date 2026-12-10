#include "protocol.hpp"
#include "manifest.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    pl::Framer framer;
    try {
        framer.feed({data,size}, [](pl::View body, bool plaintext_room) {
            if (plaintext_room) return;
            const auto decoded = pl::decode_record(body);
            if (decoded.type == pl::hello) pl::decode_hello(decoded.payload);
            if (decoded.type == pl::offer) pl::decode_manifest(decoded.payload);
        });
    } catch (const pl::ProtocolError&) {}
    return 0;
}
