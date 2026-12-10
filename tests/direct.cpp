#include "../examples/common/sim_pair.hpp"
#include <algorithm>
#include <iostream>
#include <vector>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while (false)

int main() try {
    sample::Simulator sim(20,244,1,60000);
    sample::Node left(sim), right(sim);
    const pl_uuid chat{{1}}, other{{2}};
    auto* a = left.service(chat,PL_AUTO_TEXT);
    auto* b = right.service(chat,PL_AUTO_TEXT);
    auto* foreign = right.service(other,PL_AUTO_TEXT);
    sample::check(pl_sim_set_roles(left.handle,PL_SIM_CENTRAL));
    sample::check(pl_sim_set_roles(right.handle,PL_SIM_CENTRAL));
    left.start();
    right.start();
    sim.advance(1000);
    uint32_t count{};
    sample::check(pl_list_peers(a,nullptr,0,&count));
    CHECK(count == 0);
    sample::check(pl_sim_set_roles(left.handle,PL_SIM_PERIPHERAL));
    sim.advance(1000);
    const auto ap = sample::peer(a), bp = sample::peer(b);
    std::vector<uint8_t> utf8(1900,'x');
    utf8[0] = 0xc3; utf8[1] = 0xa9;
    for (unsigned i = 0; i < 100; ++i) {
        for (unsigned side = 0; side < 2; ++side) {
            auto* source = side ? b : a;
            auto* target = side ? a : b;
            const auto to = side ? bp : ap, from = side ? ap : bp;
            pl_uuid id{};
            sample::check(pl_send_text(source,to.handle,utf8.data(),utf8.size(),&id));
            sim.advance(2000);
            CHECK(sample::status(source,to.fingerprint,id,PL_OUTBOUND).state == PL_VERIFIED);
            std::vector<uint8_t> got(utf8.size());
            sample::check(pl_read_received(target,&from.fingerprint,&id,0,got.data(),got.size(),&count));
            CHECK(got == utf8 && count == utf8.size());
            CHECK(pl_read_received(foreign,&from.fingerprint,&id,0,got.data(),got.size(),&count) == PL_NOT_FOUND);
        }
    }
    sample::check(pl_sim_set_reachable(sim.handle,left.handle,right.handle,0));
    sim.advance(5000);
    sample::check(pl_sim_set_reachable(sim.handle,left.handle,right.handle,1));
    sim.advance(1000);
    sample::check(pl_list_transfers(a,nullptr,0,&count));
    CHECK(count == 200);
    sample::check(pl_list_transfers(b,nullptr,0,&count));
    CHECK(count == 200);
    sample::check(pl_list_transfers(foreign,nullptr,0,&count));
    CHECK(count == 0);
    pl_event event{};
    event.size = sizeof(event);
    event.abi_version = PL_ABI_VERSION;
    sample::check(pl_poll_events(a,&event));
    CHECK(event.type == PL_EVENTS_OVERFLOW);
    CHECK(pl_send_text(a,ap.handle,utf8.data(),utf8.size(),&event.transfer) == PL_DISCONNECTED);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
