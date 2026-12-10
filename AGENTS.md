# ProximityLink SDK contributor instructions

Read `DESIGN.md`, `IMPLEMENTATION_STATUS.md` and `BUILD_LOG.md` before changing code.
The imported milestone records are preserved verbatim under `docs/history/`;
they include superseded protocol and separate application work. Use the current
public headers and `docs/wire.md` for the active wire v2 / C ABI v2 contract.

- Keep the SDK independently buildable, UI-free and portable across POSIX targets.
  Native radio adapters, Android test apps and Nearby consumers belong in separate
  repositories. Do not add an application dependency to the SDK.
- Consumers use only installed public headers and `ProximityLink::core`. Run the
  boundary checker and build the external C ABI, file and structured-data examples.
- Preserve bounds, per-service authorization, explicit receive/call consent,
  durable receipts and immutable staged snapshots for restart recovery.
- Keep optional media separate from reliable objects. Never activate capture
  automatically or relax admission, queue, deadline or playback thresholds.
- Keep dependencies and licenses pinned. Run appropriate CTest, sanitizer and
  fuzz checks, and record only checks that actually ran.
- Host and simulated results do not qualify physical Bluetooth, battery life,
  platform adapters or independent cryptographic review.
- Preserve milestone records. Keep commits local; do not push or publish without
  the user's request.
