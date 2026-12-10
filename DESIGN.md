# ProximityLink SDK design contract

Standalone SDK extraction, 10 December 2026. Package 0.2.0 development snapshot,
C ABI 2, wire major 2, durable store format 5.

## Product boundary

The primary product is a UI-free embeddable C++20 library with a fixed-width C
API, installable CMake package and independent consumer examples. The host owns
permissions, radio discovery/advertising, ordered link adapters, one serialized
executor, identity-seed protection, private storage, user consent and media I/O.
The core owns framing, cryptography, service routing, quotas, reliable objects,
signed room gossip, call state and bounded media queues. It contains no Android,
Nearby, browser or platform UI code. There is no cross-process radio broker.

Public contracts are `include/proximitylink.h`, `include/pl/transport.h` and the
optional `include/pl/simulator.h`. Consumers must build with installed artifacts
without private SDK headers. Follow [hosting the SDK](docs/sdk.md) for ownership,
serialization and buffer lifetimes. Native transport support is an adapter API,
not proof that a platform's Bluetooth hardware is supported.

## Active security and wire contract

[docs/wire.md](docs/wire.md) defines the current encoding. Exact OpenSSL 3.5.10
provides TLS 1.3, X25519MLKEM768, mutual ML-DSA-65 and AES-256-GCM; SHA-256
derives identity fingerprints. No legacy protocol negotiation, RSA profile or
old-store migration is implemented. Fresh sessions and exporter-bound identity
confirmation precede content. First-contact identity is unverified until the
host compares full fingerprints out of band. Namespace matching is routing,
not proof of application ownership or human identity.

All logical content and authorization is scoped by registered service UUID and
version. Reject unknown schemas and conflicting manifests before staging.
Direct objects remain end-to-end between their peers. Public rooms use bounded
signed gossip; relays can read public content. Signed plaintext room delivery
requires explicit per-room opt-in at both endpoints. It grants no plaintext
permission for direct objects or calls. Confidential invite-only group policy
from the separate Nearby consumer is not an SDK room-security feature.

## Reliability and resource invariants

- Pairing-free ordered BLE GATT is the intended baseline. Adapters feed bytes in
  order, respect partial acceptance and detach on an ambiguous write. A new link
  creates a fresh authenticated session; logical objects resume independently.
- Eight concurrent links is a software ceiling including unauthenticated links;
  radio capacity may be lower. Services, schemas, event queues, caches and
  transfers remain bounded by the public API and wire limits.
- Files and arbitrary finite objects are at most 64 MiB by default. Known-length
  sequential input is completely staged and hashed before its offer. Optional
  BSD-2-Clause LZ4 uses a bounded indexed snapshot and original-byte SHA-256.
- Explicit receive consent precedes payload acceptance. Persistent mode commits
  bytes and receive ranges atomically in SQLite with synchronous EXTRA before
  ACK. Immutable outbound snapshots survive restart. COMPLETE means verified
  remote completion, not a successful radio write. Preserve completion
  tombstones and existing retention, admission and quota rules.
- Room text remains at most 1 KiB. Public relay is best effort with a three-hop
  budget, bounded inventories, signatures, cache, rate limits and deduplication.
  No private-message or media relay is added.

## Optional media and unchanged acceptance gates

Calls require explicit per-call acceptance. The accepted native CoC lane uses
a fresh TLS session bound to both identities, the parent exporter, service,
call, profile and one-use token. Passing the media admission probe and a current
`capture_allowed` query are required before capture. Media failure ends the
call while preserving text. No automatic bonding or capture is permitted.

Audio uses optional pinned Opus 1.6.1, mono 16 kHz, 320-sample/20 ms frames.
Keep the 100 ms outgoing audio queue, 500 ms video age/write deadline, 1.8 s
receive-stall limit and 30-minute call limit. Video is bounded to one JPEG of
at most 1,400 bytes, 128x96, 2 fps. Hosts must validate actual JPEG format and
dimensions before decoding. Reliable bulk queues cannot substitute for media.

Admission requires aggregate measured goodput at least 120 kbps, p95 probe RTT
at most 150 ms and no transmit backlog. Physical voice qualification remains
p95 mouth-to-ear at most 250 ms over a five-minute quiet-RF call, at most 2%
late/missing playout frames, and no crash or stall over 500 ms. Software media
tests do not meet the physical gate.

Baseline physical goals remain discovery p95 at most 10 s, connected 256-byte
text p95 at most 2 s, ten exact transfers, and reconnect p95 at most 15 s after
rediscovery. The original proposed idle battery budget is at most three
percentage points/hour above a no-app baseline on reference phones. These are
qualification targets, not guarantees or thresholds changed by this extraction.

## Qualification and history

Require Release CTest, installed-package consumers, boundary enforcement,
sanitizers, fuzzing, portable build coverage and independent security review.
Record physical text/file and A/V runs separately for each claimed device pair;
retain consent, durability and resource limits while establishing results.

The original [design](docs/history/DESIGN.md),
[implementation status](docs/history/IMPLEMENTATION_STATUS.md) and
[build log](docs/history/BUILD_LOG.md) are archived verbatim. They contain
superseded wire v1 and app-specific milestones. The original design's section
14 authorizes the v2 replacement. Earlier performance and hardware results
apply only to their recorded revisions. Current extraction evidence belongs in
the root status and build log; do not rewrite archived milestones.
