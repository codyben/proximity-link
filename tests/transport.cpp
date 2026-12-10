#include <pl/transport.h>
#include "../examples/common/sim_pair.hpp"
#include <algorithm>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while (false)

struct Host {
    pl_runtime* runtime{};
    pl_service* service{};
    pl_link link{};
    explicit Host(bool initiator) {
        const pl_config cfg{sizeof(cfg),PL_ABI_VERSION,nullptr,nullptr,nullptr};
        sample::check(pl_create(&cfg,&runtime));
        try {
            sample::check(pl_use_host_transport(runtime));
            CHECK(pl_capabilities(runtime) & PL_CAP_HOST_TRANSPORT);
            const pl_service_config svc{sizeof(svc),PL_ABI_VERSION,{{45}},1,0,nullptr,0,PL_AUTO_TEXT};
            sample::check(pl_register_service(runtime,&svc,&service));
            sample::check(pl_set_discoverable(service,1));
            sample::check(pl_start(runtime));
            const pl_link_config cfg{sizeof(cfg),PL_ABI_VERSION,initiator ? 1u : 0u,
                                     initiator ? 20u : 244u,initiator ? 244u : 20u};
            sample::check(pl_transport_attach(runtime,&cfg,&link));
        } catch (...) { pl_destroy(runtime); throw; }
    }
    ~Host() { pl_destroy(runtime); }
};
struct Capture {
    std::vector<uint8_t> bytes;
    size_t frame_end{};
    unsigned plaintext_frames{};
    bool frame_plaintext{}, tamper{};

