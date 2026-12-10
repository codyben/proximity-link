#ifndef PROXIMITYLINK_SIMULATOR_H
#define PROXIMITYLINK_SIMULATOR_H
#include <proximitylink.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t size, abi_version;
    uint32_t forward_slice, reverse_slice; /* 1..512 bytes per acknowledged operation */
    uint32_t latency_ms; /* One-way latency per acknowledged slice */
    uint32_t bytes_per_second; /* Per direction. Zero runs at unlimited virtual bandwidth. */
} pl_sim_config;
typedef struct {
    uint32_t size, abi_version;
    uint64_t slices, wire_bytes, links_opened, links_failed;
} pl_sim_stats;

/* A simulator must outlive all runtimes using it. A busy simulator is not destroyed. */
PL_API pl_result pl_sim_create(const pl_sim_config*, pl_simulator**);
PL_API pl_result pl_sim_destroy(pl_simulator*);
PL_API pl_result pl_sim_advance(pl_simulator*, uint32_t milliseconds);
PL_API pl_result pl_sim_get_stats(pl_simulator*, pl_sim_stats*);
PL_API pl_result pl_sim_set_reachable(pl_simulator*, pl_runtime*, pl_runtime*, uint32_t);
enum { PL_SIM_CENTRAL = 1, PL_SIM_PERIPHERAL = 2 };
/* Set a SQLite page limit for persistent storage or a 4 KiB-page payload budget for ephemeral storage. */
PL_API pl_result pl_sim_set_storage_limit(pl_runtime*, uint32_t pages);
PL_API pl_result pl_sim_set_roles(pl_runtime*, uint32_t roles);
enum { PL_SIM_CORRUPT = 1, PL_SIM_DISCONNECT = 2 };
/* Test-only authenticated hostile application record. Both endpoints must be simulated. */
PL_API pl_result pl_sim_send_record(pl_service*, pl_peer, uint32_t opcode, uint32_t stream,
                                   const uint8_t* payload, uint32_t length);
/* Single-use fault after N stream bytes from sender. The link fails closed. */
PL_API pl_result pl_sim_inject(pl_simulator*, pl_runtime* sender, pl_runtime* receiver,
                              uint32_t fault, uint64_t after_bytes);

#ifdef __cplusplus
}
#endif
#endif
