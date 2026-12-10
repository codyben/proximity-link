#include "../common/sim_pair.hpp"
#include <iostream>

int main() try {
    sample::Simulator sim;
    sample::Node warehouse(sim), dashboard(sim);
    const pl_uuid inventory{{0x55,0x68,0xb8,0x04,0xb3,0x67,0x4e,0x5c,0x91,0x65,0x8a,0xc2,0xe4,0xf4,0xef,0x7f}};
    const pl_schema schema{"inventory.snapshot",1};
    auto* source = warehouse.service(inventory,0,&schema);
    auto* target = dashboard.service(inventory,0,&schema);
    warehouse.start();
    dashboard.start();
    sim.advance();
    const auto to = sample::peer(source), from = sample::peer(target);
    // Deterministic CBOR map {"count": 42}.
    const std::array<uint8_t,9> snapshot{0xa1,0x65,'c','o','u','n','t',0x18,42};
    const pl_object_config cfg{sizeof(cfg),PL_ABI_VERSION,PL_KIND_APPLICATION,"application/cbor",
                               nullptr,schema.id,schema.version};
    pl_uuid id{};
    sample::check(pl_send_object(source,to.handle,&cfg,snapshot.data(),snapshot.size(),&id));
    sim.advance();
    const auto offer = sample::status(target,from.fingerprint,id,PL_INBOUND);
    if (offer.state != PL_WAITING_CONSENT || offer.schema_version != schema.version ||
        std::string_view(offer.schema) != schema.id)
        throw std::runtime_error("Unexpected inventory offer");
    sample::check(pl_accept_object(target,&from.fingerprint,&id,1));
    sim.advance();
    std::array<uint8_t,snapshot.size()> received{};
    uint32_t count{};
    sample::check(pl_read_received(target,&from.fingerprint,&id,0,received.data(),received.size(),&count));
    if (sample::status(source,to.fingerprint,id,PL_OUTBOUND).state != PL_VERIFIED ||
        count != received.size() || received != snapshot)
        throw std::runtime_error("Inventory content differs");
    std::cout << "Verified inventory count " << static_cast<unsigned>(received.back()) << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
