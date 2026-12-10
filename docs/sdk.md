# Hosting the SDK

Build and install the SDK with CMake. Include `proximitylink.h` and link `ProximityLink::core`. Public headers expose the fixed-width ABI version independently of the CMake package version. Always initialize versioned structures with their full size and `PL_ABI_VERSION`. APIs return `pl_result` values. The simulator header is optional and solely for in-process hosts and testing.

The SDK-only CMake build requires exactly OpenSSL3.5.10 SSL/Crypto and a C++20 toolchain. SQLite and LZ4 ship in the tree. Use `tools/build_dependencies.py` for checksum-verified dependencies in the checkout; native OpenSSL configuration detects the POSIX host. For a cross-build, select the target CMake toolchain and target dependencies. The core contains no Android or app code. Use `-DBUILD_TESTING=OFF` when building only the library and headers for a device. [Build commands](building.md) · [Qualification status](../IMPLEMENTATION_STATUS.md)

1. Give the runtime a simulator or query capabilities before starting. Call `pl_start` only after your host's opt-in. Without a native backend, a runtime with no simulator returns `PL_UNSUPPORTED`.
2. Register each application service UUID, major version and supported schema versions. Enable service discovery explicitly. UUID membership provides compatibility and routing. Use explicit consent and compare the entire peer fingerprint out of band for sensitive interactions.
3. Run the SDK and simulator on one serialized executor. Calls can perform blocking file/SQLite work and belong off the UI thread. There are no hidden callbacks. Service handles expire when unregistered or when the runtime is destroyed. A peer token expires on disconnect or service revocation and cannot be reused on another service.
4. Read service-scoped peer and transfer state with list/get APIs. Poll events for offers, progress and terminal changes. When polling returns `PL_EVENTS_OVERFLOW`, resync with `pl_list_peers` and `pl_list_transfers`. A list call with zero capacity reports the needed count. List items are filled by the SDK.

The current public header defines `PL_MAX_DIRECT_PEERS` as8, the bounded
simultaneous link ceiling per runtime, including unauthenticated native links.
Simulator discovery and host-transport attach use the same ceiling; HELLO
advertises8 in its existing one-byte field. Radio adapters can support fewer
and should separately limit pending handshakes. The Python binding queries
the required peer count before allocating its list; it no longer truncates
at three. This beta intentionally changes the C ABI and wire major to2; compile all consumers against the new public header.
5. Call `pl_send_text`, `pl_send_object`, `pl_send_file` or `pl_send_stream` with the current peer token. File paths should come from host selection. The SDK snapshots file and stream data through bounded buffers and validates the eventual digest. Typed payloads must have a supported consumer schema. Verify the application's structured data after receiving it.
6. Present incoming file and application offers for explicit approval before calling `pl_accept_object`. The explicit `PL_AUTO_TEXT` policy applies only to text. Incoming completion permits segmented reads via `pl_read_received`. Export only to a host-selected destination. Display names from manifests never form storage paths.
7. Pause, resume and cancel are outbound controls. Incoming offers can be declined before acceptance. An outbound state of `PL_VERIFIED` follows a matching remote COMPLETE. After disconnect, a previously accepted transfer establishes a fresh secure session and queries persisted ranges. Transfer state uses fingerprint, direction, service scope and ID, independent of a live peer token.

For durable transfers, pass an app-private directory and the same64-byte secret random identity seed each time. Wire2 derives its ML-DSA seed as SHA-256 of `ProximityLink/IdentitySeed/v2` followed by all64 seed bytes. The host stores this seed in its platform keystore or equivalent. Only one runtime can open the directory at a time. Fingerprint verification and blocking persist separately for each service, and `pl_forget_peer` clears that service’s decisions. SQLite stages content in private, 64 KiB incremental BLOB blocks and commits bytes and range metadata atomically with rollback journaling and synchronous EXTRA. This substitutes a transactional BLOB for the design's separate private staging file and rename reconciliation. The host's filesystem protection covers the database. A call to `pl_discard_received` removes completed content while keeping its completion tombstone for seven days. Payload-free verified, failed and cancelled transfer metadata expires after that retention interval; admission prunes expired rows at most once a minute, and startup also prunes them. The global 4,096-row admission cap is unchanged. Incomplete/paused snapshots and completed payloads awaiting consumption are never pruned by this cleanup. Expiry uses the host wall clock; hosts should keep it reasonably accurate. Storage format5 accepts only fresh v2 stores. Versions1–4 and a different installation identity are refused without migration or automatic deletion. Keep old data with its original build if needed; use a new directory for beta.

