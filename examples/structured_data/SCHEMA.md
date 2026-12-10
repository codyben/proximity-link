# Inventory snapshot v1

Register service `5568b804-b367-4e5c-9165-8ac2e4f4ef7f` major 1 and schema ID `inventory.snapshot` version 1. The sample exchanges an application object with MIME `application/cbor`. The payload is a deterministic CBOR map with one required UTF-8 key `count` and an unsigned integer value. The host explicitly accepts offers of this schema. Independent implementations must validate the payload after the SDK verifies its bytes.
