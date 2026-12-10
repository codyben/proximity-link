#ifndef PROXIMITYLINK_H
#define PROXIMITYLINK_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(PL_SHARED)
# if defined(PL_BUILD)
#  define PL_API __declspec(dllexport)
# else
#  define PL_API __declspec(dllimport)
# endif
#elif defined(__GNUC__)
# define PL_API __attribute__((visibility("default")))
#else
# define PL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PL_ABI_VERSION 2u
/* Bounded simultaneous links per runtime, including unauthenticated links.
   Radio adapters may support fewer; this is a software ceiling, not an RF guarantee. */
#define PL_MAX_DIRECT_PEERS 8u
typedef int32_t pl_result;
enum {
    PL_OK = 0, PL_INVALID = 1, PL_UNSUPPORTED = 2, PL_POLICY = 3,
    PL_BACKPRESSURE = 4, PL_QUOTA = 5, PL_DISCONNECTED = 6,
    PL_CANCELLED = 7, PL_INTEGRITY = 8, PL_TIMEOUT = 9, PL_IO = 10,
    PL_NOT_FOUND = 11, PL_CONFLICT = 12, PL_EMPTY = 13,
    PL_PERMISSION = 14, PL_NO_COMMON_SERVICE = 15
};

typedef struct pl_runtime pl_runtime;
typedef struct pl_service pl_service;
typedef struct pl_simulator pl_simulator;
typedef struct { uint8_t bytes[16]; } pl_uuid;
typedef struct { uint8_t bytes[32]; } pl_fingerprint;
typedef uint64_t pl_peer; /* Session-scoped and service-scoped. Zero is invalid. */
typedef struct {
    pl_peer handle;
    pl_fingerprint fingerprint;
    uint32_t verified;
} pl_peer_info;
typedef struct {
    uint32_t size, abi_version;
    uint32_t type;
    pl_peer peer;
    pl_fingerprint fingerprint;
    pl_uuid transfer;
    uint64_t bytes, total;
    pl_result result;
    uint32_t inbound;
    pl_uuid room;
} pl_event;
enum {
    PL_PEER_UP = 1, PL_PEER_DOWN = 2, PL_EVENTS_OVERFLOW = 3,
    PL_OBJECT_OFFERED = 4, PL_TRANSFER_PROGRESS = 5, PL_TRANSFER_DONE = 6, PL_ROOM_MESSAGE = 7, PL_CALL_INCOMING = 8, PL_CALL_CHANGED = 9
};
enum {
    PL_QUEUED = 1, PL_WAITING_CONSENT = 2, PL_TRANSFERRING = 3, PL_PAUSED = 4,
    PL_VERIFIED = 5, PL_FAILED = 6, PL_TRANSFER_CANCELLED = 7
};
enum { PL_OUTBOUND = 0, PL_INBOUND = 1 };
enum { PL_KIND_TEXT = 1, PL_KIND_FILE = 2, PL_KIND_APPLICATION = 4 };
typedef struct {
    uint32_t size, abi_version;
    uint32_t kind;
    const char* content_type;
    const char* display_name;
    const char* schema;
    uint32_t schema_version;
} pl_object_config;
typedef struct {
    uint32_t size, abi_version;
    uint32_t inbound, state, kind;
    pl_result result;
    uint64_t bytes, total;
    pl_fingerprint peer;
    pl_uuid id;
    uint8_t sha256[32];
    char content_type[129], display_name[256], schema[129];
    uint32_t schema_version;
} pl_transfer_info;

typedef struct {
    uint32_t size, abi_version;
    pl_simulator* simulator;
    /* Existing app-private UTF-8 directory, or NULL for ephemeral storage.
       A persistent directory requires a stable identity_seed and exclusive runtime ownership. */
    const char* storage_directory;
    /* Host-protected 64 random bytes, stable across restarts, or NULL for ephemeral identity.
       Copied by pl_create. Never persisted by the SDK. */
    const uint8_t* identity_seed;
} pl_config;
typedef struct {
    const char* id;
    uint32_t version;
} pl_schema;
typedef struct {
    uint32_t size, abi_version;
    pl_uuid id;
    uint16_t major;
    uint16_t schema_count;
    const pl_schema* schemas;
    uint64_t quota_bytes;
    uint32_t receive_flags;
} pl_service_config;
enum { PL_AUTO_TEXT = 1u };
enum { PL_CAP_SIMULATOR = 1u, PL_CAP_NATIVE_BLE = 2u, PL_CAP_VOICE = 4u, PL_CAP_HOST_TRANSPORT = 8u };

/* Runtime and simulator calls must be serialized on the host executor.
   Handles are borrowed until unregister/destroy. Events are polled. */
