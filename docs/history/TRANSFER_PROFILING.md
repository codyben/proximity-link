# Transfer profiling

Build the benchmark in Release mode, then run the same workload on the previous and current SDK revisions.

```sh
cmake -S . -B build-release -DPL_SDK_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target transfer_benchmark
build-release/transfer_benchmark memory 8 5
build-release/transfer_benchmark disk 1 3
```

The workload accepts a generated binary object, transfers it through Noise over simulated 20-byte values, checks the sender's verified receipt, and compares all the bytes read from the receiver. The timer starts before the sender submits the object. The disk scenario uses new private SQLite directories for each run.

| Linux host Release benchmark | Before | After |
|---|---:|---:|
| 8 MiB in-memory median, 10 runs per build | 0.4085 s | 0.2095 s |
| 1 MiB disk median wall time, 4 interleaved runs per build | 2.8415 s | 2.7845 s |
| 1 MiB disk median process CPU time from the same interleaved runs | 0.6111 s | 0.5424 s |

Baseline commit `7a3ac65`. Release timings used GCC 14.2, CMake 3.31.6 and the same benchmark source. The in-memory median fell by 49%. Disk wall times varied between trials, including a first series with a slower after median. The interleaved rerun showed lower process CPU use and comparable disk wall time. These are host results.

An instrumented RelWithDebInfo build with `-pg` identified SQL parsing and peer refresh as repeated work. Five 8 MiB runs reduced SQLite parser calls from 579,025 to 1,815 and peer refresh calls from 5,079,500 to 10. The SDK reuses checkpoint SQL, keeps range updates tied to actual range changes, and refreshes peer tokens on HELLO and explicit policy changes. SQLite bytes and receive ranges still commit together before ACK.

## Steady-state allocation pass

The benchmark now reports C++ allocation counts from file consent through sender receipt and byte-for-byte receiver verification. Run either workload with `--require-no-cxx-allocations` to make a nonzero count fail. Static builds include both assertions in CTest. The static Opus test also counts allocations while submitting, transmitting and playing active PCM frames.

| Linux host workload | Before at `67f18d8` | After |
|---|---:|---:|
| C++ allocation calls during the 8 MiB in-memory transfer | 214,609 | 0 |
| Median elapsed time, 10 interleaved in-memory runs at 20-byte slices | 0.195 s | 0.191 s |
| C++ allocation calls during the 1 MiB persistent transfer | — | 0 |
| C++ allocation calls during active full-duplex Opus frames | — | 0 |

Both in-memory revisions used the same Release benchmark with the C++ allocation counter. Elapsed times were comparable within run variability. A separate GNU linker-wrap diagnostic counted 312,286 calls to `malloc`, `calloc` or `realloc` from statically linked code on one optimized 8 MiB run. This catches C dependencies such as SQLite. Shared-library internals, connection and call setup, new offer admission, public-room storage and platform callbacks are outside the C++ allocation assertion.

Each transport endpoint reserves a 64 KiB transmit arena when it attaches. Encrypted records are written directly there, and inbound authentication decrypts in the framer's buffer. Progress events, range metadata and DATA/ACK payloads use bounded storage. Voice slots are reserved at call preparation. Text validity is checked during the digest pass. SQLite still commits received bytes and ranges together before ACK.

## Sub-100 ms transfer

The same 8 MiB benchmark with 20-byte slices and zero simulated delay reached an **84.5 ms median**. GCC 14.2 Release builds ran 20 times per revision in alternating blocks. The comparison includes hashing, staging, consent, sender receipt and byte-for-byte readback.

| Linux host wall time | Before at `2b7ea5c` | After |
|---|---:|---:|
| Median | 192 ms | 84.5 ms |
| p95, nearest rank | 263 ms | 102 ms |
| Range | 187–313 ms | 83–126 ms |
| Runs below 100 ms | 0/20 | 17/20 |
| C++ allocation calls after consent | 0 | 0 |

An independent wire-counter check recorded 507,924 slices and 10,010,975 bytes before and after. Runtimes configured for ephemeral storage stage payloads in owned memory and advance progress after the bytes are copied. The simulator revisits application queues on complete records, drained transmit queues, host advances, clock changes and room revisions.

Persistent mode uses SQLite transactions to commit payload and checkpoint metadata before ACK. The table measures the ephemeral host workload.

## Opt-in compression

Use `transfer_benchmark memory 8 5 --compress --require-no-cxx-allocations` to test the LZ4 path with the same byte pattern. The compressed in-memory benchmark passes the same C++ allocation assertion after consent. This repeating pattern is highly compressible, so use representative payloads for deployment estimates.

A separate acknowledged host transport run sent 512 KiB of generated JSON logs over 20-byte slices and verified the original SHA-256 and every received byte. It counted 626,010 wire bytes with raw transfer and 77,799 with LZ4, an 87.6% reduction. The previous SDK received the same object in raw form with 626,010 wire bytes after the new sender requested compression.

