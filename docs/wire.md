# Wire version2.0

This beta intentionally replaces wire1 and C ABI1. There is no classical
fallback or legacy store/peer negotiation. Historical design and result files
describe their original revisions. The common GATT service is
`86ad2000-92e4-4cf5-b43a-6e8bc631a002`;2001/2002 are write/indicate
characteristics. App-service namespaces are negotiated only after authentication.

## TLS and framing

Exactly OpenSSL3.5.10 TLS1.3, group X25519MLKEM768, mutual ML-DSA-65
credentials, TLS_AES_256_GCM_SHA384, ALPN `proximitylink/2!`.
No CA/DNS lookup, tickets, resumption,0-RTT, TLS1.2 or algorithm fallback.
Self-signed installation certificates carry ML-DSA public keys; certificate
time is not a trust decision for these offline installation keys. The SDK
rechecks key type/self-signature and negotiated profile after TLS completes.
Human key verification and blocking remain independent per-service policy.

Identity key seed = SHA-256(ASCII `ProximityLink/IdentitySeed/v2` ||64-byte
installation seed). Public fingerprints are SHA-256(ASCII
`ProximityLink/Identity/v2/ML-DSA-65` ||1952-byte raw public key).
All installation seed storage belongs to the host.

A little-endian u16 outer length carries1–4096 TLS bytes. Handshake flights
may span outer frames and arbitrary ordered transport slices. Input/output
handshake budgets are32KiB each, certificate cap8KiB, BIO buffers16KiB per
direction. The existing parent handshake timeout is10s. Each application
record occupies one TLS application write, with fixed4-byte record header
(type u8, flags u8, stream u16LE) and at most4070 payload bytes.
TLS1.3 overhead is22bytes. Framing rejects zero/oversized/trailing/unknown
mandatory input; auth/framing errors close the relevant lane.

IDENTITY is66bytes: version2, sender role1/2, sender fingerprint32bytes,
RFC9266 TLS exporter32bytes using `EXPORTER-Channel-Binding`.
Reject wrong role/fingerprint/exporter/self links before HELLO.

HELLO fixed integers are little-endian: major2/minor0(u8), roles(u8),
record/write/indicate limits(u16 each), upgrade/codec masks(u8 each),
peer limit(u8,≤8), transfer limit(u64), registry count(u8,≤32), followed
by UUID16/service-major-u16 entries. Duplicate services and unknown versions
reject. Codec bit0 means SDK Opus operations are compiled; it is not proof
of native radio/audio availability. Logical namespaces use exact major matches.

## Objects and recovery

Manifests retain canonical CBOR, namespace/schema checks,1KiB nearby text
and64MiB SDK object caps. Text uses stream1; binary/file objects use stream2.
OBJECT_ACCEPT: ID16/chunk-u16/credit-u32. ACK: ID16/contiguous-prefix-u64/
range-count-u8/(start-u64,end-u64)*/credit-u32. Ranges are maximal, increasing,
and omit the prefix. REJECT/CANCEL: ID16/reason-u16. RESUME/FINISH: ID16.
COMPLETE: ID16/original-SHA256-32. Commit durable bytes/ranges before ACK.
The sender retains its immutable staged snapshot across restart. No old store
migration is attempted; format5 is required.

## Optional LZ4 object compression

After HELLO, a capable peer sends encrypted opcode `0x07` with flags `1`, stream `0`, and an empty payload. Unknown optional records are skipped only within wire2; this does not permit a classical handshake. When both endpoints advertise support, a file or typed application object can use manifest keys `12` and `13` together. Key `12` is the codec ID `1`. Key `13` gives the encoded byte length, which is positive and smaller than the original byte length in key `3`. The digest in key `4` is the SHA-256 of the original bytes. An offer without these keys uses the original bytes on the wire.

Divide the original into independent 65,536-byte blocks, clipping the final block to the original object size. Encode each block with the LZ4 block API and keep its original bytes if the encoding would be at least as large. Concatenate the blocks, then append one little-endian u32 start offset for each block after the first. The first block starts at offset zero. The number of offsets follows from the original object size, and the final block ends at the beginning of the trailer. Offsets must be strictly increasing. A block whose stored length equals its original length is raw. A smaller block must decode to exactly its expected original length with an empty dictionary.

