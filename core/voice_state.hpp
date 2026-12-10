#pragma once
#include "protocol.hpp"
#include "fixed_queue.hpp"
#include "media_state.hpp"
#include <memory>

struct OpusEncoder;
struct OpusDecoder;
namespace pl {
constexpr std::size_t max_voice_packet = 400;
constexpr std::size_t voice_outbound_frames = 5, voice_jitter_frames = 8;
struct VoicePacket {
    std::uint32_t sequence{};
    std::uint64_t time{};
    std::size_t length{};
    std::array<std::uint8_t,max_voice_packet> content{};
    View payload() const { return View(content).first(length); }
};
struct VoiceBuffers {
    FixedQueue<VoicePacket,voice_outbound_frames> outbound;
    std::array<VoicePacket,voice_jitter_frames> inbound{};
};
struct VoiceState {
    Id service{}, id{};
    unsigned phase{}, result{};
    bool muted{}, probe_sent{}, local_ready{}, remote_ready{}, submitted{}, playout{};
    std::uint64_t started{}, probe_at{}, last_submit{}, next_playout{};
    std::uint32_t sequence{}, expected{}, dropped{}, concealed{}, rtt_ms{};
    bool video{}, external{}, media_offered{}, media_used{};
    unsigned media_psm{};
    Fingerprint media_token{};
    std::unique_ptr<MediaLane> media;
    std::unique_ptr<OpusEncoder,void(*)(OpusEncoder*)> encoder{nullptr,nullptr};
    std::unique_ptr<OpusDecoder,void(*)(OpusDecoder*)> decoder{nullptr,nullptr};
    std::unique_ptr<VoiceBuffers> buffers;
};
}
