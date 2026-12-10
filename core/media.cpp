#include "voice_state.hpp"
#include <proximitylink.h>
#include <algorithm>

#ifdef PL_WITH_VOICE
namespace pl {
namespace {
enum { binding = 0x40, probe, echo, ready, audio, video, keepalive };
constexpr unsigned probe_bytes = 192;
constexpr std::uint64_t write_deadline = 500'000, stall_deadline = 1'800'000;
}
MediaLane::MediaLane(const Identity& identity,bool initiator,const Fingerprint& remote,
    const Fingerprint& parent,const Fingerprint& token,const Id& service,const Id& call,
    bool with_video,std::uint64_t now,std::uint64_t id)
    : tls_(identity,initiator,true),local_(identity.fingerprint),remote_(remote),parent_(parent),
      token_(token),service_(service),call_(call),initiator_(initiator),video_(with_video),
      created_(now),progress_(now),received_(now),handle(id) {}
void MediaLane::send(unsigned type,View payload,std::uint64_t now) {
    require(!size_,"media record pending");
    size_ = wire_prefix+record_header+payload.size()+secure_overhead;
    tls_.seal(MutableView(wire_).first(size_),type,0,payload);
    offset_ = peeked_ = 0;
    progress_ = now;
}
void MediaLane::receive(VoiceState& call,const Record& record,std::uint64_t now) {
    require(record.stream == 0 && record.flags == 0,"invalid media record");
    Reader reader{record.payload};
    if (!bound_) {
        require(record.type == binding && tls_.remote_id == remote_,"media identity mismatch");
        require(reader.number(1) == 2 && reader.number(1) == (initiator_ ? 2u : 1u) &&
            reader.number(1) == (video_ ? 3u : 2u) && reader.array<16>() == service_ &&
            reader.array<16>() == call_ && reader.array<32>() == remote_ &&
            reader.array<32>() == local_ && reader.array<32>() == parent_ &&
            reader.array<32>() == token_,"media parent/call binding rejected");
        reader.end();
        bound_ = true;
        return;
    }
    switch (record.type) {
    case probe: {
        require(record.payload.size() == probe_bytes && incoming_ < 100,"invalid media probe");
        const auto sequence = reader.number(2);
        require(sequence == incoming_++,"unordered media probe");
        require(!echoes_.full(),"media echo backlog");
        std::copy_n(record.payload.begin(),10,echoes_.next_slot().begin());
        echoes_.push_back();
        break;
    }
    case echo: {
        require(record.payload.size() == 10,"invalid media echo");
        const auto sequence = reader.number(2), timestamp = reader.number(8);
        require(sequence == acknowledged_ && sequence < sent_ && timestamp == probes_[sequence] && now >= timestamp,
            "media probe replay");
        rtts_[acknowledged_++] = static_cast<unsigned>(std::min<std::uint64_t>(now-timestamp,UINT32_MAX));
        break;
    }
    case ready: {
        require(!ready_received_ && sent_ == 100 && incoming_ == 100,"premature media admission");
        const auto rate = reader.number(4), rtt = reader.number(4);
        reader.end();
        require(rate >= 120'000 && rtt <= 150,"remote media path inadequate");
        // Keep local evidence until our own admission completes.
        ready_received_ = true;
        break;
    }
    case audio:
        require(active(),"audio before media admission");
        ingest_voice_audio(call,reader,now);
        break;
    case video: {
        require(active() && video_,"video not accepted");
        const auto width = reader.number(2), height = reader.number(2);
        const auto size = reader.number(2);
        require(width && width <= 128 && height && height <= 96 && size >= 4 && size <= 1400,
            "video profile exceeded");
        const auto image = reader.take(size); reader.end();
        require(image[0] == 0xff && image[1] == 0xd8 && image[size-2] == 0xff && image[size-1] == 0xd9,
            "invalid JPEG envelope");
        if (incoming_video.length || (incoming_video.time && now-incoming_video.time < 500'000)) {
            ++call.dropped; break;
        }
        std::copy(image.begin(),image.end(),incoming_video.data.begin());
        incoming_video.length = size; incoming_video.time = now;
        incoming_video.width = width; incoming_video.height = height;
        break;
    }
    case keepalive: reader.end(); break;
    default: throw ProtocolError("unknown media opcode");
    }
}
void MediaLane::feed(VoiceState& call,View bytes,std::uint64_t now) {
    require(!bytes.empty() && bytes.size() <= max_body,"media input cap");
    framer_.feed(bytes,[&](MutableView body,bool plaintext) {
        require(!plaintext,"plaintext on media path");
        const auto clear = tls_.receive(body);
        if (!clear.empty()) {
            Reader record{clear};
            const auto type = static_cast<unsigned>(record.number(1));
            const auto flags = static_cast<unsigned>(record.number(1));
            const auto stream = static_cast<unsigned>(record.number(2));
            receive(call,Record{type,flags,stream,record.data},now); received_ = now;
        }
    });
}
View MediaLane::peek() {
    peeked_ = size_-offset_;
    return View(wire_).subspan(offset_,peeked_);
}
void MediaLane::commit(std::size_t accepted,std::uint64_t now) {
    require(accepted && accepted <= peeked_,"invalid media commit");
    (void)now;
    offset_ += accepted; peeked_ = 0;
    if (offset_ == size_) size_ = offset_ = 0;
}
void MediaLane::step(VoiceState& call,std::uint64_t now) {
    require(now >= created_,"media clock regressed");
    require(now-created_ < 30ull*60*1'000'000,"call duration exceeded");
    require(active() || now-created_ < 15'000'000,"media setup timeout");
    require(!active() || now-received_ < stall_deadline,"media stalled");
    require(!size_ || now-progress_ < write_deadline,"media write deadline");
    if (size_) return;
    const auto handshake = tls_.advance();
    if (!handshake.empty()) {
        require(handshake.size() <= wire_.size(),"media handshake cap");
        std::copy(handshake.begin(),handshake.end(),wire_.begin());
        size_ = handshake.size(); offset_ = peeked_ = 0; progress_ = now; return;
    }
    if (!tls_.ready()) return;
    require(tls_.remote_id == remote_,"media identity mismatch");
    if (!binding_sent_) {
        std::array<std::uint8_t,163> body{}; PacketWriter writer(body);
        writer.put(2,1); writer.put(initiator_ ? 1 : 2,1); writer.put(video_ ? 3 : 2,1);
        writer.append(service_); writer.append(call_); writer.append(local_); writer.append(remote_);
        writer.append(parent_); writer.append(token_);
        send(binding,body,now); binding_sent_ = true; return;
    }
    if (!bound_) return;
    if (!echoes_.empty()) {
        send(echo,echoes_.front(),now); echoes_.pop_front(); return;
    }
    if (sent_ < 100 && (!sent_ || now-last_probe_ >= 20'000)) {
        std::array<std::uint8_t,probe_bytes> body{}; PacketWriter writer(body);
        writer.put(sent_,2); writer.put(now,8);
        if (!sent_) first_probe_ = now;
        probes_[sent_++] = last_probe_ = now;
        send(probe,body,now); return;
    }
    if (!ready_sent_ && acknowledged_ == 100 && incoming_ == 100) {
        auto sorted = rtts_; std::sort(sorted.begin(),sorted.end());
        rtt_ = (sorted[94]+999)/1000;
        const auto elapsed = std::max<std::uint64_t>(1,now-first_probe_);
        rate_ = static_cast<unsigned>(200ull*probe_bytes*8*1'000'000/elapsed);
        require(rate_ >= 120'000 && rtt_ <= 150,"media path inadequate");
        std::array<std::uint8_t,8> body{}; PacketWriter writer(body);
        writer.put(rate_,4); writer.put(rtt_,4); send(ready,body,now);
        ready_sent_ = true; return;
    }
    if (!active()) return;
    while (!call.buffers->outbound.empty() && now-call.buffers->outbound.front().time >= 100'000) {
        call.buffers->outbound.pop_front(); ++call.dropped;
    }
    if (!call.muted && !call.buffers->outbound.empty()) {
        const auto& packet = call.buffers->outbound.front();
        std::array<std::uint8_t,10+max_voice_packet> body{}; PacketWriter writer(body);
        writer.put(packet.sequence,4); writer.put(packet.sequence*PL_PCM_SAMPLES,4);
        writer.put(packet.length,2); writer.append(packet.payload());
        send(audio,View(body).first(body.size()-writer.remaining()),now);
        call.buffers->outbound.pop_front(); return;
    }
    if (outgoing_video.length) {
        if (now-outgoing_video.time < 500'000) {
            std::array<std::uint8_t,1406> body{}; PacketWriter writer(body);
            writer.put(outgoing_video.width,2); writer.put(outgoing_video.height,2);
            writer.put(outgoing_video.length,2); writer.append(View(outgoing_video.data).first(outgoing_video.length));
            send(video,View(body).first(body.size()-writer.remaining()),now);
        } else ++call.dropped;
        outgoing_video.length = 0; return;
    }
    if (now-last_keepalive_ >= 500'000) { send(keepalive,{},now); last_keepalive_ = now; }
}
}
#endif
