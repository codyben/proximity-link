#include "../examples/common/sim_pair.hpp"
#include <cstring>
#include <iostream>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while (false)

namespace {
void zero_latency_relay(bool plaintext) {
    using sample::check;
    sample::Simulator sim;
    sample::Node a(sim), b(sim), c(sim);
    const pl_uuid service{{0xa1}}, separate{{0xb1}}, room{{0xe1}};
    auto* first = a.service(service);
    auto* middle = b.service(service);
    auto* last = c.service(service);
    auto* isolated = c.service(separate);
    const auto flags = plaintext ? PL_ROOM_ALLOW_PLAINTEXT : 0;
    check(pl_room_subscribe_ex(first,&room,flags));
    check(pl_room_subscribe_ex(middle,&room,flags | PL_ROOM_RELAY));
    check(pl_room_subscribe_ex(last,&room,flags));
    check(pl_room_subscribe_ex(isolated,&room,flags));
    check(pl_sim_set_reachable(sim.handle,a.handle,c.handle,0));
    a.start(); b.start(); c.start();
    sim.advance();

    const std::array<uint8_t,4> text{'r','o','o','m'};
    pl_uuid id{};
    const auto publish = plaintext ? pl_room_publish_plaintext : pl_room_publish;
    check(publish(first,&room,text.data(),text.size(),&id));
    sim.advance();
    pl_room_message message{};
    uint32_t count{};
    check(pl_room_list(last,&room,&message,1,&count));
    CHECK(count == 1 && std::memcmp(&message.id,&id,sizeof(id)) == 0);
    check(pl_room_list(isolated,&room,nullptr,0,&count));
    CHECK(count == 0);
}
}

int main() try {
    zero_latency_relay(false);
    zero_latency_relay(true);
    using sample::check;
    sample::Simulator sim(20,244,1,50000);
    sample::Node a(sim), b(sim), c(sim);
    const pl_uuid main_service{{0xa1}}, separate{{0xb1}}, lobby{{0xe1}};
    auto* first = a.service(main_service,PL_AUTO_TEXT);
    auto* middle = b.service(main_service,PL_AUTO_TEXT);
    auto* last = c.service(main_service,PL_AUTO_TEXT);
    auto* isolated = c.service(separate,PL_AUTO_TEXT);
    for (auto service : {first,middle,last,isolated}) check(pl_room_subscribe(service,&lobby,0));
    check(pl_sim_set_reachable(sim.handle,a.handle,c.handle,0));
    a.start(); b.start(); c.start(); sim.advance(1000);

    auto publish = [&](pl_service* service, const char* message, pl_uuid& id) {
        return pl_room_publish(service,&lobby,reinterpret_cast<const uint8_t*>(message),
                               static_cast<uint32_t>(std::strlen(message)),&id);
    };
    auto count = [&](pl_service* service) {
        uint32_t size{};
        check(pl_room_list(service,&lobby,nullptr,0,&size));
        return size;
    };
    pl_uuid public_id{};
    check(publish(first,"Public signed room message",public_id));
    sim.advance(1000);
    CHECK(count(first) == 1 && count(middle) == 1 && count(last) == 0);
    check(pl_room_subscribe(middle,&lobby,1));
    sim.advance(1000);
    CHECK(count(last) == 1 && count(isolated) == 0);
    pl_room_message entry{};
    uint32_t size{};
    check(pl_room_list(last,&lobby,&entry,1,&size));
    CHECK(std::memcmp(&entry.id,&public_id,sizeof(public_id)) == 0 && !entry.originated_here);
    CHECK(std::string(reinterpret_cast<const char*>(entry.content),entry.content_length) ==
          "Public signed room message");

    auto peer = sample::peer(first);
    const std::array<uint8_t,4> private_body{'p','r','i','v'};
    pl_uuid secret{};
    check(pl_send_text(first,peer.handle,private_body.data(),private_body.size(),&secret));
    sim.advance(1000);
    CHECK(sample::status(first,peer.fingerprint,secret,PL_OUTBOUND).state == PL_VERIFIED);
    check(pl_list_transfers(last,nullptr,0,&size));
    CHECK(size == 0);

    check(pl_block_peer(last,&entry.origin,1));
    for (unsigned i = 0; i < 4; ++i) {
        pl_uuid id{};
        check(publish(first,"Blocked origin",id));
    }
    pl_uuid extra{};
    CHECK(publish(first,"Above burst budget",extra) == PL_BACKPRESSURE);
    sim.advance(5000);
    CHECK(count(middle) == 5 && count(last) == 0);
    check(pl_block_peer(last,&entry.origin,0));
    sim.advance(1000);
    CHECK(count(last) == 1);
    check(pl_sim_set_reachable(sim.handle,a.handle,c.handle,1));
    sim.advance(5000);
    if(count(last)!=5)std::cerr << "rooms=" << count(first) << "," << count(middle) << "," << count(last) << "\n";
    CHECK(count(first) == 5 && count(middle) == 5 && count(last) == 5);
    for (unsigned i = 0; i < 5; ++i) sim.advance(1000);
    if(count(last)!=5)std::cerr << "rooms=" << count(first) << "," << count(middle) << "," << count(last) << "\n";
    CHECK(count(first) == 5 && count(middle) == 5 && count(last) == 5);
    sim.advance(610000);
    CHECK(count(first) == 0 && count(middle) == 0 && count(last) == 0);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
