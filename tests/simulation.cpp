#include <pl/simulator.h>
#include <array>
#include <algorithm>
#include <iostream>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " << #x << '\n'; return 1; } } while (false)
#define OK(x) CHECK((x) == PL_OK)

int main() {
    for (auto slice : {1u,20u,244u,512u}) {
        pl_simulator* sim{};
        const pl_sim_config options{sizeof(options),PL_ABI_VERSION,slice,20,slice == 1 ? 0u : 1u,80000};
        OK(pl_sim_create(&options,&sim));
        pl_runtime *a{}, *b{};
        const pl_config config{sizeof(config),PL_ABI_VERSION,sim,nullptr,nullptr};
        OK(pl_create(&config,&a));
        OK(pl_create(&config,&b));
        CHECK(pl_sim_destroy(sim) == PL_CONFLICT);
        pl_service *a1{}, *a2{}, *a3{}, *b1{}, *b2{};
        pl_service_config svc{sizeof(svc),PL_ABI_VERSION,{{1}},1,0,nullptr,0,0};
        OK(pl_register_service(a,&svc,&a1));
        OK(pl_register_service(b,&svc,&b1));
        svc.id.bytes[0] = 2;
        OK(pl_register_service(a,&svc,&a2));
        OK(pl_register_service(b,&svc,&b2));
        svc.id.bytes[0] = 3;
        OK(pl_register_service(a,&svc,&a3));
        for (auto s : {a1,a2,a3,b1,b2}) OK(pl_set_discoverable(s,1));
        OK(pl_sim_set_roles(a,PL_SIM_CENTRAL));
        OK(pl_sim_set_roles(b,PL_SIM_PERIPHERAL));
        OK(pl_start(a));
        OK(pl_start(b));
        OK(pl_sim_advance(sim,5000));
        uint32_t count{};
        pl_peer_info p1{}, p2{};
        OK(pl_list_peers(a1,&p1,1,&count));
        CHECK(count == 1);
        OK(pl_list_peers(a2,&p2,1,&count));
        CHECK(count == 1 && p1.handle != p2.handle && !p2.verified);
        OK(pl_list_peers(a3,nullptr,0,&count));
        CHECK(count == 0);
        CHECK(pl_verify_peer(a2,p1.handle,&p1.fingerprint) == PL_DISCONNECTED);
        OK(pl_verify_peer(a1,p1.handle,&p1.fingerprint));
        OK(pl_list_peers(a1,&p1,1,&count));
        CHECK(p1.verified);
        OK(pl_list_peers(a2,&p2,1,&count));
        CHECK(!p2.verified);
        OK(pl_block_peer(a1,&p1.fingerprint,1));
        OK(pl_list_peers(a1,nullptr,0,&count));
        CHECK(count == 0);
        OK(pl_list_peers(a2,nullptr,0,&count));
        CHECK(count == 1);
        OK(pl_stop(b));
        OK(pl_start(b));
        OK(pl_sim_advance(sim,0));
        OK(pl_sim_inject(sim,a,b,PL_SIM_CORRUPT,34));
        OK(pl_sim_advance(sim,1000));
        pl_sim_stats stats{};
        stats.size = sizeof(stats);
        stats.abi_version = PL_ABI_VERSION;
        OK(pl_sim_get_stats(sim,&stats));
        CHECK(stats.links_failed == 1);
        for(unsigned retry=0;retry<10;++retry) { OK(pl_sim_advance(sim,1000)); }
        pl_peer_info reconnected{};
        OK(pl_list_peers(a2,&reconnected,1,&count));
        if(count != 1 || p2.handle == reconnected.handle) { pl_sim_get_stats(sim,&stats); std::cerr << "slice=" << slice << " count=" << count << " old=" << p2.handle << " new=" << reconnected.handle << " opened=" << stats.links_opened << " failed=" << stats.links_failed << "\n"; }
        CHECK(count == 1 && p2.handle != reconnected.handle);
        pl_destroy(b);
        pl_destroy(a);
        OK(pl_sim_destroy(sim));
    }
    {
        pl_simulator* sim{};
        const pl_sim_config options{sizeof(options),PL_ABI_VERSION,20,20,1,80000};
        OK(pl_sim_create(&options,&sim));
        const pl_config config{sizeof(config),PL_ABI_VERSION,sim,nullptr,nullptr};
        const pl_service_config cfg{sizeof(cfg),PL_ABI_VERSION,{{0x71}},1,0,nullptr,0,0};
        std::vector<pl_runtime*> nodes;std::vector<pl_service*> services;
        for(unsigned i=0;i<20;++i){pl_runtime* node{};pl_service* service{};OK(pl_create(&config,&node));nodes.push_back(node);OK(pl_register_service(node,&cfg,&service));services.push_back(service);OK(pl_set_discoverable(service,1));OK(pl_start(node));}
        OK(pl_sim_advance(sim,5000));
        uint32_t largest=0;
        for(auto* service:services){uint32_t count{};OK(pl_list_peers(service,nullptr,0,&count));CHECK(count>0&&count<=PL_MAX_DIRECT_PEERS);largest=std::max(largest,count);}
        CHECK(largest==PL_MAX_DIRECT_PEERS);
        for(auto* node:nodes)pl_destroy(node);
        OK(pl_sim_destroy(sim));
    }
    return 0;
}