See the sample consumers under `examples/`. Copy that directory outside the SDK tree and build its individual CMake projects with the installed SDK prefix. The CLI and inventory examples use separate namespaces and a simulator-local endpoint pair.

For a public room, explicitly subscribe with an application-defined room UUID and whether received messages may be carried onward. `pl_room_publish` creates a signed best-effort public message. `pl_room_list` provides the bounded cache for polling and event-overflow recovery. Use direct objects for private payloads. Room caches and relay state are currently in memory.

To send signed room text in plaintext on the wire, call `pl_room_subscribe_ex` with `PL_ROOM_ALLOW_PLAINTEXT`, then call `pl_room_publish_plaintext`. Both endpoints must enable the flag for that service and room. Nearby link observers can read the body and its signed metadata. Compatible peers can still verify the signing key and message contents. Add `PL_ROOM_RELAY` if received messages may be sent onward. Use `pl_room_subscribe` to return to encrypted-only room delivery. Previously accepted messages stay in the bounded cache until expiry or eviction. The existing `pl_room_publish` always uses TLS protection on each hop, including in rooms that also allow plaintext. Direct messages, objects, and calls use TLS throughout.

Native adapter authors can use the separate `pl/transport.h` C ABI. Opt in to host transport before starting the runtime. After an ordered native link has subscribed successfully, attach with its role and independent transmit/receive value limits. Feed bytes in order, peek a bounded transmit prefix, and commit only accepted bytes. On a lost or ambiguous partial write, detach and create a fresh link. Advance the host clock on the same executor. The peer/session, crypto, service routing and transfer implementation is shared with the simulator. The host transport capability bit means the ABI is available. An adapter still has to establish permission and hardware availability.

`pl_transport_peer(runtime, link, service, &peer)` resolves the authenticated, service-scoped peer for one native lane. It returns `PL_EMPTY` before authentication or when that service is unavailable, `PL_INVALID` for a service owned by another runtime, and `PL_DISCONNECTED` for a detached lane. This lets an adapter bind an explicitly accepted native media channel to the selected SDK peer without guessing from discovery order. It provides identity mapping, not an authenticated-upgrade transcript or capture consent. `pl_identity_fingerprint(runtime, &fingerprint)` returns only the local public identity for out-of-band comparison. These public operations are part of ABI2. Serialize them with the host executor. Query `pl_get_peer_security` for the authenticated fixed wire2 profile and service-specific human verification status.

An optional `-DPL_ENABLE_VOICE=ON` build uses pinned Opus1.6.1. The public call API
supports simulated audio and accepted native CoC audio/video. `pl_start_call_ex`
selects video explicitly. A successful offer is not capture consent: only a
current successful `pl_get_call` query with `capture_allowed` permits PCM capture.
Stop capture on mute/end/disconnect/query failure. No SDK API opens a microphone.

Submit16kHz mono320-sample PCM frames on the serial executor; poll decoded PCM
there too. Keep driver callbacks on bounded platform queues. The SDK provides
Opus, an8-slot jitter buffer, five outgoing frames, late discard and concealment.
Native calls remain PROBING until a fresh bound media session passes measured
admission. The simulated path uses its deterministic performance model and is
not hardware evidence.

The GATT peripheral opens an unbonded CoC listener and supplies its PSM using
`pl_call_media_listen`. The central reads `media_psm` from call state.
Both adapters attach the accepted socket with `pl_media_attach`. Opaque handles
are runtime-owned and expire with the call, parent connection or service policy.
Single-use token and parent exporter stay inside the SDK. Feed ordered prefixes
of at most4096bytes, call step, copy/write the borrowed peek bytes, and commit
only the prefix accepted by the socket. Never interleave records, retry an
ambiguous write, retain a borrowed pointer across call teardown or reuse a stale
handle. Detach ends the call. All operations use the same executor as chat.