DATA offsets, ACK ranges, and resume checkpoints use offsets into the encoded snapshot, including the trailer. The receiver verifies the complete original SHA-256 before sending COMPLETE or exposing any bytes. Reserved quota and the SDK's `total` and SHA-256 fields describe the original object.

## Signed room synchronization

Inventory/request pages retain service UUID, room UUID, count1–16, origin
fingerprint32/message-ID16 entries. The signed envelope is a CBOR array:
canonical field-map byte string,3309-byte ML-DSA-65 signature, remaining relay
budget. Map keys remain version1, app2, message3, public-key4, room5, text6,
Unix-created7, lifetime8. Signed version2 requires encrypted delivery;
version3 explicitly authorizes plaintext. The signature domain is ASCII
`ProximityLink/ROOM_MESSAGE/v2/ML-DSA-65` followed by the exact map bytes.
The key is1952bytes; its algorithm-bound fingerprint must match the origin.
Field-map cap3200bytes and envelope cap8KiB retain the1KiB text limit.

Each envelope fragment has ID16/total-u16/offset-u16 and ordered envelope bytes.
Require matching ID/total/profile, exact next offset, no overlap, total≤8KiB,
and completion within10s. Verify the complete signature before caching or
relaying. One envelope is serialized at a time; request backlog≤128 IDs.

Optional plaintext subscription0x06/flags1/stream0 is TLS-protected and scoped
to an opted-in service/room on both ends. Public inventory/request count uses
bit7. Plaintext fragment frames set outer-length bit15 and retain the1271-byte
body cap including the20-byte fragment header. Default room sends and all
objects/call control remain TLS-protected. Nearby never opts into plaintext.

## Calls and bound CoC media

Parent call records use stream3 and bind service/call ID on the initial offer.
OFFER = ID16/service16/profile-u8; ACCEPT = ID16/profile-u8;
REJECT/END = ID16/reason-u16. Profile1 is deterministic simulated audio;
native profile2 is Opus/CoC, profile3 adds bounded JPEG. Simulation does not
establish a physical acceptance gate. Offers expire30s after creation.

Only an explicitly accepted native call may publish UPGRADE_OFFER0x33:
ID16/PSM-u16/token32. Only the parent GATT peripheral may offer; central
checks PSM128–255. The token expires with the15s accepted-call setup budget
and is consumed once. Parent READY/audio/probe records cannot activate native
capture or bypass CoC admission.

The media socket establishes a fresh mutual TLS session with the same
post-quantum profile and distinct16-byte ALPN `proximitylink/m2`.
Before any probes/audio, each side sends binding0x40/flags0/stream0:
version2/role1-or2/profile2-or3/service16/call16/local-fingerprint32/
remote-fingerprint32/parent-exporter32/token32 (163bytes).
Require the expected parent identity and every binding field.

Media probe0x41 = sequence-u16/local-time-u64/zero padding to192bytes,
100 ordered samples every20ms. Echo0x42 is the exact first10bytes.
READY0x43 carries measured aggregate-bps-u32/p95-RTT-ms-u32.
Both sides require their own≥120000bps,≤150ms p95 and no queued write before
READY; a remote claim cannot replace local measurements. Capture remains off
until binding and both READY records succeed.

Audio0x44 = sequence-u32/sample-timestamp-u32/length-u16/Opus≤400bytes;
timestamp is sequence×320. Video0x45 = width-u16/height-u16/length-u16/JPEG
≤1400bytes,≤128×96,≤2fps. Hosts validate compressed dimensions before decode.
Keepalive0x46 is empty. Record headers are independent of the parent opcode
namespace. TLS sequence authentication rejects replay/tampering.

One encrypted record may be in flight; never drop an encrypted prefix.
Finish its write within500ms. Outgoing audio holds5 frames/100ms, outgoing
video1 frame/500ms, incoming Opus8 slots and60ms initial jitter. Host playback
budget remains150ms. Authenticated receive stall expires1.8s and total call
duration30min. Failure tears down capture/media and leaves the parent chat
session available where possible. Tokens/opaque handles expire on parent
detach, call termination or service policy revocation.
