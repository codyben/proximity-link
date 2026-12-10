# ProximityLink — pairing-free proximity communication

**Engineering design and implementation PRD**  
Revision 0.2 · 27 November 2026 · Proposed, not hardware validated

## 1. Executive summary

Build a local-first, account-free communications SDK and reference chat application for Android, iOS, Windows, macOS and Linux. Devices discover each other using Bluetooth LE and automatically establish temporary, unbonded GATT connections when their users enable nearby participation. The application provides a nearby public room, direct messages and arbitrary binary object transfer, not merely strings. A recipient can optionally accept a voice call, establish an explicitly authorized application-level peer relationship, and upgrade the underlying link to a more suitable transport. OS-level pairing is permitted only as an explicit optional upgrade; it is not a dependency of chat or file transfer.

**Product boundary: SDK/API first, chat app second.** ProximityLink is a general-purpose proximity networking library that independent applications can embed to discover compatible nearby services, exchange structured or opaque binary data, transfer files and optionally establish direct voice sessions. The chat app is the first reference consumer of the public API, not a privileged owner of the network stack. Deliver the SDK, documentation, bindings and standalone examples as separately buildable artifacts. No consumer must install or launch the chat app, implement GATT, understand fragmentation, or manage peer sockets itself.

The key design principle is that **text, files and other application data share a reliable fragmented object transport**. Voice uses a separate deadline-sensitive media path. A file may be transferred directly over the very same GATT link used for text, without internet access, although large files will be much faster over a negotiated Wi-Fi link.

### 1.1 Scope and assumptions

- Native apps installed on participating devices; no root, jailbreak, special driver or Google Play Services requirement.
- No router, cellular data, server, cloud account or DNS dependency for the Bluetooth baseline.
- Pairing-free means no required OS Bluetooth pairing or bonding. Temporary BLE connections are permitted and usually invisible to the user. Initial OS permissions still require consent.
- Public chat is readable by participating peers, not confidential. Private messages and files are direct, encrypted and integrity protected; first-contact identity verification is optional but clearly indicated.
- Voice pairing means a user-approved application trust/call handshake by default. Offer explicit OS pairing only if a selected radio transport needs it, or if the user chooses a secured Bluetooth link. Do not silently pair.
- Initial release is foreground-first. Background discovery and locked-screen calls are platform-dependent enhancements, not guaranteed cross-platform behavior.
- No voice relay, group voice, internet bridge, remote execution, automatic file opening, global user directory or guaranteed emergency delivery in v1.

### 1.2 Requirements and success criteria

| ID | Requirement | Release gate |
|---|---|---|
| R1 | Discover nearby users without OS pairing | Android ↔ iPhone ↔ Windows proof on unbonded devices |
| R2 | Nearby public text and direct messages | Delivery confirmed by recipient; deduplication after reconnect |
| R3 | Arbitrary binary objects | Exact round-trip for every byte value, empty object, UTF-8, random binary and files |
| R4 | Fragmentation and resumable transfer | 1 MiB file over 20-byte GATT values; recover after link/process interruption |
| R5 | Consent and privacy | No microphone before call acceptance; no file writes beyond staging before offer accepted |
| R6 | Optional direct voice | Validated full-duplex on each supported transport/device combination; push-to-talk fallback |
| R7 | No infrastructure | Test with Wi-Fi/cellular disabled and Bluetooth re-enabled |
| R8 | Cross-platform SDK | Shared C++ codec/state machine passes identical fixtures on all target OSes |
| R9 | Resource limits | Fuzz and fault tests show bounded memory, disk, queues and connection attempts |
| R10 | Graceful degradation | Unsupported radio or permission never crashes or promises unavailable features |
| R11 | Standalone reusable SDK | Fresh third-party example builds against installed SDK only; no chat source or runtime dependency |
| R12 | Application-scoped routing and policy | Two independent application namespaces share protocol implementation without cross-delivery, unintended discovery or trust leakage |
| R13 | General-purpose API | Independent examples send arbitrary bytes, typed data and resumable files using documented public calls |
| R14 | API stability and distribution | Versioned C ABI, language bindings, package smoke tests and compatibility fixtures; UI-free core builds independently |

## 2. Architecture

```mermaid
flowchart TD
  UI[Reference chat app] --> API[Public SDK API / language bindings]
  GAME[Independent game / collaboration app] --> API
  OTHER[File sharing / CLI / other apps] --> API
  API --> NS[Application service registry / scoped policy]
  NS --> CORE[C++20 event loop and peer manager]
  CORE --> CHAT[Optional generic pub/sub and room synchronization]
  CORE --> OBJ[Binary object / transfer service]
  CORE --> CALL[Call signaling and media engine]
  CORE --> TRUST[Identity / trust / secure sessions]
  CHAT --> DB[(SQLite / private staging)]
  OBJ --> DB
  CHAT --> SCHED[Priority scheduler / record codec]
  OBJ --> SCHED
  CALL --> SCHED
  TRUST --> SCHED
  SCHED --> GATT[BLE GATT: mandatory]
  SCHED --> COC[LE L2CAP CoC: optional]
  SCHED --> WIFI[Local Wi-Fi: optional]
  CALL --> AUDIO[Opus / AEC / jitter buffer / platform audio]
```

The core has no dependency on chat UI, chat-specific database schemas, app resources or consumer business logic. Public room/chat conveniences are optional SDK modules layered on the general object and event APIs; the reference application owns rendering, chat history presentation and product-specific UX. Platform permission prompts, file selection, and voice consent are mediated by the host app, never silently initiated by core policy.

Implement portable C++20 with CMake and a stable C ABI; Kotlin/JNI, Swift/Objective-C++, Windows C++/WinRT and Linux D-Bus adapters. Use an event-driven core, a serial executor for each peer state machine, separate bounded storage and audio workers, and explicit cancellation tokens. Never block a Bluetooth callback or real-time audio callback. Avoid passing OS-specific device IDs into the application identity layer. Native radio libraries may be evaluated, but do not adopt one that cannot implement both GATT central and peripheral roles.

### 2.1 Transport policy

| Transport | Role | Android | iOS | Windows | macOS | Linux |
|---|---|---|---|---|---|---|
| Legacy BLE UUID advertising | Discovery | Yes* | Foreground* | Adapter dependent | Adapter dependent | Adapter dependent |
| BLE GATT | Baseline text/files/control | Yes* | Yes* | Yes* | Yes* | Yes* |
| LE L2CAP CoC | Bulk / voice upgrade | API 29+ | Core Bluetooth | Not baseline | Core Bluetooth | BlueZ/Linux sockets |
| Local IP (TCP/TLS; future QUIC) | Bulk / voice upgrade | Yes | Yes | Yes | Yes | Yes |
| Wi-Fi Direct | Optional infrastructure-free IP | Yes* | No public generic API assumed | Candidate | Not baseline | Candidate |
| Wi-Fi Aware | Optional infrastructure-free IP | API 26+, hardware dependent | iOS 26+, entitlement/pairing | Not baseline | Not baseline | Experimental |
| Arbitrary BLE broadcast payload | Optional nonessential optimization | Yes* | Restricted | Adapter dependent | Restricted | Adapter dependent |

* Capability checks required. A pairing-free GATT client requires a reachable GATT server; two central-only devices cannot form a direct BLE link. A successful platform capability report is not evidence of a successful mixed-vendor link.

Do not require extended advertising, service-data payloads, arbitrary MAC access, monitor mode, Bluetooth Classic profiles, or Apple-specific peer-to-peer Wi-Fi. Apple advertising supports a limited set of fields and background advertisements may not be visible to non-Apple scanners [S3–S4]. Windows peripheral support is adapter dependent [S5–S6].

### 2.2 Capability negotiation and routing

