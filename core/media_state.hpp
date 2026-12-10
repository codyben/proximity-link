#pragma once
#include "security.hpp"
#include "fixed_queue.hpp"

namespace pl {
struct VoiceState;
struct VideoPacket {
    std::array<std::uint8_t,1400> data{};
    std::size_t length{};
    std::uint64_t time{};
    unsigned width{}, height{};
};
// One ordered record in flight; bounded codec queues live in VoiceState.
// This object never owns a platform socket or exports session key material.
class MediaLane {
    SecureChannel tls_;
    Framer framer_;
    Fingerprint local_, remote_, parent_, token_;
    Id service_, call_;
    bool initiator_, video_, binding_sent_{}, bound_{}, ready_sent_{}, ready_received_{};
    std::array<std::uint8_t,max_body+wire_prefix> wire_{};
    std::size_t size_{}, offset_{}, peeked_{};
    std::uint64_t created_, progress_, received_, first_probe_{}, last_probe_{}, last_keepalive_{};
    std::array<std::uint64_t,100> probes_{};
    std::array<std::uint32_t,100> rtts_{};
    unsigned sent_{}, acknowledged_{}, incoming_{}, rate_{}, rtt_{};
    FixedQueue<std::array<std::uint8_t,10>,16> echoes_;
    void send(unsigned,View,std::uint64_t);
    void receive(VoiceState&,const Record&,std::uint64_t);
public:
    const std::uint64_t handle;
    VideoPacket outgoing_video, incoming_video;
    std::uint64_t last_video{};
    MediaLane(const Identity&,bool,const Fingerprint&,const Fingerprint&,const Fingerprint&,
              const Id&,const Id&,bool,std::uint64_t,std::uint64_t);
    bool active() const { return bound_ && ready_sent_ && ready_received_; }
    bool bound() const { return bound_; }
    unsigned rate() const { return rate_; }
    unsigned rtt() const { return rtt_; }
    void feed(VoiceState&,View,std::uint64_t);
    View peek();
    void commit(std::size_t,std::uint64_t);
    void step(VoiceState&,std::uint64_t);
};
void ingest_voice_audio(VoiceState&,Reader&,std::uint64_t);
}
