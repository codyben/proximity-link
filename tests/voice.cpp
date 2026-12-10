#include "../examples/common/sim_pair.hpp"
#include <algorithm>
#ifdef PL_COUNT_ALLOCATIONS
#include "../benchmarks/allocations.hpp"
#endif
#include <cmath>
#include <cstdint>
#include <iostream>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while (false)

namespace {
pl_call_info info(pl_service* service, pl_peer peer, const pl_uuid& id) {
    pl_call_info out{};
    out.size = sizeof(out);
    out.abi_version = PL_ABI_VERSION;
    sample::check(pl_get_call(service,peer,&id,&out));
    return out;
}
using Pcm = std::array<int16_t,PL_PCM_SAMPLES>;

void exchange() {
    using sample::check;
    sample::Simulator sim(244,244,1,80000);
    sample::Node source(sim), target(sim);
    auto* a = source.service(pl_uuid{{11}},PL_AUTO_TEXT);
    auto* b = target.service(pl_uuid{{11}},PL_AUTO_TEXT);
    auto* other_a = source.service(pl_uuid{{12}},PL_AUTO_TEXT);
    auto* other_b = target.service(pl_uuid{{12}},PL_AUTO_TEXT);
    source.start(); target.start(); sim.advance(1000);
    const auto ap = sample::peer(a), bp = sample::peer(b);
    const auto foreign = sample::peer(other_b);
    CHECK(pl_capabilities(source.handle) & PL_CAP_VOICE);
    CHECK(sample::peer(other_a).handle != ap.handle);
    Pcm sample{};
    pl_uuid id{};
    check(pl_start_call(a,ap.handle,&id));
    CHECK(!info(a,ap.handle,id).capture_allowed);
    CHECK(pl_submit_pcm(a,ap.handle,&id,sample.data(),sample.size()) == PL_POLICY);
    sim.advance(100);
    CHECK(info(b,bp.handle,id).state == PL_CALL_RINGING);
    CHECK(pl_accept_call(other_b,foreign.handle,&id,1) == PL_NOT_FOUND);
    CHECK(!info(b,bp.handle,id).capture_allowed);
    check(pl_accept_call(b,bp.handle,&id,1));
    CHECK(!info(b,bp.handle,id).capture_allowed);
    sim.advance(200);
    CHECK(info(a,ap.handle,id).state == PL_CALL_ACTIVE && info(b,bp.handle,id).state == PL_CALL_ACTIVE);

    Pcm left{}, right{}, decoded{};
    for (unsigned i = 0; i < left.size(); ++i) {
        left[i] = static_cast<int16_t>(6000*std::sin(i*0.125));
        right[i] = static_cast<int16_t>(5000*std::sin(i*0.25));
    }
    unsigned frames[2]{};
    std::uint64_t energies[2]{};
#ifdef PL_COUNT_ALLOCATIONS
    std::size_t allocations = 0;
    benchmark::AllocationCount count_allocations(allocations);
#endif
    for (unsigned i = 0; i < 21; ++i) {
        check(pl_submit_pcm(a,ap.handle,&id,left.data(),left.size()));
        CHECK(pl_submit_pcm(a,ap.handle,&id,left.data(),left.size()) == PL_BACKPRESSURE);
        check(pl_submit_pcm(b,bp.handle,&id,right.data(),right.size()));
        sim.advance(20);
        const auto playback = [&](unsigned side, pl_service* service, pl_peer peer) {
            const auto status = pl_poll_pcm(service,peer,&id,decoded.data(),decoded.size());
            if (status == PL_EMPTY) return;
            check(status);
            ++frames[side];
            for (const auto value : decoded) energies[side] += static_cast<std::uint64_t>(std::abs(value));
        };
        playback(0,a,ap.handle);
        playback(1,b,bp.handle);
    }
#ifdef PL_COUNT_ALLOCATIONS
    count_allocations.stop();
    CHECK(allocations == 0);
#endif
    CHECK(frames[0] >= 16 && frames[1] >= 16 && energies[0] > 50000 && energies[1] > 50000);
    CHECK(info(a,ap.handle,id).concealed == 0 && info(b,bp.handle,id).concealed == 0);
    check(pl_set_mute(a,ap.handle,&id,1));
    CHECK(!info(a,ap.handle,id).capture_allowed && info(b,bp.handle,id).capture_allowed);
    CHECK(pl_submit_pcm(a,ap.handle,&id,left.data(),left.size()) == PL_POLICY);
    check(pl_end_call(b,bp.handle,&id));
    CHECK(!info(b,bp.handle,id).capture_allowed);
    sim.advance(100);
    CHECK(info(a,ap.handle,id).state == PL_CALL_ENDED && !info(a,ap.handle,id).capture_allowed);
    CHECK(pl_submit_pcm(a,ap.handle,&id,left.data(),left.size()) == PL_POLICY);
}
void inadequate_link() {
    sample::Simulator sim(20,20,1,8000);
    sample::Node source(sim), target(sim);
    auto* a = source.service(pl_uuid{{2}});
    auto* b = target.service(pl_uuid{{2}});
    source.start(); target.start(); sim.advance(5000);
    const auto ap = sample::peer(a), bp = sample::peer(b);
    pl_uuid id{};
    sample::check(pl_start_call(a,ap.handle,&id));
    sim.advance(500);
    sample::check(pl_accept_call(b,bp.handle,&id,1));
    sim.advance(1000);
    CHECK(info(a,ap.handle,id).state == PL_CALL_ENDED && !info(a,ap.handle,id).capture_allowed);
    CHECK(info(a,ap.handle,id).result == PL_UNSUPPORTED);
    CHECK(info(b,bp.handle,id).state == PL_CALL_ENDED && !info(b,bp.handle,id).capture_allowed);
    CHECK(sample::peer(a).handle == ap.handle);
}
}

int main() try {
    exchange();
    inadequate_link();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