Runtime HELLO reports protocol versions, central/peripheral roles, max record, GATT write and notification limits, support for unbonded CoC, local IP, audio codecs, max concurrent peers and transfer limits. Treat remote limits as claims, clamp to local limits and probe actual link performance. Every capability expires when the underlying link changes. After authentication, exchange a bounded application-service registry in HELLO (see §10.2), and expose only peers with a matching enabled service to consumer APIs. Unknown service IDs do not imply compatibility. The link may carry multiple mutually registered services within one host process, subject to independent authorization.

Selection order: GATT for discovery/control; for files prefer an already-authorized and verified local IP path, then CoC, then GATT. Voice prefers low-latency verified local IP, then dedicated CoC, then GATT only if measured performance is adequate. Never trigger OS pairing automatically. If no common voice path exists, offer push-to-talk or voice clips rather than a broken call.

### 2.3 SDK deployment and sharing model

- **v1: embeddable library.** Each host app embeds the SDK and owns its process, radio permissions, foreground/background lifecycle, keys, storage and consent UI. Consumers do not depend on a ProximityLink installation, cloud API or HTTP service. Cross-device interoperability requires a compatible application service registered on both ends, not merely the same SDK binary.
- One SDK runtime per host process coordinates multiple registered services and shares eligible radio connections. Do not create independent scanners or advertisers for each logical service. Use per-service routing and policy over a common authenticated link. The radio is a constrained shared resource; report role conflicts or exhaustion explicitly.
- Independent apps on the same physical phone remain isolated OS processes. Do not assume their radios, GATT servers, storage, identities, or permissions are shared. Concurrent advertising of the same UUID by independent processes can be ambiguous or unsupported; v1 makes no guarantee of simultaneous independent app operation on one device. Validate and document platform-specific coexistence; offer explicit retry or foreground ownership rather than silently dropping traffic.
- **Future optional broker:** a separately designed local service/daemon could multiplex radio ownership across authorized apps on platforms that permit it (e.g. Android bound service or desktop IPC). Require OS-authenticated callers, namespace authorization, independent revocation, quotas and no implicit access to other apps' keys or content. iOS does not offer a general always-running third-party cross-app daemon; no broker is required for v1. No generic local HTTP listener exposed by default.

## 3. Discovery, peer lifecycle and user experience

Each active SDK runtime advertises one ProximityLink-specific 128-bit service UUID in a connectable legacy advertisement and scans for it. The universal advertisement contains no username, long-term identity, private data or file bytes. On Android/other compatible platforms an optional beacon optimization can be explored after v1; it cannot be necessary for interoperability. Do not overload iOS local name or UUIDs with arbitrary message data.

Initial suggested values: scan/advertise while user-enabled, 3 active peers per device (adjustable based on capability), 20 s discovery stale timeout, 30 s idle disconnect, 2 concurrent handshakes, randomized 0.25–1 s connect jitter, exponential retry 1–60 s. Reserve one connection opportunity for an explicit user action where feasible. RSSI is a rough proximity signal, not a distance measurement or proof of physical presence.

Capacity follow-up authorized 29 November 2026: the portable SDK's bounded
simultaneous-link ceiling and advertised HELLO capability are now **8**,
including unauthenticated native links. Nearby 0.10 Android/Linux adapters
admit up to that ceiling while bounding unauthenticated connection attempts at
two; actual radio capacity may be lower. Public room relay retains three hops
and its existing quotas. The separate consumer's private roster expands to64,
with fresh authenticated support checks before sending expanded-room keys or
text. This does not add private relay, offline room-text queues, group calls,
an SDK UI dependency, a wire-layout/ABI change or a hardware capacity claim.

Battery follow-up authorized 30 November 2026: the separate Nearby0.10.1
consumer coalesces transport callbacks, slows hidden idle maintenance and
avoids rebuilding unchanged state. Android12+ requests low-power discovery
while hidden, with roughly30s new-device discovery as an expectation under
OS scheduling; Android10/11 retains its background scan restriction. Hidden
advertising uses low power and idle RSSI polling stops. This does not alter
SDK timers, quotas, consent, durable receipts or media acceptance thresholds;
the original reference-phone battery budget remains a measurement gate.

```text
DISABLED -> DISCOVERING -> CONNECTING -> GATT_READY -> HANDSHAKING
  -> ESTABLISHED -> IDLE/DRAINING -> DISCONNECTED -> BACKOFF -> DISCOVERING
```

A peer may appear as an anonymous nearby participant until the handshake reveals its identity. Both sides can initiate simultaneously; after authenticated identity exchange, keep the link initiated by the lexicographically lower peer ID if both directions exist, otherwise retain the sole working link. Use the transport's local ephemeral connection handle before authentication, never a randomized Bluetooth address as a durable key. Mark disconnected peers stale, not online. Backoff is per candidate and globally rate limited.

UI: opt-in discoverability, nearby peer list, local room, direct conversation, send file, transfer progress/cancel, trust status, call/accept/reject, microphone mute, relay toggle, block/report locally, clear history and disable all radios used by the app. Disabling discoverability closes listeners and active sessions unless the user explicitly keeps a call alive. Blocking a known identity stops new application sessions and forwarding from it; it cannot stop radio broadcasts or newly generated identities.

## 4. Identity, trust and security

### 4.1 Security model

Use a reviewed Noise Protocol Framework implementation (`Noise_XX_25519_ChaChaPoly_SHA256`) for fresh direct sessions over reliable ordered transports [S10]. Do not implement cryptographic primitives or invent key exchange. Each installation has an X25519 static key and a separate Ed25519 signing key generated by a cryptographically secure RNG; store private keys in OS-protected storage (or wrap in an OS-managed key). The peer ID is SHA-256 of the Ed25519 public key. Use the complete 32-byte identifier in security-sensitive code. Display a shortened fingerprint only as a UI hint.

After Noise completes, exchange signed IDENTITY records binding the signing key to the Noise static public key, role, protocol version and handshake transcript hash using an unambiguous canonical encoding and a domain separator. Verify signatures before accepting capabilities, content or upgrades. Authenticate peer IDs against the trusted key store when present. Unknown identities are trust-on-first-use (TOFU); mark unverified, optionally require an out-of-band QR or full fingerprint comparison for sensitive transfers or calls. A first-contact MITM remains possible absent external verification; encryption is not proof of real-world identity. Reject silent key changes and offer explicit reset/forget controls. Noise session keys are never reused after reconnect.

Noise handshake frames are bounded and distinct from encrypted application records; allow only expected handshake sequence. Establish a new Noise session for every new reliable link, binding its prologue to the application service and protocol version. For an upgrade additionally bind the parent session transcript hash, one-time random upgrade ID and intended transport; confirm both authenticated peer IDs match the parent. Reject unsolicited, expired, replayed or mismatched upgrades. Never use OS pairing alone as application authorization.

### 4.2 Public vs private

Direct chat, files and calls are encrypted between their actual endpoints. v1 does not forward private messages through third parties. Public room messages have origin signatures over canonical immutable message fields including the application service ID, enabling relays without impersonating the original signer. Include the signing public key for unknown origins and derive peer ID from it. Hop limits are mutable forwarding metadata and not evidence of actual distance. Relays see public content. Public messages are not anonymous against nearby observers who participate in the protocol. Do not publish a private file offer to the mesh.

Applications can opt in to signed plaintext text per room. Plaintext exposes the body and signed metadata to observers of the link. The origin explicitly selects plaintext for each publication, and each hop requires opt-in on both authenticated endpoints. A signed envelope version binds the origin's transport choice. The encrypted subscription and request flow is specified in [wire encodings](docs/wire.md).

### 4.3 Optional pairing for voice

Distinguish three separate actions: accepting this call, optionally trusting this peer for future interactions, and optionally authorizing operating-system radio pairing. Call acceptance is required every call, even for trusted peers. An application-level trust relationship may be persisted only if selected. OS pairing is never needed for baseline chat or files and never an automatic fallback. If a voice upgrade requires OS pairing and is declined, retain chat and try unbonded voice only if supported. Users can remove application trust without removing OS bonds; explain that OS bond removal may require system settings.

## 5. Binary wire protocol v1

