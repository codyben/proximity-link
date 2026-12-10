# SDK transfer profiling

Build the SDK in Release mode with its pinned dependencies, then build and run
the benchmark:

```sh
cmake --build build-release --target transfer_benchmark --parallel 4
build-release/transfer_benchmark memory 8 5 --require-no-cxx-allocations
build-release/transfer_benchmark disk 1 3 --require-no-cxx-allocations
build-release/transfer_benchmark memory 8 5 --compress --require-no-cxx-allocations
```

The workloads use simulated ordered 20-byte values, check the sender's verified
receipt and compare every byte read from the receiver. Persistent runs use
private SQLite stores. The timer includes source submission and staging.

The allocation counter observes C++ allocation calls after consent through
verified completion/readback in a static build. It excludes C dependency
allocations, connection setup and platform callbacks. Shared builds cannot
reliably interpose the same internal counter, so the three allocation CTests
are enabled only for static builds.

Use identical compiler flags, workloads and storage, alternate repeated runs,
and avoid concurrent builds/profiling when comparing performance. Host timings
are not radio throughput or battery results. No new comparative speedup is
claimed by extracting this repository. Earlier measurements remain in the
verbatim [historical report](../docs/history/TRANSFER_PROFILING.md) with their
original protocol/revision scope.