PL_API uint32_t pl_abi_version(void);
/* Public identity only; no private key material is returned. */
PL_API pl_result pl_identity_fingerprint(const pl_runtime*, pl_fingerprint*);
enum { PL_KEX_X25519_MLKEM768 = 1u, PL_AUTH_MLDSA65 = 1u, PL_CIPHER_AES256_GCM = 1u };
typedef struct {
    uint32_t size, abi_version;
    uint32_t wire_major, key_agreement, authentication, cipher, verified;
    pl_fingerprint fingerprint;
} pl_security_info;
/* Session/service-scoped negotiated profile, available only for eligible peers.
   Authentication proves key possession; verified is explicit human trust. */
PL_API pl_result pl_get_peer_security(pl_service*, pl_peer, pl_security_info*);
PL_API pl_result pl_create(const pl_config*, pl_runtime**);
PL_API void pl_destroy(pl_runtime*);
PL_API pl_result pl_start(pl_runtime*);
PL_API pl_result pl_stop(pl_runtime*);
PL_API uint32_t pl_capabilities(const pl_runtime*);
PL_API pl_result pl_register_service(pl_runtime*, const pl_service_config*, pl_service**);
PL_API pl_result pl_unregister_service(pl_service*);
PL_API pl_result pl_set_discoverable(pl_service*, uint32_t enabled);
PL_API pl_result pl_list_peers(pl_service*, pl_peer_info* buffer, uint32_t capacity, uint32_t* count);
PL_API pl_result pl_poll_events(pl_service*, pl_event*);
PL_API pl_result pl_verify_peer(pl_service*, pl_peer, const pl_fingerprint*);
PL_API pl_result pl_block_peer(pl_service*, const pl_fingerprint*, uint32_t blocked);
PL_API pl_result pl_forget_peer(pl_service*, const pl_fingerprint*);
PL_API pl_result pl_send_text(pl_service*, pl_peer, const uint8_t*, uint64_t length, pl_uuid* id);
PL_API pl_result pl_get_transfer(pl_service*, const pl_fingerprint*, const pl_uuid*,
                                 uint32_t inbound, pl_transfer_info*);
PL_API pl_result pl_list_transfers(pl_service*, pl_transfer_info* buffer, uint32_t capacity,
                                   uint32_t* count);
PL_API pl_result pl_read_received(pl_service*, const pl_fingerprint*, const pl_uuid*,
                                  uint64_t offset, uint8_t* buffer, uint32_t capacity,
                                  uint32_t* read);
/* send_object copies bytes; send_file stages a snapshot in bounded memory. */
PL_API pl_result pl_send_object(pl_service*, pl_peer, const pl_object_config*, const uint8_t*,
                                uint64_t length, pl_uuid* id);
PL_API pl_result pl_send_file(pl_service*, pl_peer, const pl_object_config*, const char* utf8_path,
                              pl_uuid* id);
enum { PL_COMPRESS_IF_SMALLER = 1u };
/* The flag opts in to compression with a capable peer. Progress totals, SHA-256
   and offsets passed to pl_read_received describe the original bytes. */
PL_API pl_result pl_send_object_ex(pl_service*, pl_peer, const pl_object_config*, const uint8_t*,
                                   uint64_t length, uint32_t flags, pl_uuid* id);
PL_API pl_result pl_send_file_ex(pl_service*, pl_peer, const pl_object_config*, const char* utf8_path,
                                 uint32_t flags, pl_uuid* id);
/* Synchronous sequential source for a file or typed binary object. Set *read to
   the number of bytes written (at most capacity), or zero at EOF. Short reads
   are allowed. Return a non-PL_OK result to abort staging. The source must
   yield exactly length bytes followed by EOF and must not reenter the SDK.
   The SDK keeps a snapshot and does not retain the callback or context. */
typedef pl_result (*pl_stream_read_fn)(void* context, uint8_t* buffer, uint32_t capacity,
                                      uint32_t* read);
PL_API pl_result pl_send_stream(pl_service*, pl_peer, const pl_object_config*, uint64_t length,
                                pl_stream_read_fn, void* context, uint32_t flags, pl_uuid* id);