The following is a proposed wire contract to freeze after fixture tests and security review. All integers are unsigned little-endian unless noted. No native struct packing, unchecked offset arithmetic, implicit null terminators, platform endianness, or JSON base64 for files. Unknown mandatory record types close the session; unknown optional types may be skipped if length-valid. Negotiate major version before content. Use a single standard CBOR profile for structured metadata (RFC 8949 deterministic encoding, no indefinite lengths, no duplicate keys, bounded nesting, no floats in signed fields) [S11]. Binary data remains raw.

### 5.1 Three layers

1. **Link slicing:** fit ordered bytes into GATT attribute value limits or use native stream writes on CoC/TCP. No object semantics here.
2. **Secure records:** bounded, length-delimited Noise transport messages, authenticated in sequence per direction.
3. **Logical objects:** independently addressable, resumable byte ranges with transfer IDs, digest, ACKs, deduplication and disk-backed reassembly. This is the layer shared by text, images, arbitrary files and future application types.

A file can exceed record size and a record can exceed one GATT write. Do not confuse these two fragmentation layers.

### 5.2 GATT service profile

Reserve the following UUID namespace for this prototype (replace with project-owned UUIDs before public release, then freeze).

| Attribute | UUID | Properties |
|---|---|---|
| Primary service | `86ad0000-92e4-4cf5-b43a-6e8bc631a001` | Connectable service |
| RX reliable | `86ad0001-92e4-4cf5-b43a-6e8bc631a001` | Write with response |
| TX reliable | `86ad0002-92e4-4cf5-b43a-6e8bc631a001` | Indicate + CCCD |
| RX fast (optional) | `86ad0003-92e4-4cf5-b43a-6e8bc631a001` | Write without response |
| TX fast (optional) | `86ad0004-92e4-4cf5-b43a-6e8bc631a001` | Notify + CCCD |

Client subscribes to TX reliable and writes RX reliable. Server sends to the correct subscribed peer, not all subscribers. Start with non-link-encryption-required attributes; all sensitive values remain protected by Noise. The mandatory reliable lane uses acknowledged operations; platform callbacks, timeouts and bounded queues control send readiness. ATT acknowledgment is not an application durable-delivery receipt. Optional fast lane is excluded from initial wire implementation until independent sequencing, flow control and recovery have been specified and verified; never mix it into the ordered Noise stream casually.

Treat reliable GATT values as sequential pieces of a byte stream in each direction. Maximum write/indication size is queried per direction and peer; conservatively start at 20 bytes (default ATT MTU 23 minus 3). Larger MTUs are an optimization. Serialize operations and do not depend on a specific Android requested MTU. If a platform cannot guarantee ordered loss-free delivery for the selected lane, fail the lane, reset the session and resume logical objects; no silent byte insertion or retry of an ambiguous partial record. CoC/TCP likewise use incremental reads/writes; never assume one read equals one record.

### 5.3 Record envelope

```text
uint16 length_and_kind             # low 15 bits give the length excluding the prefix
byte[body_length] body              # handshake, Noise ciphertext, or signed plaintext room envelope
```

Connection state determines whether an untagged body is the next Noise handshake message or a transport ciphertext. The optional signed plaintext room frame sets bit 15 of the length after authenticated room opt-in. The low 15 bits give its CBOR envelope length, capped at 1271 bytes. Only the requested version `2` room envelope can use this frame, and it leaves Noise counters unchanged. Reject zero length, lengths above the corresponding cap, incomplete prefix/body after timeout (initial 10 s, adapt for slow links) and Noise authentication failures. Close on malformed framing; do not scan for a magic number. Noise transport ciphertext includes its authentication tag; the two-byte length is a bounded framing hint, not trusted application metadata. Corruption of framing must fail closed. Once decrypted, parse:

| Field | Bytes | Description |
|---|---:|---|
| type | 1 | Record opcode |
| flags | 1 | Bit 0 = optional/ignorable type, others reserved zero |
| stream_id | 2 | 0 control; 1 chat; 2 bulk; 3 voice (logical, not a separate radio) |
| payload | variable | Type-specific bytes, exactly remaining plaintext |

Maximum plaintext 4080 bytes for the selected AEAD tag length of 16; max application payload 4076. Validate stream/type mapping and state transitions before dispatch. Reliable ordered Noise counters are implicit. Encrypt once immediately before transmission; after a partial record is emitted, finish it or close and establish a new session. Do not reorder already-encrypted records, skip ciphertext records or reuse a nonce. Schedule priorities before record encryption.

### 5.4 Record types

| Opcode | Name | Purpose |
|---|---|---|
| 0x01 | IDENTITY | Authenticated peer identity binding |
| 0x02 | HELLO | Versions and capabilities |
| 0x03/04 | PING/PONG | Link health |
| 0x05 | ERROR | Bounded error code, optional diagnostic |
| 0x06 | ROOM_PLAINTEXT_SUBSCRIPTION | Optional authenticated opt-in for signed plaintext in one room |
| 0x07 | TRANSFER_COMPRESSION | Optional authenticated capability for indexed LZ4 objects |
| 0x10 | ROOM_MESSAGE | Signed small public message, canonical CBOR |
| 0x11 | ROOM_INVENTORY | Bounded recent message IDs |
| 0x12 | ROOM_REQUEST | Request missing public messages |
| 0x20 | OBJECT_OFFER | Manifest and transfer ID |
| 0x21 | OBJECT_ACCEPT | Receiver consent, chosen chunk size/window |
| 0x22 | OBJECT_REJECT | Decline or quota reason |
| 0x23 | OBJECT_DATA | Byte range |
| 0x24 | OBJECT_ACK | Durable ranges and credit |
| 0x25 | OBJECT_RESUME | Request persisted status |
| 0x26 | OBJECT_FINISH | Sender declares all ranges sent |
| 0x27 | OBJECT_COMPLETE | Receiver verified/committed object |
| 0x28 | OBJECT_CANCEL | Cancel and cleanup policy |
| 0x30/31/32 | CALL_OFFER/ACCEPT/REJECT | Explicit call authorization |
| 0x33/34 | UPGRADE_OFFER/RESULT | Transport selection and status |
| 0x35 | CALL_READY | Both peers ready for media |
| 0x36 | AUDIO_FRAME | One Opus packet on an ordered lane |
| 0x37 | CALL_END | End session |
| 0x38 | CALL_STATS | Congestion and playout feedback |

Room chat in v1 is limited to signed 1 KiB UTF-8 messages to keep relays bounded. Direct text uses OBJECT_* just like a file; large room attachments are out of scope. A room message contains protocol version, application service ID (16 bytes), random message ID (16 bytes), origin key, room ID (16 bytes), UTF-8 body, created time (advisory), signed expiry policy and signature; include relay hop metadata separately. Fixed room ID scoped to the reference chat service for default nearby lobby; optional user-created rooms are public unless a future group-security protocol is implemented.

## 6. Fragmented object and direct file transfer

### 6.1 Manifest and data format

Object manifest (deterministic CBOR map with integer keys, all required except optional fields):

| Key | Field | Type / limit |
|---:|---|---|
| 1 | transfer_id | 16 random bytes, scoped to authenticated sender and recipient |
| 2 | kind | 1=text, 2=file, 3=voice_clip, 4=application_binary |
| 3 | total_size | uint64, local policy cap (default file 64 MiB, text 64 KiB) |
| 4 | sha256 | 32 bytes of entire original object |
| 5 | content_type | ASCII MIME hint, max 128 bytes |
| 6 | display_name | Optional UTF-8, max 255 bytes, never a path |
| 7 | created_time | Optional uint64, Unix seconds, advisory |
| 8 | preferred_chunk_size | uint16, requested 1–2048 bytes |
| 9 | application_service_id | Required 16-byte application namespace UUID, registered on both peers |
| 10 | schema_id | Optional ASCII identifier, max 128 bytes, application-defined payload schema |
| 11 | schema_version | Optional uint32, required when schema_id is supplied |
| 12 | compression_codec | Optional uint, value `1` identifies the indexed LZ4 block format |
| 13 | encoded_size | Required with compression_codec, positive uint64 smaller than total_size |