Before media admission, both peers exchange100192-byte probes at20ms intervals,
ordered echoes and READY. Each side independently requires aggregate≥120kbps,
p95 RTT≤150ms and no transmit backlog. This is an admission observation, not
an RF capacity promise. SDK media queues retain the100ms audio/500ms video,
500ms whole-record write,1.8s stall and30min call bounds. Setup expires15s
after acceptance and offers30s after creation. Existing direct text survives
a media failure.

`pl_submit_video`/`pl_poll_video` carry at most one≤1400-byte JPEG frame,
≤128×96 and≤2fps. Hosts must validate JPEG dimensions/format before decoding;
the SDK validates the bounded envelope. No video decoder or UI lives in core.
Hosts own camera lifecycle policy and should stop camera capture and discard
pending UI images when hidden. Platform capture/playback code is outside this repository.

After completed local MTU negotiation, adapters may call
`pl_transport_set_limits` with actual transmit/receive limits≤512. Commit a
pending peek first. Never derive these limits from RSSI or a peer's claim.
The reliable lane and its authentication remain unchanged.


When `storage_directory` is null, payload snapshots and accepted incoming bytes live in owned memory for the lifetime of the runtime. The receiver applies bytes and progress on the serialized executor before ACK. This mode resumes across a link reconnect within the runtime. Supply a storage directory to recover transfers after process exit.

## File and binary object compression

Pass `PL_COMPRESS_IF_SMALLER` to `pl_send_file_ex`, `pl_send_object_ex` or `pl_send_stream` to request compression for a transfer. With a `PL_KIND_FILE` object configuration, a host can queue a compressed file directly by path.

```c
pl_uuid id;
pl_result queued = pl_send_file_ex(service, peer, &file_config, path,
                                   PL_COMPRESS_IF_SMALLER, &id);
```

When the peer has advertised support, the SDK hashes the original bytes and compresses each 64 KiB block as it reads the source. It sends the compressed format if the packed blocks save bytes after accounting for the index and extra manifest fields. Otherwise it sends the raw format. The raw format also applies while the peer has yet to advertise support. The original `pl_send_file` and `pl_send_object` calls use the raw format. File and binary object consent still applies.

Quotas, `total`, and SHA-256 describe the original bytes. During a compressed transfer, `bytes` reports proportional progress through the encoded checkpoints. After verification, `pl_read_received` accepts original byte offsets and decodes the requested blocks. The sender and receiver keep the same encoded snapshot across a reconnect or process restart, and the resumed peer must support LZ4. Use a compression-capable SDK when reopening a database that contains compressed transfers.

The SDK bundles LZ4 1.10.0 under BSD-2-Clause. The installed license is `share/licenses/ProximityLink/LZ4.txt` with the default CMake install layout. [Wire format](wire.md#optional-lz4-object-compression) · [LZ4 license](../third_party/lz4/LICENSE)

### Streaming sources

Use `pl_send_stream` for a finite source with a known byte length up to 64 MiB, such as a pipe carrying a sized export. The SDK calls the reader synchronously on the serialized executor. The reader may return any positive count up to the supplied capacity, which is at most 64 KiB. Use a zero count to report EOF. The SDK checks for EOF after the declared byte length and returns `PL_IO` if the length differs. A reader can abort by returning a non-`PL_OK` result. That result is passed through and the SDK discards the partial snapshot. The callback can use the supplied buffer only during the call and must not call back into the SDK.

```c
#include <stdio.h>
#include <proximitylink.h>

static pl_result read_source(void *context, uint8_t *buffer, uint32_t capacity,
                             uint32_t *count) {
    FILE *source = context;
    *count = (uint32_t)fread(buffer, 1, capacity, source);
    return ferror(source) ? PL_IO : PL_OK;
}

pl_result queue_stream(pl_service *service, pl_peer peer, const pl_object_config *config,
                       FILE *source, uint64_t length, pl_uuid *id) {
    return pl_send_stream(service, peer, config, length, read_source, source,
                          PL_COMPRESS_IF_SMALLER, id);
}
```

The call reads the source sequentially and finishes staging and hashing the snapshot before the SDK sends an offer. The host can close the source when the call returns. Set `flags` to zero for a raw stream. Supply a private storage directory to stage the payload in SQLite and resume after process exit. With ephemeral storage, the runtime keeps the snapshot in memory. Live media uses separate APIs and queues.
