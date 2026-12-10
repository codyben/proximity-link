#include "security.hpp"

// Hostile pre-authentication TLS/framing input. The pinned OpenSSL dependency
// is separately tested upstream; coverage here is the bounded SDK adapter.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data,size_t size) {
    if(!size || size>65536)return 0;
    static const std::array<std::uint8_t,64> seed{0x29}; // Public fixture, never an installation.
    static const pl::Identity identity(seed.data());
    try {
        pl::SecureChannel channel(identity,(data[0]&1)!=0,(data[0]&2)!=0);
        channel.advance();
        pl::Framer framer;
        framer.feed({data+1,size-1},[&](pl::View body,bool plaintext) {
            pl::require(!plaintext,"plaintext in TLS handshake");
            channel.receive(body);
            for(unsigned i=0;i<8;++i)if(channel.advance().empty())break;
        });
    }catch(const pl::ProtocolError&){}
    return 0;
}