The namespace and schema fields are authenticated by the secure record and included in the persisted immutable manifest. `application_binary` is the extension kind: new consumer applications register their own schema IDs rather than allocating new global kind/opcode values. Reject unknown/disabled namespaces before quota reservation, staging or consumer callbacks. Route to the registered owner only. Resume, ACK, completion and cancellation resolve to the original authorized manifest and its service context; never reassign an in-flight transfer to a different service. Receiver accepts the exact manifest or rejects; same peer/transfer ID with different manifest is a conflict. Persist manifest and immutable negotiated chunk size. No automatic acceptance of files or unknown binary types. Direct text can be auto-accepted from permitted peers with rate limits. For each accepted object:

```text
OBJECT_DATA payload:
  transfer_id[16]
  offset:u64
  data_length:u16
  data[data_length]
```

Data starts at an agreed chunk boundary; length equals negotiated chunk size except for the final remainder. No zero-length DATA (zero-byte object completes without any DATA). Validate offset <= total_size and length <= total_size-offset before I/O, enforce exact payload length and maximum chunk. Fixed chunks simplify bitmap persistence and duplicate checks. If the same range arrives twice, compare staged bytes; identical is idempotent, conflicting bytes abort the transfer. Whole-object SHA-256 validates final content, while Noise protects each in-flight record. For 20-byte GATT links use an initial chunk of 256 or 512 bytes; larger links can choose 1024–2048. Negotiate before accepting; do not change it mid-transfer or on resume.

