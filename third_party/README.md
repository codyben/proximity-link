# Dependency inventory

- OpenSSL3.5.10 SSL/Crypto (Apache-2.0), exactly pinned. TLS1.3,
  X25519MLKEM768, ML-DSA-65, AES-256-GCM, SHA-256 and RNG.
  Source SHA256 `809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03`.
  [Upstream release](https://openssl-library.org/source/).
  Noise/classical protocol implementation and migration code are removed.
- SQLite3.50.4 amalgamation (public domain), source archive
  [sqlite-amalgamation-3500400.zip](https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip),
  SHA256 `1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032`.
  Compiled privately with extension loading disabled.
- LZ41.10.0 (BSD-2-Clause), checked-in upstream v1.10.0 block codec.
  The wrapper hides symbols from consumer LZ4 dependencies.
  [Source](https://github.com/lz4/lz4/tree/v1.10.0/lib), [license](lz4/LICENSE).
- Optional Opus1.6.1 (BSD-3-Clause), source SHA256
  `6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1`.
  [Upstream release](https://opus-codec.org/downloads/). Required by the beta
  media build; the default SDK still builds with voice disabled.
- CMake3.24+, C++20 and Python3.12 for the optional dependency/build helpers.
  Normal CMake SDK consumers do not require Python. GCC13.3 and NDK29 Clang
  are available on this PC; current run evidence is recorded in BUILD_LOG.md.
- Optional Android native cross-builds use a separately installed NDK;
  the helper defaults to NDK29.0.13113456 and native API29. There are no
  Gradle, AndroidX, Java/Kotlin, Bluetooth D-Bus or app UI dependencies in
  this repository. Platform adapters and applications are separate consumers.

`tools/build_dependencies.py` verifies source hashes before extraction
and installs only to a selected build directory. An arbitrary system OpenSSL
version is not an accepted substitute. Historical app/probe results do not
qualify this SDK snapshot. See [project licensing](../NOTICE.md).
