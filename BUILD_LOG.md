# Standalone SDK build log

## 10 December 2026 — SDK-only repository extraction

Read the source checkout's AGENTS, DESIGN, IMPLEMENTATION_STATUS and BUILD_LOG
records and the local RTK command rule. Source HEAD is
`2897711f29e9b238597917dbffe8f51a7748d589`, with uncommitted SDK v2 development.
Prepared a sibling `ProximityLink-SDK` tree without altering the source checkout.

Imported portable core, public headers, CMake package, SDK tests/fixtures,
external examples, Python binding, native transfer benchmarks, pinned codec
sources and dependency licenses. Archived original milestone records verbatim
and recorded per-file source hashes. Removed the application CMake branch and
app manifest check, renamed the SDK dependency helper, and added standalone
integration/build/licensing/status records. No runtime protocol, ABI, bounds,
consent, durability or acceptance threshold changed during extraction.

No existing project-wide license was present in the source checkout; retained
third-party notices and recorded the owner's license decision as pending.
No remote, push, release publication or application/device mutation authorized.

Validation completed using GCC 13.3.0, CMake 3.28.3 and Python 3.12.3 on Linux
x86-64. The renamed dependency helper rebuilt OpenSSL 3.5.10 and Opus 1.6.1
inside `build-deps/`, verifying both source hashes from the copied local archive
cache. No network download or system install was needed.

- Fresh default static Release CTest: 11/11 passed in 195.94 s. This includes
  all raw/persistent/compressed post-consent C++ allocation assertions.
- Fresh shared Opus Release CTest: 10/10 passed in 133.34 s, including consent,
  authenticated media binding, replay/scoping and media write-deadline checks.
- Explicit built `build-release/transfer_test max-compressed`: exit 0, verifying
  the extended 64 MiB original-object compressed staged restart case.
- Boundary checker passed for all 10 core compilation units. No Android/JNI/app
  include was found in core/public headers. C ABI, file CLI and structured-data
  consumers built and passed CTest outside the source tree against a relocated
  static installation. A relocated shared Opus C ABI consumer also passed.
- Installed Python binding smoke initially failed because its old 100-prefix
  fixture did not deliver the larger v2 handshake. Updated only its bounded
  pump to 4,096 iterations, below the unchanged 10-second virtual handshake
  budget; handshake/text verified receipt/detach then passed. Binding
  implementation, SDK runtime and public API remain byte-identical to source.
- Clean installs now include repository docs, examples and notices with their
  relative layout preserved. Current source/installed Markdown links resolve;
  archived links intentionally retain original checkout context.
- Original source hashes, four archived records, HEAD and full porcelain status
  match the recorded snapshot. Whitespace check passes; immutable upstream and
  historical whitespace is preserved via attributes. Builds/dependencies/install
  outputs are ignored and excluded from the initial source commit.

Full CTest output and scope are recorded in
`docs/validation/2026-12-10.md`; detailed local build/install/consumer logs remain
under ignored `build-deps/`. Builds and tests overlapped, so these elapsed times
do not establish a speedup. No sanitizer/fuzz rerun, raw 64 MiB restart,
Android/device/radio/media playback or battery qualification ran for extraction.
No remote, push or release publication was performed.

## Local repository preparation follow-up

At the owner's request, configured `origin` as
`https://github.com/codyben/proximity-link.git` and kept the branch named `main`.
The owner will write the main README; removed the generated root README from
the local import commit and retained its draft outside the repository. Other
technical READMEs and archived milestone records remain intact. Native build
commands now live in `docs/building.md`, and README installation is optional so
packaging works before the owner adds it. Verified a clean install without the
main README and checked current documentation links. No runtime code changed;
native CTest suites were not repeated for this documentation/package adjustment.
No push was performed.