An optional authenticated capability enables indexed LZ4 for files and typed binary objects. Apply the DATA and ACK range rules to `encoded_size` for these objects. Logical size, quota accounting, and SHA-256 use the original bytes. Persist the encoded snapshot and offsets across resume. [Wire encoding](docs/wire.md#optional-lz4-object-compression)

`OBJECT_ACCEPT` includes transfer ID, accepted chunk size and receiver credit (max unacknowledged bytes). `OBJECT_ACK` includes transfer ID, contiguous committed byte prefix, up to 32 sorted non-overlapping missing-or-received ranges (v1 uses received ranges only; count and start/end offsets), and current credit in bytes. Offsets use exclusive ends; prefix and ranges must align to chunks except final end. Sender never interprets transport callback as durable receipt. Repeated ACKs are absolute and idempotent. Receiver advertises a credit ceiling for bytes in flight, not additive credits. Sender computes outstanding bytes from sent ranges not yet acknowledged. Initial window 4 KiB; clamp at 32 KiB for GATT. ACK every 4 chunks or 250 ms, whichever comes first, after durable checkpoint; receiver may advertise zero credit under pressure. Use bounded bitmap pages and successive ACKs for highly fragmented transfers; receiver can repeat ACKs on request via OBJECT_RESUME. On a reliable ordered link, persistent gaps are usually interruption/state bugs, not ordinary RF loss; timeout triggers status query then reconnect/resume rather than unbounded retransmit. Default idle timeout 30 s, retry 3 times with backoff, then pause.

### 6.2 Transfer lifecycle

```text
Sender                        Receiver
 OFFER(manifest) -----------> validate quota/name/type; prompt user
                 <----------- ACCEPT(chunk size, credit)
 DATA(offset=0) ------------> stage + checkpoint
 DATA(offset=chunk) --------> stage + checkpoint
                 <----------- ACK(committed ranges, credit)
         [disconnect / fresh authenticated session]
 RESUME(transfer_id) -------> load persisted manifest + bitmap
                 <----------- ACK(existing ranges, credit)
 DATA(missing ranges) ------> stage
 FINISH --------------------> verify complete coverage and SHA-256
                 <----------- COMPLETE(id, digest)
```

If FINISH arrives with gaps, return ACK and retain staging. If digest fails, abort, discard corrupt staging and require fresh transfer ID to restart. Completion is idempotent: a receiver that committed but lost COMPLETE returns COMPLETE on a matching retry. Sender retains source until completion or explicit cancellation. If source changes while paused, reject resume; stage immutable outbound content or rehash before reconnect. Completion UI distinguishes queued, transmitting, receiver-verified, and failed; no claim of delivery before COMPLETE. Optional read receipts are separate.

### 6.3 Filesystem and storage

Use an app-private staging file and SQLite metadata keyed by `(sender_peer_id, recipient_peer_id, transfer_id)`. Write validated chunks at offsets via platform file APIs, flush the batch before committing bitmap updates (transactional metadata), and only ACK durable committed chunks. After crash, ignore uncommitted bytes. At completion compute digest in a streaming read, flush, atomically rename within the staging filesystem, record committed status and reconcile rename/DB crash windows on startup. Export through platform file picker only after completion/user action. Sanitize filenames, never trust MIME or extension, prevent path traversal and overwrite, do not auto-execute or auto-preview unsafe types. Default total staged quota 256 MiB, per-peer 64 MiB, two active receives per peer, max eight globally, 24 h incomplete retention, 7 d completion tombstones. Check free disk and quota before accept and while writing. Cancel removes staging unless user explicitly chooses to pause. Before marking a compressed object complete, bound decompression by the declared original size and verify the original digest.

### 6.4 Worked example and performance budget

A 1 MiB file at 1024-byte chunks requires 1024 logical data records. Each record includes 26 bytes of object data header, 4 inner header, 16 AEAD tag and 2 outer prefix: 1072 bytes total before ATT overhead. At a 20-byte GATT value, each independently flushed record takes 54 writes or indications; at 244-byte values it takes 5. With streaming coalescing the exact number may differ. Control, acknowledgments and retransmissions add overhead. Baseline correctness must work at 20 bytes even when slow.

| Measured application goodput (hypothetical) | 1 MiB | 10 MiB |
|---:|---:|---:|
| 5 KiB/s | 205 s | 34.1 min |
| 25 KiB/s | 41 s | 6.8 min |
| 100 KiB/s | 10.2 s | 102 s |
| 1 MiB/s | 1 s | 10 s |

These are arithmetic planning examples, not measured BLE speeds. Show estimate based on rolling actual goodput. Offer optional fast upgrade for transfers larger than 1 MiB or if estimated time exceeds 60 s; allow continue on GATT without pairing. Preserve the same object ID and chunks after a successful upgrade. Pause old bulk sender, finish outstanding records, obtain receiver ACK state, authenticate the new link, resume missing ranges. Control chat remains available.

## 7. Public room and mesh synchronization

v1 direct peer messaging is mandatory; limited room gossip is a subsequent milestone. Each participating device can maintain a small room cache and exchange bounded inventories on connection. For each unknown message ID, request the message, verify origin signature, validate room and size, apply local moderation, store once, display once and optionally relay. Use `(origin peer ID, message ID)` as dedup key. Keep a 24 h dedup cache with a max 10,000 entries and per-origin token bucket (initial 10 messages/min burst 5). Local cache eviction can cause repeats after expiry; never promise exactly-once delivery across all devices. Default hop budget 3, local residence limit 10 min, inventory page max 64 IDs, cache 1000 messages or 2 MiB. Public messages may be carried between encounters only when relay mode is enabled. No automatic file relay, unbounded flooding or private-message mesh in v1. The mesh is an application-level opportunistic graph, not Bluetooth Mesh standardized provisioning. Malicious relays can drop, delay or reset hop counts; local limits remain authoritative. Public delivery status is best effort, not a global receipt. If no peers are available, hold a local pending room message with an expiry and explicitly show that it has not yet been forwarded.

## 8. Optional paired voice calls

### 8.1 Call establishment

```text
A                                  B
CALL_OFFER(id, codecs, paths) ----> ringing UI (no microphone)
               <----------------- CALL_ACCEPT(id, selected profile)
[optional fingerprint/QR verification or explicit OS pairing]
UPGRADE_OFFER(id, path, token) ---> prepare CoC or local IP
[establish new link; fresh Noise; validate parent binding]
CALL_READY ----------------------> ready
               <----------------- CALL_READY
<========== bidirectional encrypted Opus ==========>
CALL_END ------------------------> stop and release audio
```

Call ID is 16 random bytes, bound to authenticated peer IDs and current signaling session. Call offer expires after 30 s; accept is explicit, reject/busy/cancel are terminal. Resolve simultaneous calls deterministically by lower call ID if both users have initiated, without bypassing consent. For an upgrade the listener offers a dynamic CoC PSM or approved local IP endpoint and a single-use 128-bit random token (expires 30 s). Never advertise the PSM or endpoint as a trust credential; authenticate the new link as specified in §4. Do not scan ports or attempt arbitrary endpoints supplied by a remote peer. Local IP connections are confined to the selected interface and approved local peer; no WAN fallback. If setup fails, try the next authorized compatible path, otherwise offer PTT or end the call without disrupting text. If both peers cannot support the same path, display the limitation.

Optional OS-level pairing: show why it is required, invoke the supported system pairing/association UI (or direct user to system settings where necessary), verify the resulting transport and proceed only after consent. No hidden bonding or repeated prompts. For Android secure CoC use the secure public APIs; for Apple use encryption-required L2CAP publication if this mode is selected. Actual OS security dialogs and persistence vary; validate on hardware. Wi-Fi Aware on Apple requires its own authorized pairing workflow [S8–S9].

### 8.2 Media pipeline

Capture -> acoustic echo cancellation -> noise suppression -> Opus encode -> bounded outbound queue -> secure media path -> jitter buffer -> Opus decode/PLC -> playback. Use Oboe/AAudio or platform audio on Android; AVAudioEngine/AVAudioSession on Apple; WASAPI on Windows; PipeWire/PulseAudio on Linux. Native real-time callbacks interact only with preallocated single-producer/single-consumer ring buffers. No allocations, disk I/O, networking or locks with unbounded wait on callback threads. Default audio mono 16 kHz, Opus 16 kbps (adaptive 8–24 kbps), 20 ms frames, target 40–80 ms jitter buffer, adaptive up to 150 ms. Codec implementation libopus [S12]. Use OS echo cancellation or WebRTC Audio Processing, not both simultaneously. Handle audio focus, route changes, interruption, headphones, microphone denial and speakerphone feedback.

AUDIO_FRAME payload for ordered v1 media: call_id[16], seq:u32, sample_timestamp:u32 (16 kHz clock, increments 320 per 20 ms), opus_len:u16, Opus bytes. Wrap sequence/timestamp modulo 2^32. Sequence spaces independent for each direction; enforce max encoded packet 400 bytes, negotiated frame size and active call ID. Drop stale frames before encryption and after decryption; do not skip already-encrypted records on a Noise ordered stream. Packet-loss concealment for missing/deadline-expired frames. No application retransmission of voice, though GATT/CoC/TCP may retransmit at lower layers and introduce head-of-line delay. Prefer a dedicated link or separate session for voice when available; do not claim that an additional logical stream on the same ordered connection removes head-of-line blocking. Suspend bulk on GATT during voice, prioritize call control and bounded chat. Keep outbound media queue ≤ 100 ms and clear on reconnect. On sustained delay, lower bitrate or switch to PTT; do not keep buffering seconds of audio. For v1 local IP use an authenticated ordered stream; later UDP/RTP+SRTP or QUIC DATAGRAM is a distinct feature requiring reviewed datagram security, replay windows and congestion handling, not reuse of implicit ordered Noise counters. RFC 7587 is reference material for future RTP, not the v1 media wire format [S13].

### 8.3 Bandwidth and admission control

At 16 kbps, a 20 ms frame averages 40 encoded bytes. With 26 bytes audio header, 4 inner header, 16 tag and 2 prefix, one record is ~88 bytes, or 35.2 kbps per direction and 70.4 kbps aggregate before link overhead, control and variable bitrate. A 20-byte GATT link needs up to five acknowledged operations per frame per direction without coalescing; that is unlikely to meet timing reliably on many devices. A capable link is not automatically a good media link. Require a short bidirectional probe at actual frame size/rate with microphone off before enabling voice, targeting ≥ 120 kbps aggregate sustainable goodput, p95 probe RTT ≤ 150 ms and no queue growth; tune using hardware results. Gate real voice on p95 measured mouth-to-ear ≤ 250 ms over a 5-minute quiet-RF call, ≤ 2% late/missing playout frames, no crashes or stalls > 500 ms. These are engineering acceptance targets, not platform guarantees. If unsuitable, show PTT/voice clip option; voice clips are fragmented objects with explicit send/receive consent. Keep text working throughout.

## 9. Platform-specific implementation

| Platform / proposed baseline | API and integration | Critical validation |
|---|---|---|
| Android 10+ | Kotlin service; BluetoothLeScanner, BluetoothLeAdvertiser, BluetoothGatt, BluetoothGattServer; JNI; insecure/secure LE CoC APIs from API 29 [S1–S2] | Advertising and simultaneous roles; Android 12+ nearby permissions; pre-12 legacy location requirements; Android 14+ MTU/lifecycle differences; foreground service types and microphone while-in-use restrictions |
| iOS 16+ | Swift + ObjC++; CBCentralManager, CBPeripheralManager, CBL2CAPChannel; AVAudioSession | Foreground cross-vendor discovery, write sizes, per-central indications and readiness callbacks; suspended/background advertising visibility; call background audio policy |
| Windows 11 | C++/WinRT, BluetoothLEAdvertisementWatcher, GattServiceProvider, BluetoothLEDevice; WASAPI | Peripheral role capability; unpaired client access; packaging capability; indication subscription; no assumed public CoC path |
| macOS 13+ | Core Bluetooth / Swift bridge; Core Audio | Both roles, local privacy prompt, sandbox entitlement when needed; CoC support and throughput |
| Linux | BlueZ D-Bus Adapter1, GattManager1, LEAdvertisingManager1; optional L2CAP sockets; PipeWire | Distribution/adapter differences, D-Bus permissions, simultaneous roles, CoC security configuration and PSM assignment |

Android: Bluetooth-only build flavor must omit INTERNET, Wi-Fi permissions and analytics/HTTP dependencies; inspect the merged manifest in CI. IP-enabled flavor requires INTERNET for normal sockets even though its features operate offline [S7]. On Android 12+ request BLUETOOTH_SCAN, CONNECT, ADVERTISE as appropriate; microphone only on accepted call. On older Android versions request only location access required by OS scanning rules. Use foreground service where legitimate and explicitly user-visible; honor OS restrictions and battery controls. Do not promise persistent service after force-stop. Use Android Storage Access Framework for imports/exports.

iOS: Core Bluetooth standard advertising cannot publish arbitrary application bytes; background UUID visibility is especially limited across vendors [S3–S4]. Prefer iPhone as central when Android/desktop advertises, support both roles in foreground. Respect Bluetooth privacy descriptions, background modes only where justified, and local-network privacy/Bonjour declarations for LAN upgrade. Live Activity capabilities in newer iOS may improve particular scenarios; treat as optional and validate rather than depend on them. Do not fake audio to maintain background networking, or use push notification infrastructure to claim offline call reliability. Voice calls while the app is suspended or terminated are not guaranteed; no PushKit/APNs dependency in baseline.

Windows/Linux/macOS: native app required for full peer participation. For systems without a supported peripheral role, operate as a central-only leaf. If both endpoints lack peripheral support, use authorized LAN discovery or show no direct BLE path. A browser client is a later optional GATT-central-only feature, subject to explicit browser device selection, microphone permissions and no background mesh guarantees.

## 10. SDK contract, persistence and concurrency

```cpp
struct LinkCaps { size_t max_write; size_t max_notify; bool ordered; };
class ILink {
public:
  virtual LinkCaps caps() const = 0;
  // Asynchronous, partial acceptance is explicit; core retains unsent bytes.
  virtual void async_send(ByteSpan data, SendCompletion cb) = 0;
  virtual void close(LinkError reason) = 0;
  virtual ~ILink() = default;
};
class IRadio {
public:
  virtual void start_discovery(DiscoveryOptions, RadioEvents&) = 0;
  virtual void start_advertising(AdvertiseOptions, RadioEvents&) = 0;
  virtual void connect(CandidateHandle, ConnectCompletion) = 0;
  virtual void stop() = 0;
  virtual ~IRadio() = default;
};
```

Illustrative interface (types and callback ownership formalized in phase 0). Use opaque candidate handles, generation counters to ignore stale callbacks, immutable data buffers with documented lifetime, and no assumption that callback occurs on core thread. Adapter supplies ordered bytes and readiness; core owns framing, crypto, identity, transfers, and policy. Backpressure via bounded per-peer queues (control 64 KiB, chat 128 KiB, bulk 64 KiB plus staging, media 100 ms). Fair round robin across peers; priority order call/essential control, deadline media, chat, bulk; use weighted fairness when no call is active. Rate-limit control to avoid starvation. No unbounded queued ciphertext. At 20-byte GATT values a large in-flight record blocks other streams until its completion, so reduce bulk chunk size when latency becomes important and pause bulk for calls.

Public C ABI: `pl_create`, `pl_start`, `pl_stop`, `pl_set_discoverable`, `pl_list_peers`, `pl_send_text`, `pl_send_object`, `pl_accept_object`, `pl_pause_transfer`, `pl_resume_transfer`, `pl_cancel_transfer`, `pl_start_call`, `pl_accept_call`, `pl_end_call`, `pl_set_mute`, `pl_verify_peer`, `pl_block_peer`, `pl_poll_events`, `pl_destroy`. Use versioned structs, explicit byte spans and 64-bit lengths, error enums and owned buffer release functions. Return asynchronous operation IDs; callbacks include peer/transfer/call identifiers. No C++ exception crosses ABI. SDK must allow external apps to register safe application object kinds without changing radio protocol.

### 10.1 Public API as the product

Public contract supports discovery, peer presence, service negotiation, direct messages, typed/opaque binary objects, file transfer, progress, pause/resume, optional public room messages and explicitly accepted voice. Transport selection, retries, fragmentation, crypto and platform-specific radio operations are internal. API consumers never need to create a custom characteristic, select an ATT MTU or manage a Noise record. The SDK is not a transparent IP tunnel or an unreliable real-time datagram API in v1; multiplayer/control data can use bounded reliable objects, but high-rate game-state streaming needs a separately measured future transport.

Proposed language-neutral API groups (names illustrative; finalize in phase 0 alongside the existing lifecycle/transfer functions):

| API group | Public operations | Contract |
|---|---|---|
| Runtime | create, start, stop, capabilities, destroy | Explicit permissions, config, storage root, executor, no implicit radio activation |
| Services | register_service, update_policy, unregister_service | Opaque service handle, stable application UUID, supported schema versions and limits |
| Discovery | set_discoverable, list_peers, peer_events | Service-scoped compatible peer handles, last-seen/capabilities; asynchronous |
| Objects | send_bytes, send_text, send_file, send_stream | Direct peer, content type, optional schema/version, immutable byte source; returns transfer ID |
| Receive | incoming_offer, accept/reject, open_received_object | Explicit policy/consent, read-only completed object, validated digest |
| Transfers | get_status, pause, resume, cancel | Durable state scoped to owning service; idempotent control; byte progress and errors |
| Rooms | subscribe, publish, unsubscribe | Optional bounded signed public messages; no confidential room promise |
| Calls | offer, accept/reject, mute, end, stats | Service-scoped direct call, explicit per-call consent; pairing remains optional |
| Trust | inspect_fingerprint, verify, block, forget | Service-scoped trust policy; no silent transfer of trust across applications |
| Events | poll/subscribe, unsubscribe, release_event | Ordered per operation; bounded queues and documented resync on overflow |

Illustrative Kotlin-shaped host API (not a shipping implementation):

```kotlin
val runtime = ProximityLink.create(context, config)
val service = runtime.registerService(
    id = INVENTORY_SERVICE_UUID,
    schemas = listOf(Schema("inventory.snapshot", 1)),
    receivePolicy = ReceivePolicy.Ask
)
runtime.start() // host has already requested required OS permissions
service.setDiscoverable(true)
val peer = service.peers().first { it.isConnected }
val transfer = service.sendBytes(
    peer, serializedInventory,
    contentType = "application/cbor",
    schema = Schema("inventory.snapshot", 1)
)
service.events.collect { event ->
    // Handle offers, progress, completion, disconnect and permission changes.
}
```

A separate host could use `sendFile(peer, source)` or `sendBytes(peer, bytes)` without any inventory-specific or chat-specific logic in the SDK. Byte buffers are copied or retained with explicit release semantics; large objects use a seekable source or immutable staging file to support resume. Non-seekable streams must be spooled to a bounded staging file before offering the object because the manifest needs total size and digest. `sendStream` is reliable finite-object transfer, not live audio. Send returns a queued operation identifier, not a synchronous delivery result. Status exposes remote verified completion only after COMPLETE. SDK never executes received content.

C ABI conventions: opaque runtime/service/peer/operation handles; peer handles cannot be used through a different service or runtime; size/version fields on extensible structs; explicit buffer lengths; fixed-width integer types; stable documented error codes (permission denied, unsupported, no common service, policy denied, backpressure, quota, disconnected, cancelled, integrity failure, timeout). Public functions are thread-safe where documented and enqueue work; callbacks are marshaled to the configured executor, never invoked under core locks. Destroy cancels work and quiesces callbacks; unregister revokes new operations, explicitly cancels or pauses in-flight transfers and drops stale callbacks. Terminal events and status queries must allow recovery after event queue overflow. Provide structured capability and degraded-mode reports instead of hiding unsupported features. No public API exposes OS MACs or platform sockets as portable identities.

### 10.2 Application namespaces and interoperability

- Each independent application protocol chooses a stable random 128-bit service UUID and publishes its payload schema/version contract. The reference chat client has its own reserved namespace. Example apps choose distinct UUIDs and never join the chat lobby unless explicitly configured to speak its contract.
- The common advertised GATT UUID only indicates a compatible SDK endpoint; it does not expose the application name, user identity, namespaces or payloads in cleartext beacons. After Noise and identity verification, HELLO advertises only currently discoverable service IDs and supported service major versions. Bound the registry to 32 entries per runtime and the overall HELLO to the record cap; reject duplicate IDs. Schema support can be declared in a bounded versioned service metadata exchange or validated by the consumer at offer time; incompatible schemas must fail explicitly. Do not assume advertised namespace membership authenticates the application publisher or its user.
- All OBJECT_OFFER records carry a required service UUID (§6.1). Other OBJECT_* messages resolve by authenticated peer, direction and globally unique transfer ID within that peer relationship; bind the ID to its immutable service ID in the database. Include service ID in signed room messages and inventory/request scope, call offers and call-state records (or bind the call ID immutably on first offer), authorization decisions and any transport upgrade routing. Generic control such as PING stays link-scoped. Deny unsolicited messages to inactive or unauthorized services. Namespace matching is routing, not a security credential: any peer can claim a public UUID. Sensitive use requires explicit receiver approval, verified peer keys and, where needed, consumer-defined authorization with its own out-of-band trust anchors.
- Separate service visibility, peer allow/block lists, trust decisions, receive policies, transfer queues, storage and events. Do not grant a file or microphone permission just because another service trusts the same peer. Default deny unknown binary schemas and require consent for incoming files. Hosts can explicitly configure an allowlist of verified peers and registered schemas for unattended data exchange, subject to quotas and revocation; never automatically open or execute content. The core clamps host settings to platform/global resource limits. Public rooms are opt-in and not a default data dissemination mechanism.
- SDK protocol version, public API/ABI version and consumer schema version are separate. Maintain a compatibility matrix and negotiate protocol versions; application schemas must be documented by the consumer. This revision changes proposed v1 manifest/room/HELLO fields before freeze; update fixtures and version negotiation together. No compatibility with an implemented 0.1 wire peer is assumed. Require a new major wire version for incompatible changes after release.

### 10.3 Packaging and independent consumers

Ship an independently buildable CMake target `ProximityLink::core`, installable public headers, generated package config and optional transport/voice targets. Keep internal headers private. Distribute Android AAR with JNI/native libraries and Kotlin facade; iOS/macOS XCFramework with Swift facade; Windows and Linux native library plus headers/CMake package. Start with source builds and CI package smoke tests; package registry publishing and final signing are deferred until release authorization. No required analytics, account, cloud service or internet permission for Bluetooth-only builds. Host manifests must disclose permissions and optional IP/microphone features. Native packages use documented supported architectures and license inventory, pinned dependencies and reproducible builds where practical.

Deliver API reference, quickstart, error/state diagrams, permissions and lifecycle guide, sample schema, integration tests and migration notes. Provide at least two non-chat consumers: a CLI file/byte sender/receiver, and a small inventory or sensor-data exchange sample using its own namespace and structured CBOR/JSON bytes. Both must build outside the repository from installed SDK artifacts using public headers/bindings only. Reference chat uses the exact same API and no internal protocol headers, private hooks or privileged radio access. CI must fail if app code is linked into the core or chat reaches into private headers. Provide an SDK-only build flag that excludes all apps/UI, and a voice-disabled build that preserves text/data interoperability.

### 10.4 Persistence and concurrency

SQLite tables: peers (keys, trust, aliases, last seen), messages (origin, ID, room/conversation, status, body reference, time), transfers (manifest, state, staging path, chunk size, bitmap, committed prefix, digest), call_history (optional metadata only, no audio), blocked_peers, config. All application-owned rows and staging paths additionally carry service scope; enforce access in every public API query, event and transfer state transition. Keep transport identity and service authorization separate. Use per-service storage quotas plus a global cap. Enable foreign keys, schema migrations and transactions. WAL if compatible with platform storage policy; durability setting must match ACK guarantees. Encrypt or protect sensitive local storage using platform mechanisms; do not store private keys in plaintext DB or logs. Provide bounded retention and user-controlled deletion. No network telemetry; local opt-in diagnostics redact content, identifiers and keys by default.

## 11. Development plan and agent deliverables

### Phase 0 — contract and platform feasibility (blocking)
- Establish CMake workspace, C ABI, C++20 core, fixture formats, architecture decision records, dependency license inventory and threat model.
- Freeze public API ownership/lifetimes, service registry and namespace wire fields, SDK package boundaries, independent consumer example contracts and SDK-only build. Record embedding vs future broker decision; no mandatory companion app.
- Write minimal Android, iOS, Windows radio harnesses that advertise the same UUID, scan, connect and exchange bytes via unpaired GATT; validate both central/peripheral directions where available. Repeat on macOS and Linux before claiming support.
- Record actual peripheral support, permissions, observed pairing prompts, MTU/write lengths, background behavior and bidirectional goodput. No bonding allowed for baseline. Use fresh/unbonded devices and document OS/hardware versions.
- Gate: Android/iPhone/Windows connected graph works without Wi-Fi, internet or pairing; any unsupported pairing is documented with workaround, not silently declared passing.

### Phase 1 — software-in-the-loop protocol core
- Implement deterministic scheduler/virtual clock, loopback transport, incremental codec, Noise library adapter, fixtures and fuzz harness; no real radios needed for most tests.
- Build simulated links with configurable slice sizes (1/20/244/512), bandwidth, latency, flow control, disconnect/reconnect, invalid input, partial writes and process crashes. Inject corruption/loss by closing the ordered link or forcing authentication failure, not by pretending reliable ordered streams preserve arbitrary gaps.
- Implement public SDK lifecycle, service registration, scoped events and a two-service simulated link; add cross-namespace authorization and malformed registry fixtures.
- Gate: cross-compiler golden byte fixtures, ASan/UBSan, no parser crashes, bounded memory; security review of identity, service isolation and upgrade binding. Build and run a minimal consumer using only installed public headers and exported target, with chat excluded.

### Phase 2 — discovery and direct text
- Implement GATT service and client adapters, subscription state, peer scheduler, trust status, direct text as OBJECT_*; local database and delivery receipts. Build the reference chat UI list using the public API only.
- Gate: 100 direct messages each direction across tested device pairs, no duplicate display on reconnect, no plaintext private body visible in protocol capture, no Bluetooth pairing prompt on validated baseline hardware.

### Phase 3 — binary transfer
- Implement manifests, disk staging, quotas, range ACK, resume, final SHA-256, file picker, cancellation and progress. Provide standalone CLI file/byte sender/receiver and a non-chat structured-data sample using a distinct namespace and public SDK only. Demonstrate resume after runtime restart and on negotiated transport upgrade when available.
- Gate: empty, 1-byte, 1 KiB, 1 MiB and configured max-size file tests; exact hashes, cancel, lost COMPLETE, disk full, conflicting duplicates and crash recovery. 1 MiB on minimum GATT slice is a correctness test, not a speed promise. Run huge cases on simulator and real hardware as feasible; report separately.

### Phase 4 — local public room
- Implement signed room message, bounded inventory sync, cache, relay opt-in and moderation. Simulate topology A–B–C with A and C not in radio range.
- Gate: eventual relay in stable test topology, no forwarding loops, rate limits, public/private isolation, blocked identity behavior; no claims of guaranteed community-wide delivery.

### Phase 5 — optional pairing, voice and upgrade
- Implement call consent and trust verification UX, CoC adapter on Android/iOS/macOS/Linux, GATT performance probe and audio engine; optionally secure OS-paired radio mode. Add LAN transport with user-enabled interface scope and peer-bound authentication. Add Wi-Fi Direct/Aware only after separate interoperability proof.
- Gate: encrypted full-duplex voice for every claimed device/transport pair meeting §8 metrics, microphone disabled before acceptance and after end, no automatic OS pairing; fallback to PTT or voice clips when performance fails. File resumes across upgrade without changing object identity.

### Phase 6 — hardening and release
- Cross-platform SDK packaging and external-consumer smoke tests, API docs, ABI compatibility checks, OS permission audits, offline manifest build, security review, accessibility, hardware matrix, endurance/battery tests, background lifecycle experiments and user-visible capability reporting.
- Gate: all mandatory tests green; unsupported optional features disabled per capability matrix; document known failures and repeat on OS updates. No claim of emergency service reliability.

Suggested repository layout:

```text
/core/{protocol,crypto,identity,object,mesh,call,scheduler,storage}/
/include/proximitylink.h
/bindings/{kotlin,swift,cpp}/
/packaging/{cmake,android,apple,windows,linux}/
/examples/{file_cli,structured_data}/
/transports/{loopback,gatt,l2cap,local_ip}/
/platform/{android,ios,windows,macos,linux}/
/apps/chat/{android,ios,desktop}/
/tests/{unit,fixtures,fuzz,simulation,interop,hardware}/
/docs/{wire_protocol,threat_model,adr,hardware_matrix}/
/third_party/
```

## 12. Verification matrix and performance targets

| Test | Expected result |
|---|---|
| Android–Android, Android–iOS, Android–Windows, iOS–Windows, iOS–iOS, Android–macOS/Linux, desktop–desktop | Validate discovery, unpaired GATT, both-way messages and binary transfer; record roles and unsupported combinations |
| Minimum 20-byte slices and asymmetric MTUs | No loss/corruption; correct incremental parser |
| Every possible split of short records; coalesced records | Same decoded records; no buffer overrun |
| Invalid length, CBOR duplicate keys, oversized fields, bad tags, malicious offsets, overlapping chunks | Reject safely; no allocation/disk abuse |
| Disconnect at every record boundary and during a record | Fresh session; resume durable object state; no nonce reuse |
| Receiver crash between file write, flush, DB commit and rename | Durable ACK contract honored and state reconciled |
| Duplicate offer/data/ACK/COMPLETE | Idempotent; no duplicate saved object |
| Same transfer ID, different manifest or bytes | Reject conflict |
| Impersonation, key substitution, replay, unsolicited upgrade | Fail closed; show trust status; no auto pairing |
| Reject call or file | No mic, no unauthorized content transfer |
| Voice alongside active bulk transfer | Bulk throttles/pauses; no unbounded audio backlog |
| Radio disabled, permission revoked, process kill, airplane mode | Clean state; pending messages retained appropriately |
| 20 simulated peers / dense public room | Bounded memory, connection rate and cache; fair scheduling |
| Installed SDK external consumers, chat absent | CLI and structured-data app compile, run, transfer exact bytes via public API; SDK-only and voice-disabled builds work |
| Two services on one simulated runtime; hostile namespace/schema | Correct compatible peers, no cross-delivery, no cross-service resume/trust/voice consent, unknown services rejected before staging |
| Unregister service, revoke policy, restart, overflow event queue | No stale callbacks or unauthorized deliveries; bounded queues, recoverable status and scoped durable resume |
| Multiple independent host apps on one physical device | Record actual radio contention/coexistence, report unsupported cases explicitly; no assumed broker or shared identity |
| Network capture / merged manifest | Bluetooth-only Android flavor has no INTERNET; no WAN traffic from IP-enabled test |

Targets for supported foreground device pairs in quiet RF: discovery p95 ≤ 10 s, connected direct 256-byte text p95 ≤ 2 s, 10 consecutive transfers without checksum errors, idle reconnect p95 ≤ 15 s once peer is rediscovered. Record median/p95/p99, not just best case. Measure file goodput and CPU/battery over 30 min idle discovery, 30 min chat and 10 min calls; compare to no-app baseline. Initial proposed idle battery budget ≤ 3 percentage points/hour above baseline on reference phones (not a guarantee; tune after measurement). For voice use §8 gates. Publish per-platform results, including screen locked, foreground, background, terminated, different adapters, congestion and low-battery state. A device pair that fails a voice gate may still ship with text/file support and explicit degraded mode.

## 13. Decisions and outstanding risks

- SDK-first boundary is mandatory. v1 uses an embedded library, not a shared OS-wide broker or a dependency on the chat app. Namespaced routing is not proof of a legitimate app identity; independent applications must implement their own authorization policies when necessary. Proposed package/API contracts are not implemented or validated yet.
- GATT chosen for broad native compatibility, not peak throughput. Minimum MTU support and Windows/iOS peripheral behavior are real validation blockers.
- No purely connectionless cross-platform chat promise. Automatic temporary connections make participation feel passive, while OS constraints remain visible.
- Pairing-free baseline and optional paired voice are separate product requirements; application trust is not synonymous with OS Bluetooth pairing.
- The wire format, limits, UUIDs, timeouts, minimum OS versions and call metrics are proposed engineering defaults. Freeze only after interoperability and security review.
- No custom driver work, root, raw 802.11 injection or permanent bonds are required for v1. No claim that all Android-to-Apple Wi-Fi Aware combinations interoperate; validate entitlements, pairing and standards compatibility.
- Voice over GATT is conditional and likely weak on minimum-MTU or slow devices. CoC and local Wi-Fi are preferred where verified; no guaranteed Windows Bluetooth voice until measured.
- First-contact identity authentication needs external verification to resist active MITM. Do not claim anonymity, reliable proximity proof or globally private public rooms.
- No hardware was accessed and no prototype was executed while preparing this document. This is a design and implementation plan, not a report of successful radio testing.

Post-quantum follow-up, 29 November 2026: the currently specified Noise XX/X25519 and Ed25519 profile is classical, not quantum resistant. The user requested post-quantum protection. The [cryptography inventory and migration proposal](docs/post-quantum-review-2026-11-29.md) records standardized candidate primitives and required versioned handshake/signature, storage/trust and compatibility work. It does not revise the current wire profile or relax any gate. Post-quantum implementation and independent protocol validation remain open.

## 14. Technical beta revision authorized 6 December 2026

The approved beta requires Bluetooth-only audio/video and post-quantum session
confidentiality and authentication. Implement wire major 2 / C ABI 2 using
OpenSSL TLS 1.3 over ordered Bluetooth lanes, X25519MLKEM768, mutual ML-DSA-65
credentials and AES-256-GCM. Replace the classical profile; do not negotiate or
silently retry it. Fresh installation identities/stores are intentional; no
legacy store, trust or contact migration is required. Historical evidence remains
evidence for its original revision only.

The separate Play consumer uses a fresh permanent package and service-owned
native Android media. Explicitly accepted audio continues when hidden/locked;
camera capture stops when hidden. Preserve existing consent, object, connection,
cache, durability and media acceptance bounds. Larger cryptographic objects need
bounded fragmentation, not larger content caps. Independent protocol review,
physical phone-pair media and unplugged battery qualification remain beta gates.
Privacy/moderation and publication are deferred.

## 15. References

Official technical references reviewed or identified for implementation; platform behavior must be validated on target OS/hardware. The protocol format above is an original proposal, not a Bluetooth standard.

- **S1** Android BluetoothAdapter (including LE CoC APIs): https://developer.android.com/reference/android/bluetooth/BluetoothAdapter
- **S2** Android BluetoothGattServer: https://developer.android.com/reference/android/bluetooth/BluetoothGattServer ; Bluetooth permissions: https://developer.android.com/develop/connectivity/bluetooth/bt-permissions
- **S3** Apple Core Bluetooth advertising restrictions: https://developer.apple.com/documentation/corebluetooth/cbperipheralmanager/startadvertising(_:) 
- **S4** Apple Core Bluetooth background processing: https://developer.apple.com/library/archive/documentation/NetworkingInternetWeb/Conceptual/CoreBluetooth_concepts/CoreBluetoothBackgroundProcessingForIOSApps/PerformingTasksWhileYourAppIsInTheBackground.html
- **S5** Microsoft GATT server: https://github.com/MicrosoftDocs/windows-dev-docs/blob/docs/hub/apps/develop/devices-sensors/gatt-server.md
- **S6** Microsoft Bluetooth developer FAQ: https://learn.microsoft.com/en-us/windows/uwp/devices-sensors/bluetooth-dev-faq ; GATT client: https://learn.microsoft.com/en-us/windows/uwp/devices-sensors/gatt-client
- **S7** Android Wi-Fi Direct: https://developer.android.com/develop/connectivity/wifi/wifi-direct ; Wi-Fi Aware: https://developer.android.com/develop/connectivity/wifi/wifi-aware
- **S8** Apple L2CAP channel: https://developer.apple.com/documentation/corebluetooth/cbperipheralmanager/publishl2capchannel(withencryption:)
- **S9** Apple Wi-Fi Aware connections: https://developer.apple.com/documentation/wifiaware/connecting-paired-devices ; entitlement: https://developer.apple.com/documentation/wifiaware/adopting-wi-fi-aware
- **S10** Noise Protocol Framework: https://noiseprotocol.org/noise.html
- **S11** CBOR, RFC 8949: https://www.rfc-editor.org/rfc/rfc8949.html
- **S12** Opus codec, RFC 6716: https://www.rfc-editor.org/rfc/rfc6716.html
- **S13** Opus RTP payload, RFC 7587: https://www.rfc-editor.org/rfc/rfc7587.html
- **S14** BlueZ GATT and advertisement APIs: https://github.com/bluez/bluez/blob/master/doc/org.bluez.GattManager.rst ; https://bluez.readthedocs.io/en/latest/advertising-api/
- **S15** Apple Core Bluetooth overview: https://developer.apple.com/documentation/corebluetooth