## Nearby consumer profiling

The [0.10 capacity expansion](../docs/expanded-rooms-2026-11-29.md) adds
`nearby_capacity.py CURRENT_CONSUMER`: nine consumers with eight authenticated
neighbors each,500 generated private publications verified by all nine, about
4,000 outbound records plus startup metadata, and five trials×100 CPU calls.
It uses ephemeral native stores and20-byte transport during setup; timed
snapshot/processing calls exclude transport and durable writes. This is a
current-build scale check near the unchanged4,096-row ceiling, not a matched
before/after, RF capacity or battery benchmark.

The [second consumer pass](../docs/room-capacity-performance-2026-11-29.md)
adds `nearby_rooms.py BEFORE_LIBRARY AFTER_LIBRARY` for 500 retained private
messages and consumed SDK metadata, plus the separate Android
`suite=roomPerformance` workload. It compares native polling CPU without
altering retention, admission, ACK or radio policy. See that review for exact
scope, raw evidence and the room-capacity topology checks.

The [29 November 2026 review](../docs/performance-review-2026-11-29.md) covers the Android/Linux consumer, shared UI and an independent SDK profile. It keeps consumer measurements separate from SDK transfer, hardware radio and voice acceptance gates.

Preserve the previous Release consumer library and web directory before rebuilding. Build each consumer against the same installed SDK and dependencies; the comparison baseline for this pass is `ace7101`. These scripts never open a Bluetooth connection:

```sh
python3 benchmarks/nearby_host.py /absolute/before/libnearby_chat_host.so \
  /absolute/after/libnearby_chat_host.so > host-comparison.json

# Serve before/web on 127.0.0.1:17896 and after/web on 127.0.0.1:17895.
# Use a fresh task-owned Chromium profile, remote-debugging port 9235, and
# a fresh blank page; never attach this fixture to a personal browser or phone.
UI_CDP=9235 node benchmarks/nearby_ui.mjs > ui-comparison.json
```

The host script uses ephemeral public-ABI consumers, real ordered 20-byte setup, 256 sequential direct messages and 64 rate-limited room publications. Setup is outside the timer. It alternates before/after order across nine trials of 300 calls; the empty case also measures consumer polling. It retains the SDK's admission limits. This is CPU work without persistent I/O or radio timing.

The UI script alternates seven trials of 40 polls with 500 cached messages, 4,096 receipts and three peers. It records elapsed time, DOM mutations, settings writes, focus retention and CPU samples. Set `PROFILE_DIR` to an ignored output directory to retain raw Chromium CPU profiles. Its functional checks cover late receipts, contact rename, verification and peer removal. This synthetic workload does not establish phone frame rates or call deadlines.

For Android, build/install the separate `assembleDebugAndroidTest` APK and the product APK under comparison on an isolated API 36 AVD. Install the same test APK for both versions. Then run:

```sh
ANDROID_SERIAL=emulator-5560 PERF_RESULT=android-state.json \
  python3 benchmarks/android_state.py
```

The emulator-only instrumentation calls the actual Activity state action, checks current/inbox/returned-state isolation and measures nine trials of five calls after warmup. The populated case uses 500 transient messages, including 250 retained inbox rows, plus 4,096 receipts. It restores the original maps on the main executor before service ticks resume; no synthetic history is persisted. Run before/after/after/before with the same test APK and final APK, and keep raw trials. Process-wide Java allocation statistics may include other threads; CPU time is measured on the calling main thread. Avoid simultaneous builds, other benchmarks or media tests during timing.

For an SDK diagnostic profile, configure a separate `RelWithDebInfo` build with `-pg` in C/C++ and executable linker flags, build `transfer_benchmark`, run `memory 8 10 --require-no-cxx-allocations`, and inspect `gprof`. Instrumented timings are not Release throughput comparisons. Hardware performance counters may be unavailable under the host's existing security policy; do not change that policy to collect them.

## Screen-off consumer CPU

Prepare a quiet, screen-off device with background chat enabled, preserving its
identity/history/settings. `python3 benchmarks/android_idle.py SERIAL LABEL
OUTPUT.json` records five minutes of app CPU, main-thread scheduler slices and
the consumer's counts-only diagnostic dump. It does not reset system battery
statistics, request exemptions or export messages/contacts/keys. Run alternating
old/new APKs with the same peer count and no concurrent build/profile workload.
Record charging state and temperature: USB-powered samples are CPU evidence,
not battery-discharge evidence. Optional `--pc-port PORT --pc-client CLIENT
--pc-peer FINGERPRINT` verifies a task-owned PC connection at every sample and
holds its SDK link handle to detect reconnects between sampled points.
The PC process must have an owned window heartbeat; this tool never takes over
an existing user window. Exclude runs whose connection state changes.
The collector retains a changed-connection run with a false stability flag;
do not include it in matched CPU results.