PL_API pl_result pl_pause_transfer(pl_service*, const pl_fingerprint*, const pl_uuid*);
PL_API pl_result pl_resume_transfer(pl_service*, const pl_fingerprint*, const pl_uuid*);
PL_API pl_result pl_cancel_transfer(pl_service*, const pl_fingerprint*, const pl_uuid*);
typedef struct {
    uint32_t size, abi_version, content_length, originated_here;
    pl_uuid id;
    pl_fingerprint origin;
    uint64_t created_time;
    uint8_t content[1024];
} pl_room_message;
enum { PL_ROOM_RELAY = 1u, PL_ROOM_ALLOW_PLAINTEXT = 2u };
PL_API pl_result pl_room_subscribe(pl_service*, const pl_uuid* room, uint32_t relay);
/* Plaintext is opt-in per room. It permits signed text visible to observers of the link. */
PL_API pl_result pl_room_subscribe_ex(pl_service*, const pl_uuid* room, uint32_t flags);
PL_API pl_result pl_room_unsubscribe(pl_service*, const pl_uuid* room);
PL_API pl_result pl_room_publish(pl_service*, const pl_uuid* room, const uint8_t* text,
                                 uint32_t length, pl_uuid* message);
PL_API pl_result pl_room_publish_plaintext(pl_service*, const pl_uuid* room, const uint8_t* text,
                                           uint32_t length, pl_uuid* message);
PL_API pl_result pl_room_list(pl_service*, const pl_uuid* room, pl_room_message* buffer,
                              uint32_t capacity, uint32_t* count);
/* Optional direct Opus. The host manages capture/playback and uses capture_allowed
   from the current query as its consent gate. No API starts a microphone. */
enum {
    PL_CALL_OFFERED = 1, PL_CALL_RINGING = 2, PL_CALL_PROBING = 3,
    PL_CALL_ACTIVE = 4, PL_CALL_ENDED = 5
};
#define PL_PCM_SAMPLES 320u
typedef struct {
    uint32_t size, abi_version, state, capture_allowed, muted;
    pl_result result;
    uint32_t probe_rtt_ms, dropped, concealed;
    uint32_t video, media_psm, media_bound, available_bps;
} pl_call_info;
typedef struct { uint32_t size, abi_version, video; } pl_call_config;
PL_API pl_result pl_start_call(pl_service*, pl_peer, pl_uuid*);
PL_API pl_result pl_start_call_ex(pl_service*, pl_peer, const pl_call_config*, pl_uuid*);
PL_API pl_result pl_accept_call(pl_service*, pl_peer, const pl_uuid*, uint32_t accepted);
PL_API pl_result pl_end_call(pl_service*, pl_peer, const pl_uuid*);
PL_API pl_result pl_set_mute(pl_service*, pl_peer, const pl_uuid*, uint32_t muted);
PL_API pl_result pl_get_call(pl_service*, pl_peer, const pl_uuid*, pl_call_info*);
PL_API pl_result pl_submit_pcm(pl_service*, pl_peer, const pl_uuid*, const int16_t*, uint32_t samples);
PL_API pl_result pl_poll_pcm(pl_service*, pl_peer, const pl_uuid*, int16_t*, uint32_t capacity);
/* Ordered CoC adapter. All operations share the runtime's serial executor.
   Opaque handles expire with their accepted parent call. No key is exported.
   Listen only on the GATT peripheral; the central reads media_psm. No pairing.
   peek borrows immutable bytes until commit; commit only accepted byte counts. */
typedef uint64_t pl_media;
PL_API pl_result pl_call_media_listen(pl_service*, pl_peer, const pl_uuid*, uint32_t psm);
PL_API pl_result pl_media_attach(pl_service*, pl_peer, const pl_uuid*, pl_media*);
PL_API pl_result pl_media_feed(pl_service*, pl_peer, const pl_uuid*, pl_media, const uint8_t*, uint32_t);
PL_API pl_result pl_media_peek(pl_service*, pl_peer, const pl_uuid*, pl_media, const uint8_t**, uint32_t*);
PL_API pl_result pl_media_commit(pl_service*, pl_peer, const pl_uuid*, pl_media, uint32_t);
PL_API pl_result pl_media_step(pl_service*, pl_peer, const pl_uuid*, pl_media);
PL_API pl_result pl_media_detach(pl_service*, pl_peer, const pl_uuid*, pl_media);
/* JPEG profile: <=1400 bytes, <=128x96, at most 2 frames/s. One pending frame.
   The host decodes/validates the image; this API never opens a camera. */
PL_API pl_result pl_submit_video(pl_service*, pl_peer, const pl_uuid*, const uint8_t*, uint32_t, uint32_t width, uint32_t height);
PL_API pl_result pl_poll_video(pl_service*, pl_peer, const pl_uuid*, uint8_t*, uint32_t capacity, uint32_t* length);

PL_API pl_result pl_discard_received(pl_service*, const pl_fingerprint*, const pl_uuid*);
PL_API pl_result pl_accept_object(pl_service*, const pl_fingerprint*, const pl_uuid*, uint32_t accept);



#ifdef __cplusplus
}
#endif
#endif
