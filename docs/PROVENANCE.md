# SDK extraction provenance

This is a new local Git repository, prepared on 10 December 2026 from the
`ProximityLink` working tree beside it. The source checkout's HEAD was
`2897711f29e9b238597917dbffe8f51a7748d589` and its original main baseline was
`170ca6a`. The source working tree contained uncommitted wire v2 / C ABI v2
development; this import includes those SDK changes. It is not an export of
only the committed HEAD and is not a tagged release.

The source Git repository, its local commits, application code, build artifacts
and milestone records have not been moved or rewritten. This repository starts
with a new SDK-only import commit. The owner subsequently selected
`https://github.com/codyben/proximity-link.git` as `origin`. Nothing was pushed.

`SOURCE_MANIFEST.json` lists original paths and SHA-256 hashes of imported files
before extraction-specific adjustments. Core, public headers, codec sources,
SDK tests, examples and binding implementation are imported unchanged except
for the repository boundary checker. The Python smoke fixture's bounded pump
was expanded for larger v2 credentials after its old 100-chunk limit failed;
SDK handshake timeouts are unchanged. Changes to packaging remove the application
CMake branch, rename the dependency helper, adjust documentation/CI paths and
install standalone documentation, examples and notices. No protocol, ABI, consent, durability,
content bound or media acceptance threshold is changed by the extraction.

Original AGENTS, DESIGN, IMPLEMENTATION_STATUS and BUILD_LOG records and the
old transfer profiling report are retained verbatim under `docs/history/`.
They include separate consumer work and old protocol evidence. Links in those
archives retain their original checkout context and may point to files absent
from this SDK repository. The root records describe current SDK qualification.

Excluded deliberately: Nearby and terminal chat apps, Android test app, native
platform probes/adapters, app-specific benchmarks, APKs, private runtime stores,
dependency build trees and the original `.git`. The portable ordered-transport
API remains available for separate adapters and consumers.
