# Licensing and third-party notices

The source checkout did not contain a project-wide license granting rights to
the original ProximityLink code. This local extraction does not select or imply
a new license. The owner must choose the project's license before external
distribution. No remote or public release is created by this import.

Third-party components retain their upstream terms:

| Component | Version | Terms | Included notice |
|---|---|---|---|
| SQLite amalgamation | 3.50.4 | Public domain | Source-file header |
| LZ4 block codec | 1.10.0 | BSD-2-Clause | [LICENSE](third_party/lz4/LICENSE) |
| OpenSSL | 3.5.10 | Apache-2.0 | [LICENSE.txt](third_party/openssl/LICENSE.txt) |
| Optional Opus | 1.6.1 | BSD-3-Clause | [LICENSE.txt](third_party/opus/LICENSE.txt) |

The public cryptographic fixtures and their attribution are documented in
[tests/fixtures/README.md](tests/fixtures/README.md). Full OpenSSL and Opus source
trees are obtained by the checksum-verified build helper rather than vendored.
See the [dependency inventory](third_party/README.md) for source hashes.
