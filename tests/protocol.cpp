#include "protocol.hpp"
#include "manifest.hpp"
#include "security.hpp"
#include "wire_queue.hpp"
#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " << #x << '\n'; return 1; } } while (false)
using namespace pl;

int main() {
    const Bytes golden{7,0,3,0,0,0,1,2,3};
    std::array<std::uint8_t,7> raw{};
    encode_record(raw,ping,0,Bytes{1,2,3});
    CHECK(envelope(raw) == golden);
    const Bytes public_frame{3,128,0x83,0x41,0};
    {
        WireQueue queue;
        const auto frame = envelope(Bytes(max_body,0x73));
        for (unsigned i = 0; i < 15; ++i) queue.push(frame);
        queue.consume(frame.size());
        queue.consume(17);
        queue.push(frame); // Requires compaction while the front is partly sent.
        CHECK(std::ranges::equal(queue.pending(),View(frame).subspan(17)));
        try { queue.push(frame); CHECK(false); }
        catch (const ProtocolError&) {}
        queue.consume(frame.size() - 17);
        for (unsigned i = 0; i < 14; ++i) {
            CHECK(std::ranges::equal(queue.pending(),frame));
            queue.consume(frame.size());
        }
        CHECK(queue.empty() && queue.pending().empty());
        queue.push(golden);
        queue.push(public_frame);
        queue.push(golden);
        CHECK(std::ranges::equal(queue.pending(),golden));
        queue.consume(golden.size());
        CHECK(std::ranges::equal(queue.pending(),public_frame));
        queue.consume(public_frame.size());
        CHECK(std::ranges::equal(queue.pending(),golden));
    }
    Bytes coalesced = golden;
    append(coalesced, public_frame);
    append(coalesced, golden);
    for (std::size_t split = 0; split <= coalesced.size(); ++split) {
        Framer codec;
        unsigned records = 0;
        const auto receive = [&](View body, bool public_room) {
            require(public_room == (records == 1), "wrong envelope kind");
            if (public_room) {
                require(std::ranges::equal(body,View(public_frame).subspan(2)), "wrong room body");
            } else {
                const auto decoded = decode_record(body);
                require(decoded.type == ping && decoded.payload.size() == 3, "fixture differs");
            }
            ++records;
        };
        codec.feed(View(coalesced).first(split), receive);
        codec.feed(View(coalesced).subspan(split), receive);
        CHECK(records == 3 && !codec.partial());
    }
    for (auto bytes : {Bytes{0,0},Bytes{1,16},Bytes{0,128},Bytes{248,132},Bytes{0xff,0xff}}) {
        Framer codec;
        bool rejected{};
        try { codec.feed(bytes, [](View,bool) {}); }
        catch (const ProtocolError&) { rejected = true; }
        CHECK(rejected);
    }
    std::array<uint8_t,4> optional{};
    encode_record(optional,room_plaintext_subscription,0,{});
    CHECK((optional == std::array<uint8_t,4>{6,1,0,0}));
    CHECK(decode_record(optional).type == room_plaintext_subscription);
    for (const auto bytes : {Bytes{0xf0,0x9f,0x8c,0x8a},Bytes{0xed,0xa0,0x80},Bytes{0xf0,0x9f,0x8c}}) {
        const auto valid = bytes.size() == 4;
        for (std::size_t split = 0; split <= bytes.size(); ++split) {
            Utf8Validator validator;
            validator.feed(View(bytes).first(split));
            validator.feed(View(bytes).subspan(split));
            CHECK(validator.complete() == valid);
        }
    }
    Hello local;
    Id id{};
    id[0] = 0x72;
    local.services.emplace(id, 1);
    auto hello_bytes = encode_hello(local);
    CHECK(decode_hello(hello_bytes).services == local.services);
    hello_bytes[20] = 2;
    const Bytes duplicate(hello_bytes.begin() + 21, hello_bytes.end());
    append(hello_bytes, duplicate);
    try { decode_hello(hello_bytes); CHECK(false); }
    catch (const ProtocolError&) {}

    Manifest manifest;
    manifest.id[0] = 1;
    manifest.service[0] = 2;
    manifest.kind = file;
    manifest.mime = "x";
    manifest.total = 24;
    manifest.preferred_chunk = 512;
    Bytes manifest_fixture{0xa7,1,0x50,1};
    manifest_fixture.resize(19,0);
    append(manifest_fixture,Bytes{2,2,3,0x18,24,4,0x58,32});
    manifest_fixture.resize(manifest_fixture.size()+32,0);
    append(manifest_fixture,Bytes{5,0x61,'x',8,0x19,2,0,9,0x50,2});
    manifest_fixture.resize(manifest_fixture.size()+15,0);
    CHECK(encode_manifest(manifest) == manifest_fixture);
    CHECK(encode_manifest(decode_manifest(manifest_fixture)) == manifest_fixture);
    auto compressed_fixture = manifest_fixture;
    compressed_fixture[0] = 0xa9;
    append(compressed_fixture,Bytes{12,1,13,12});
    manifest.encoded_size = 12;
    CHECK(encode_manifest(manifest) == compressed_fixture);
    CHECK(decode_manifest(compressed_fixture).wire_size() == 12);
    auto missing_size = compressed_fixture;
    missing_size[0] = 0xa8;
    missing_size.resize(missing_size.size()-2);
    auto no_savings = compressed_fixture;
    no_savings.back() = 0x18;
    no_savings.push_back(24);
    auto unknown_codec = compressed_fixture;
    unknown_codec[unknown_codec.size()-3] = 2;
    auto nonminimal = manifest_fixture;
    nonminimal[23] = 23;
    auto overlap = manifest_fixture;
    overlap[19] = 1;
    for (const auto& bad : {nonminimal,overlap,missing_size,no_savings,unknown_codec}) {
        try { decode_manifest(bad); CHECK(false); }
        catch (const ProtocolError&) {}
    }

    Identity a(nullptr), b(nullptr);
    std::array<std::uint8_t,64> seed{};
    seed[0] = 42;
    Identity stable(seed.data()), reopened(seed.data());
    CHECK(stable.fingerprint == reopened.fingerprint && stable.public_key == reopened.public_key);
    const Bytes marker(96,0x53);
    auto signature = a.sign(marker);
    CHECK(signature.size() == signature_size && verify_signature(a.public_key,marker,signature));
    signature[0] ^= 1;
    CHECK(!verify_signature(a.public_key,marker,signature));
    const auto handshake = [](SecureChannel& tx, SecureChannel& rx,unsigned slice) {
        Framer t, r;
        for (unsigned turn = 0; turn < 100; ++turn) {
            for (unsigned direction = 0; direction < 2; ++direction) {
                auto& source = direction ? rx : tx;
                auto& target = direction ? tx : rx;
                auto& framer = direction ? t : r;
                const auto wire = source.advance();
                for (std::size_t at = 0; at < wire.size(); at += slice)
                    framer.feed(View(wire).subspan(at,std::min<std::size_t>(slice,wire.size()-at)),
                        [&](MutableView body,bool plain) { require(!plain && target.receive(body).empty(),"unexpected handshake data"); });
            }
            if (tx.ready() && rx.ready()) return;
        }
        throw ProtocolError("TLS handshake did not complete");
    };
    for (unsigned slice : {1u,20u,244u,512u}) {
        SecureChannel tx(a,true), rx(b,false);
        handshake(tx,rx,slice);
        tx.verify_identity(rx.identity_confirmation()); rx.verify_identity(tx.identity_confirmation());
        CHECK(tx.remote_id == b.fingerprint && rx.remote_id == a.fingerprint);
        CHECK(tx.channel_binding() == rx.channel_binding());
        Bytes encrypted(wire_prefix+record_header+marker.size()+secure_overhead);
        tx.seal(encrypted,ping,0,marker);
        auto replay = encrypted;
        CHECK(std::search(encrypted.begin(),encrypted.end(),marker.begin(),marker.end()) == encrypted.end());
        const auto recovered = rx.receive(View(encrypted).subspan(wire_prefix));
        CHECK(std::ranges::equal(decode_record(recovered).payload,marker));
        try { rx.receive(View(replay).subspan(wire_prefix)); CHECK(false); } catch (const ProtocolError&) {}
        SecureChannel fresh(a,true), other(b,false);
        handshake(fresh,other,slice);
        CHECK(fresh.channel_binding() != tx.channel_binding());
        try { other.verify_identity(tx.identity_confirmation()); CHECK(false); } catch (const ProtocolError&) {}
    }
    return 0;
}
