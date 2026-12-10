# Standalone SDK implementation status

Prepared 10 December 2026 from the source working tree described in
[provenance](docs/PROVENANCE.md). SDK 0.2.0 development snapshot, wire v2,
C ABI v2, durable store format 5. This is not a release or hardware certification.

## Included implementation

- UI-free C++20 core and public C ABI; installed `ProximityLink::core` CMake
  target, Python host binding, deterministic simulator and native ordered-byte
  adapter API.
- Service-scoped discovery/peers, authorization, text, typed binary objects,
  files and known-length sequential input. Immutable staged snapshots,
  SQLite restart recovery, explicit file consent and durable verified receipts.
- Opt-in indexed LZ4 compression with original-byte integrity and bounded
  decompression; signed public room gossip and service-scoped trust/blocking.
- Fixed post-quantum TLS profile and ML-DSA room signatures; bounded handshake
  and room fragmentation, fresh identities/stores and no classical fallback.
- Optional Opus audio, accepted native media lane, parent/call/peer binding,
  measured admission and bounded JPEG video envelopes. Platform capture,
  playback and Bluetooth socket adapters remain outside this repository.

## Extraction verification

Fresh validation on this Linux x86-64 PC used GCC 13.3.0, CMake 3.28.3 and
Python 3.12.3. Both pinned dependencies were rebuilt inside this repository from
hash-verified cached source archives; no network fetch or system install ran.

| Check | Result |
|---|---|
| Default static Release CTest | 11/11 passed, including all three C++ allocation gates |
| Shared Opus Release CTest | 10/10 passed, including consent and bound media |
| Explicit `transfer_test max-compressed` | Passed, exit 0; 64 MiB staged compressed restart |
| SDK source/public consumer boundary | Passed; 10 core compilation units |
| Relocated static installed package | C ABI, file CLI and structured-data examples each passed outside the checkout |
| Relocated shared Opus installed package | External C ABI consumer passed |
| Installed Python public binding | Ordered-lane handshake, text receipt and detach smoke passed |
| Source preservation and packaging | Original hashes/HEAD/status unchanged; current source and installed documentation links resolve |

The Python smoke fixture initially exhausted its old 100-chunk handshake pump.
Expanding the fixture to a bounded 4,096 iterations passed with the SDK's
handshake timeout unchanged. No runtime core/API change was required.
See [validation details](docs/validation/2026-12-10.md).

No new sanitizer, fuzz, raw 64 MiB restart, Android cross-build, Bluetooth
hardware, A/V playback or battery test ran for this extraction. Earlier results
remain historical. Build/test workloads overlapped; elapsed times in the logs
are not comparative performance evidence.

## Remaining qualification

- Independent review of the wire v2 identity/TLS, room and media binding
  protocol, hostile input and trust policy. Primitive vectors and software
  tests do not substitute for a protocol audit.
- Repeat full sanitizer/fuzz matrices and native builds on supported POSIX
  systems, including targets beyond this Linux PC. Source portability is not
  a passing macOS/BSD/other-platform qualification result.
- Qualify each separate native Bluetooth adapter with physical device pairs.
  Keep discovery/text/file, accepted Bluetooth-only A/V and unplugged battery
  gates separate and retain the unchanged design thresholds.
- Select the owner's project-wide license before external distribution.
  Third-party license notices are included; no new license was inferred.

## Historical evidence

Original milestone records are preserved verbatim under `docs/history/`.
Earlier wire v1, Nearby, software AVD, finite media probe and host performance
results apply to their recorded revisions only. This standalone repository
contains none of those applications and does not inherit a physical beta pass.