    void observe(std::span<uint8_t> slice) {
        const auto offset = bytes.size();
        if (offset == frame_end) {
            CHECK(slice.size() >= 2);
            frame_end += 2 + slice[0] + (size_t(slice[1] & 127) << 8);
            frame_plaintext = slice[1] & 128;
            if (frame_plaintext) ++plaintext_frames;
        }
        CHECK(offset + slice.size() <= frame_end);
        bytes.insert(bytes.end(),slice.begin(),slice.end());
        const auto signature_end = frame_end - 2;
        if (tamper && frame_plaintext && offset <= signature_end && signature_end < bytes.size()) {
            slice[signature_end - offset] ^= 1; // Corrupt one fragment of the signed envelope.
            tamper = false;
        }
    }
    bool contains(std::string_view text) const {
        if (!std::ranges::search(bytes,text).empty()) return true;
        // v2 signatures and keys exceed one plaintext frame. Inspect the
        // reconstructed signed payload, not an assumed single-frame layout.
        std::vector<uint8_t> public_bytes;
        for (size_t offset=0;offset+2<=bytes.size();) {
            const auto length=bytes[offset]+(size_t(bytes[offset+1]&127)<<8);
            if (offset+2+length>bytes.size()) break;
            if ((bytes[offset+1]&128)&&length>20)
                public_bytes.insert(public_bytes.end(),bytes.begin()+offset+22,bytes.begin()+offset+2+length);
            offset+=2+length;
        }
        return !std::ranges::search(public_bytes,text).empty();
    }
};
bool deliver(Host& from, Host& to, Capture& capture) {
    std::array<uint8_t,244> wire{};
    uint32_t count{};
    const auto status = pl_transport_peek(from.runtime,from.link,wire.data(),wire.size(),&count);
    if (status == PL_EMPTY) return false;
    sample::check(status);
    auto retry = wire;
    uint32_t repeated{};
    sample::check(pl_transport_peek(from.runtime,from.link,retry.data(),retry.size(),&repeated));
    CHECK(repeated == count && std::equal(wire.begin(),wire.begin()+count,retry.begin()));
    const auto accepted = std::min<uint32_t>(count,13);
    capture.observe(std::span(wire).first(accepted));
    sample::check(pl_transport_feed(to.runtime,to.link,wire.data(),accepted));
    sample::check(pl_transport_commit(from.runtime,from.link,accepted));
    return true;
}
int main() try {
    {
        Host bounded(false);
        const pl_link_config cfg{sizeof(cfg),PL_ABI_VERSION,1,20,20};
        std::vector<pl_link> links{bounded.link};
        for(unsigned i=1;i<PL_MAX_DIRECT_PEERS;++i){pl_link link{};sample::check(pl_transport_attach(bounded.runtime,&cfg,&link));CHECK(link!=0);links.push_back(link);}
        pl_link extra=99;
        CHECK(pl_transport_attach(bounded.runtime,&cfg,&extra)==PL_QUOTA&&extra==0);
        sample::check(pl_transport_detach(bounded.runtime,links.back()));
        sample::check(pl_transport_attach(bounded.runtime,&cfg,&extra));
        CHECK(extra!=0&&extra!=links.back());
        sample::check(pl_stop(bounded.runtime));
        CHECK(pl_transport_attach(bounded.runtime,&cfg,&extra)==PL_POLICY);
    }
    {
        Host early(false);
        const std::array<uint8_t,3> unsolicited{1,128,0x80};
        CHECK(pl_transport_feed(early.runtime,early.link,unsolicited.data(),unsolicited.size()) == PL_INTEGRITY);
    }
    Host central(true), peripheral(false);
    CHECK(pl_transport_set_limits(central.runtime,central.link,0,244)==PL_INVALID);
    CHECK(pl_transport_set_limits(central.runtime,central.link,513,244)==PL_INVALID);
    sample::check(pl_transport_set_limits(central.runtime,central.link,20,244));
    pl_peer_info lane_peer{};
    CHECK(pl_transport_peer(central.runtime,central.link,central.service,&lane_peer) == PL_EMPTY);
    CHECK(lane_peer.handle == 0);
    CHECK(pl_transport_peer(central.runtime,central.link,peripheral.service,&lane_peer) == PL_INVALID);
    CHECK(pl_transport_peer(central.runtime,central.link,central.service,nullptr) == PL_INVALID);
    Capture sent, received;
    const auto exchange = [&] {
        for (unsigned round = 0; round < 4096; ++round) {
            sample::check(pl_transport_step(central.runtime,1));
            sample::check(pl_transport_step(peripheral.runtime,1));
            const auto progress = deliver(central,peripheral,sent);
            if (!deliver(peripheral,central,received) && !progress) return;
        }
        throw std::runtime_error("Transport did not drain");
    };
    exchange();
    const pl_uuid room{{0x56}};
    const auto publish = [&](auto method, std::string_view text) {
        pl_uuid id{};
        return method(central.service,&room,reinterpret_cast<const uint8_t*>(text.data()),text.size(),&id);
    };
    const std::string protected_text = "Signed room body protected by post-quantum TLS";
    const std::string public_text(1024,'P');
    const std::string tampered_text = "Signed plaintext body with one altered signature byte";
    const auto list_room = [&](bool public_expected) {
        std::array<pl_room_message,4> messages{};
        uint32_t count{};
        sample::check(pl_room_list(peripheral.service,&room,messages.data(),messages.size(),&count));
        CHECK(count == (public_expected ? 2u : 1u));
        CHECK(std::ranges::any_of(std::span(messages).first(count),[&](const auto& message) {
            return public_text == std::string_view(reinterpret_cast<const char*>(message.content),message.content_length);
        }) == public_expected);
    };
    sample::check(pl_room_subscribe(central.service,&room,0));
    sample::check(pl_room_subscribe(peripheral.service,&room,0));
    CHECK(publish(pl_room_publish_plaintext,public_text) == PL_POLICY);
    sample::check(pl_room_subscribe_ex(central.service,&room,PL_ROOM_ALLOW_PLAINTEXT));
    sample::check(publish(pl_room_publish,protected_text));
    sample::check(publish(pl_room_publish_plaintext,public_text));
    sent = {};
    exchange();
    CHECK(!sent.contains(protected_text) && !sent.contains(public_text) && sent.plaintext_frames == 0);
    list_room(false);
    sample::check(pl_room_subscribe_ex(peripheral.service,&room,PL_ROOM_ALLOW_PLAINTEXT));
    sent = {};
    exchange();
    CHECK(sent.contains(public_text) && sent.plaintext_frames >= 2);
    list_room(true);

    sample::check(publish(pl_room_publish_plaintext,tampered_text));
    sent = {};
    sent.tamper = true;
    exchange();
    CHECK(sent.contains(tampered_text) && sent.plaintext_frames >= 2 && !sent.tamper);
    list_room(true);

    sample::check(pl_room_subscribe(peripheral.service,&room,0));
    exchange();
    const std::string later_text = "Plaintext opt-out stops new deliveries";
    sample::check(publish(pl_room_publish_plaintext,later_text));
    sent = {};
    exchange();
    CHECK(!sent.contains(later_text) && sent.plaintext_frames == 0);
    list_room(true);

    const auto to = sample::peer(central.service), from = sample::peer(peripheral.service);
    pl_security_info security{sizeof(security),PL_ABI_VERSION};
    CHECK(pl_get_peer_security(nullptr,to.handle,&security)==PL_INVALID);
    CHECK(pl_get_peer_security(central.service,to.handle,nullptr)==PL_INVALID);
    CHECK(pl_get_peer_security(peripheral.service,to.handle,&security)==PL_DISCONNECTED);
    sample::check(pl_get_peer_security(central.service,to.handle,&security));
    CHECK(security.wire_major==2 && security.key_agreement==PL_KEX_X25519_MLKEM768 &&
        security.authentication==PL_AUTH_MLDSA65 && security.cipher==PL_CIPHER_AES256_GCM && !security.verified);
    sample::check(pl_verify_peer(central.service,to.handle,&to.fingerprint));
    sample::check(pl_get_peer_security(central.service,to.handle,&security));
    CHECK(security.verified && std::ranges::equal(security.fingerprint.bytes,to.fingerprint.bytes));
    pl_fingerprint identity{};
    CHECK(pl_identity_fingerprint(nullptr,&identity) == PL_INVALID);
    CHECK(pl_identity_fingerprint(central.runtime,nullptr) == PL_INVALID);
    sample::check(pl_identity_fingerprint(peripheral.runtime,&identity));
    CHECK(std::ranges::equal(identity.bytes,to.fingerprint.bytes));
    sample::check(pl_transport_peer(central.runtime,central.link,central.service,&lane_peer));
    CHECK(lane_peer.handle == to.handle &&
          std::ranges::equal(lane_peer.fingerprint.bytes,to.fingerprint.bytes));
    const std::string data = "Private direct body protected by post-quantum TLS";
    pl_uuid id{};
    sample::check(pl_send_text(central.service,to.handle,reinterpret_cast<const uint8_t*>(data.data()),data.size(),&id));
    exchange();
    CHECK(!sent.contains(data) && sent.plaintext_frames == 0);
    auto transfer = sample::status(central.service,to.fingerprint,id,PL_OUTBOUND);
    CHECK(transfer.state == PL_VERIFIED);
    std::vector<uint8_t> bytes(data.size());
    uint32_t count{};
    sample::check(pl_read_received(peripheral.service,&from.fingerprint,&id,0,bytes.data(),bytes.size(),&count));
    CHECK(count == bytes.size() && std::ranges::equal(bytes,data));
    sample::check(pl_transport_detach(peripheral.runtime,peripheral.link));
    CHECK(pl_transport_peer(peripheral.runtime,peripheral.link,peripheral.service,&lane_peer) == PL_DISCONNECTED);
    CHECK(pl_transport_feed(peripheral.runtime,peripheral.link,bytes.data(),1) == PL_DISCONNECTED);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
