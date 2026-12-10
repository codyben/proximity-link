#pragma once
#include <pl/simulator.h>
#include <array>
#include <stdexcept>
#include <source_location>
#include <string>

namespace sample {
inline void check(pl_result value, std::source_location where = std::source_location::current()) {
    if (value != PL_OK) throw std::runtime_error(std::string(where.file_name()) + ":" +
         std::to_string(where.line()) + " ProximityLink status " + std::to_string(value));
}
struct Simulator {
    pl_simulator* handle{};
    explicit Simulator(uint32_t slice = 20, uint32_t reverse = 20,
                       uint32_t latency = 0, uint32_t bandwidth = 0) {
        const pl_sim_config cfg{sizeof(cfg),PL_ABI_VERSION,slice,reverse,latency,bandwidth};
        check(pl_sim_create(&cfg,&handle));
    }
    ~Simulator() { if (handle) pl_sim_destroy(handle); }
    Simulator(const Simulator&) = delete;
    void advance(uint32_t ms = 0) { check(pl_sim_advance(handle,ms)); }
};
struct Node {
    pl_runtime* handle{};
    Node(const Simulator& sim, const char* dir = nullptr, const uint8_t* seed = nullptr) {
        const pl_config cfg{sizeof(cfg),PL_ABI_VERSION,sim.handle,dir,seed};
        check(pl_create(&cfg,&handle));
    }
    ~Node() { pl_destroy(handle); }
    Node(const Node&) = delete;
    pl_service* service(pl_uuid id, uint32_t flags = 0, const pl_schema* schema = nullptr,
                        uint64_t quota = 0) {
        pl_service* out{};
        const pl_service_config cfg{sizeof(cfg),PL_ABI_VERSION,id,1,
                                    static_cast<uint16_t>(schema ? 1 : 0),schema,quota,flags};
        check(pl_register_service(handle,&cfg,&out));
        check(pl_set_discoverable(out,1));
        return out;
    }
    void start() { check(pl_start(handle)); }
};
inline pl_peer_info peer(pl_service* service) {
    pl_peer_info out{};
    uint32_t count{};
    check(pl_list_peers(service,&out,1,&count));
    if (count != 1) throw std::runtime_error("Expected one compatible peer");
    return out;
}
inline pl_transfer_info status(pl_service* service, const pl_fingerprint& peer,
                               const pl_uuid& id, uint32_t inbound) {
    pl_transfer_info out{};
    out.size = sizeof(out);
    out.abi_version = PL_ABI_VERSION;
    check(pl_get_transfer(service,&peer,&id,inbound,&out));
    return out;
}
}
