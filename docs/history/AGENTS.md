# ProximityLink — coding agent instructions

Read `DESIGN.md` in full before implementation. It is the authoritative product and protocol specification. Use its numbered phases and acceptance gates. Record any ambiguities, proposed changes and evidence in `BUILD_LOG.md`; do not silently change wire formats or scope.

- Treat the reusable SDK and public API as the primary product; chat is a reference consumer only. Keep core UI-free and independently packageable, with a versioned C ABI, language bindings, documented app-service namespaces and scoped policy. Never require the chat app or private headers in another consumer. Build an external CLI and structured-data example against installed SDK artifacts, and enforce the dependency boundary in CI.
- Implement embedded-library v1, not an OS-wide broker. Validate cross-service routing and authorization, immutable namespace-bound transfer/resume state, unknown-schema rejection, service-specific quotas, consent and events. Do not claim cross-process radio sharing.
- Build a portable C++20 SDK first, with thin native platform adapters. Start with a host-buildable CMake project and deterministic in-process transport simulation before real radios.
- Preserve pairing-free BLE GATT chat and arbitrary binary file transfer as the baseline. No mandatory account, cloud, internet, root or OS-level Bluetooth bond. Voice is optional, explicitly accepted, and may negotiate an authorized link upgrade.
- Implement bounded fragmentation and reassembly, durable resume, deduplication, integrity checks, authenticated session security and hostile-input validation. Use established crypto libraries/protocol implementations; do not invent cryptography.
- Keep live audio separate from reliable object queues; enforce deadlines, backpressure and user consent. Never silently pair or activate microphones.
- Keep dependencies pinned, document licenses, and add reproducible CI, unit tests, fuzz/sanitizer targets and deterministic fault injection. Do not claim hardware support or passing physical-device tests without evidence.
- Implement incrementally. Start with phases 0 and 1; run tests and show results before moving to later gates. Do not block on unavailable hardware: isolate adapters, provide reproducible manual test instructions and mark those gates pending.
- Maintain a concise README with build/test commands and a build log with completed gates, outstanding blockers and next steps. Prefer small reviewable commits. Do not publish releases or change unrelated repositories without authorization.
