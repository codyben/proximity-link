#ifndef PROXIMITYLINK_TRANSPORT_H
#define PROXIMITYLINK_TRANSPORT_H
#include <proximitylink.h>
#ifdef __cplusplus
extern "C" {
#endif

/* For native adapters only. The host supplies an ordered reliable byte lane and runs
   all calls on the runtime executor. All handles are local and monotonic. */
typedef uint64_t pl_link;
typedef struct {
    uint32_t size, abi_version;
    uint32_t initiator;
    uint32_t max_transmit, max_receive;
} pl_link_config;
PL_API pl_result pl_use_host_transport(pl_runtime*);
PL_API pl_result pl_transport_attach(pl_runtime*, const pl_link_config*, pl_link*);
/* Update only from the adapter's completed local MTU negotiation. A pending
   peek must be committed first; the reliable byte stream is unchanged. */
PL_API pl_result pl_transport_set_limits(pl_runtime*, pl_link, uint32_t max_transmit, uint32_t max_receive);
PL_API pl_result pl_transport_feed(pl_runtime*, pl_link, const uint8_t*, uint32_t length);
/* Peek copies one piece. Commit only after the native transport accepts that prefix.
   Close on an ambiguous write or lost bytes. Retrying a peek before commit is safe. */
PL_API pl_result pl_transport_peek(pl_runtime*, pl_link, uint8_t*, uint32_t capacity, uint32_t* length);
PL_API pl_result pl_transport_commit(pl_runtime*, pl_link, uint32_t length);
PL_API pl_result pl_transport_detach(pl_runtime*, pl_link);
PL_API pl_result pl_transport_step(pl_runtime*, uint32_t elapsed_ms);
/* Resolve this native lane's authenticated, service-scoped peer. PL_EMPTY while
   handshaking or when that service is unavailable; never exposes another lane.
   Required to bind an optional native media channel to the selected SDK peer. */
PL_API pl_result pl_transport_peer(pl_runtime*, pl_link, pl_service*, pl_peer_info*);

#ifdef __cplusplus
}
#endif
#endif
