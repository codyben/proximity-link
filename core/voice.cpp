#include "voice.hpp"

#ifdef PL_WITH_VOICE
#include <opus/opus.h>
#include <limits>
#include <atomic>

namespace pl {
namespace {
constexpr std::uint64_t frame_duration = 20'000, end_deadline = 100'000, jitter_delay = 60'000;
constexpr std::uint64_t offer_expiry = 30'000'000, probe_expiry = 5'000'000;
constexpr unsigned profile = 1, probe_echo = 1, probe_payload = 66;

pl_service* scope(Connection& link, unsigned side, const Id& service) {
    auto& runtime = endpoint(link,side);
    const auto found = runtime.services.find(service);
    return found != runtime.services.end() && service_eligible(link,side,service) ? found->second.get() : nullptr;
}
bool running(const VoiceState& call) { return call.phase && call.phase != PL_CALL_ENDED; }
void emit_call(Connection& link, unsigned side, const VoiceState& call, unsigned type) {
    auto& runtime = endpoint(link,side);
    const auto service = runtime.services.find(call.service);
    if (service == runtime.services.end()) return;
    pl_event event{};
    event.type = type;
    event.peer = service_peer(link,side,call.service);
    event.fingerprint = to_c<pl_fingerprint>(remote_fingerprint(link,side));
    event.transfer = to_c<pl_uuid>(call.id);
    event.result = static_cast<pl_result>(call.result);
    emit(*service->second,event);
}
void transmit(Connection& link, unsigned side, unsigned opcode, View payload) {
    send_application(link,side,opcode,3,payload);
}
void outcome(Connection& link, unsigned side, const Id& id, unsigned opcode, unsigned reason) {
    Bytes body(id.begin(),id.end());
    put(body,reason,2);
    transmit(link,side,opcode,body);
}
void terminate(Connection& link, unsigned side, VoiceState& call, unsigned result) {
    call.phase = PL_CALL_ENDED;
    call.result = result;
    call.encoder.reset();
    call.decoder.reset();
    call.buffers.reset();
    call.media.reset();
    call.media_token = {};
    emit_call(link,side,call,PL_CALL_CHANGED);
}
bool prepare(Connection& link, unsigned side, VoiceState& call) {
    int result = 0;
    auto* encoder = opus_encoder_create(16000,1,OPUS_APPLICATION_VOIP,&result);
    call.encoder = {encoder,opus_encoder_destroy};
    if (result != OPUS_OK || !encoder ||
        opus_encoder_ctl(encoder,OPUS_SET_BITRATE(16000)) != OPUS_OK) return false;
    auto* decoder = opus_decoder_create(16000,1,&result);
    call.decoder = {decoder,opus_decoder_destroy};
    if (result != OPUS_OK || !decoder) return false;
    call.buffers = std::make_unique<VoiceBuffers>();
    call.phase = PL_CALL_PROBING;
    call.started = virtual_time(link);
    emit_call(link,side,call,PL_CALL_CHANGED);
    return true;
}
void activate(Connection& link, unsigned side, VoiceState& call) {
    if (call.phase == PL_CALL_PROBING && call.local_ready && call.remote_ready) {
        call.phase = PL_CALL_ACTIVE;
        emit_call(link,side,call,PL_CALL_CHANGED);
    }
}
void probe(Connection& link, unsigned side, VoiceState& call, unsigned kind) {
    Bytes body(call.id.begin(),call.id.end());
    put(body,kind,1);
    body.resize(probe_payload);
    transmit(link,side,call_stats,body);
}
void ingest_audio(VoiceState& call, Reader& reader, std::uint64_t now) {
    const auto sequence = static_cast<std::uint32_t>(reader.number(4));
    const auto timestamp = static_cast<std::uint32_t>(reader.number(4));
    const auto length = reader.number(2);
    require(length && length <= max_voice_packet && timestamp == sequence*PL_PCM_SAMPLES,"bad audio frame");
    const auto payload = reader.take(static_cast<std::size_t>(length));
    reader.end();
    if (call.phase != PL_CALL_ACTIVE) return;
    if (opus_packet_get_nb_samples(payload.data(),static_cast<int>(payload.size()),16000) != PL_PCM_SAMPLES) {
        ++call.dropped;
        return;
    }
    if (!call.playout) {
        call.expected = sequence;
        call.next_playout = now + jitter_delay;
        call.playout = true;
    }
    const auto distance = sequence-call.expected;
    auto& packet = call.buffers->inbound[sequence % voice_jitter_frames];
    if (distance >= voice_jitter_frames || packet.length ||
        now > call.next_playout + distance*frame_duration) {
        ++call.dropped;
        return;
    }
    packet.sequence = sequence;
    packet.length = payload.size();
    std::copy(payload.begin(),payload.end(),packet.content.begin());
}
template<class Action>
pl_result use_call(pl_service* service, pl_peer peer, const pl_uuid* id, Action action) {
    if (!service || !id) return PL_INVALID;
    Connection* link{};
    unsigned side{};
    if (!(pl_capabilities(service->owner) & PL_CAP_VOICE)) return PL_UNSUPPORTED;
    if (!has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
    auto& call = voice_state(*link,side);
    if (call.service != service->id || call.id != from_c<Id>(*id) || !call.phase) return PL_NOT_FOUND;
    return boundary([&] { return action(*link,side,call); });
}
}
void ingest_voice_audio(VoiceState& call,Reader& reader,std::uint64_t now) { ingest_audio(call,reader,now); }
bool pause_bulk(Connection& link, unsigned side) {
    const auto phase = voice_state(link,side).phase;
    return phase == PL_CALL_PROBING || phase == PL_CALL_ACTIVE;
}
void close_voice(Connection& link, unsigned side) noexcept {
    auto& call = voice_state(link,side);
    if (running(call)) terminate(link,side,call,PL_DISCONNECTED);
}
bool pump_voice(Connection& link, unsigned side) {
    auto& call = voice_state(link,side);
    if (!running(call)) return false;
    if (!scope(link,side,call.service)) {
        outcome(link,side,call.id,call_end,PL_POLICY);
        terminate(link,side,call,PL_POLICY);
        return true;
    }
    const auto now = virtual_time(link);
    if (call.external && call.phase == PL_CALL_PROBING && call.media) {
        try {
            call.media->step(call,now);
            if (call.media->active()) {
                call.local_ready = call.remote_ready = true;
                call.rtt_ms = call.media->rtt();
                activate(link,side,call);
            }
        } catch (...) {
            outcome(link,side,call.id,call_end,PL_INTEGRITY);
            terminate(link,side,call,PL_INTEGRITY);
            return true;
        }
    }
    if (call.external && call.phase == PL_CALL_ACTIVE) {
        try { call.media->step(call,now); }
        catch (...) {
            outcome(link,side,call.id,call_end,PL_TIMEOUT);
            terminate(link,side,call,PL_TIMEOUT);
        }
        return false;
    }
    if (call.phase != PL_CALL_ACTIVE) {
        const auto deadline = call.phase == PL_CALL_PROBING ? (call.external ? 15'000'000 : probe_expiry) : offer_expiry;
        if (now-call.started >= deadline) {
            outcome(link,side,call.id,call_end,PL_TIMEOUT);
            terminate(link,side,call,PL_TIMEOUT);
            return true;
        }
        if (call.phase == PL_CALL_PROBING && !call.external && !call.probe_sent) {
            call.probe_at = now;
            call.probe_sent = true;
            probe(link,side,call,0);
            return true;
        }
        return false;
    }
    while (!call.buffers->outbound.empty() && now-call.buffers->outbound.front().time >= end_deadline) {
        call.buffers->outbound.pop_front();
        ++call.dropped;
    }
    if (call.buffers->outbound.empty() || call.muted) return false;
    const auto& frame = call.buffers->outbound.front();
    std::array<std::uint8_t,16+4+4+2+max_voice_packet> payload;
    PacketWriter writer(payload);
    writer.append(call.id);
    writer.put(frame.sequence,4);
    writer.put(frame.sequence*PL_PCM_SAMPLES,4);
    writer.put(frame.length,2);
    writer.append(frame.payload());
    transmit(link,side,audio_frame,View(payload).first(payload.size()-writer.remaining()));
    call.buffers->outbound.pop_front();
    return true;
}
void receive_voice(Connection& link, unsigned side, const Record& record) {
    if (!peer_supports_voice(link,side)) {
        require(record.flags == 1,"voice is not negotiated");
        return;
    }
    auto& call = voice_state(link,side);
    Reader reader{record.payload};
    const auto id = reader.array<16>();
    if (record.type == call_offer) {
        const auto service = reader.array<16>();
        const auto requested = reader.number(1);
        reader.end();
        require(id != Id{},"invalid call ID");
        const bool external = native_connection(link);
        if ((external ? (requested != 2 && requested != 3) : requested != profile) || !scope(link,side,service)) {
            outcome(link,side,id,call_reject,PL_POLICY);
            return;
        }
        if (running(call)) {
            if (call.phase != PL_CALL_OFFERED || call.service != service || call.id <= id) {
                outcome(link,side,id,call_reject,PL_CONFLICT);
                return;
            }
            terminate(link,side,call,PL_CONFLICT);
        }
        if (voice_busy(link,side)) {
            outcome(link,side,id,call_reject,PL_CONFLICT);
            return;
        }
        call = VoiceState{};
        call.id = id;
        call.service = service;
        call.phase = PL_CALL_RINGING;
        call.external = external;
        call.video = requested == 3;
        call.started = virtual_time(link);
        emit_call(link,side,call,PL_CALL_INCOMING);
        return;
    }
    if (!running(call) || id != call.id || !scope(link,side,call.service)) return;
    switch (record.type) {
    case call_accept:
        require(reader.number(1) == (call.external ? (call.video ? 3u : 2u) : profile),"bad call profile");
        reader.end();
        if (call.phase == PL_CALL_OFFERED && !prepare(link,side,call)) {
            outcome(link,side,id,call_end,PL_UNSUPPORTED);
            terminate(link,side,call,PL_UNSUPPORTED);
        }
        break;
    case call_reject:
    case call_end: {
        const auto result = reader.number(2);
        reader.end();
        require(result <= PL_NO_COMMON_SERVICE,"bad call outcome");
        terminate(link,side,call,static_cast<unsigned>(result));
        break;
    }
    case call_ready:
        reader.end();
        require(!call.external,"media admission required");
        if (call.phase == PL_CALL_PROBING) {
            call.remote_ready = true;
            activate(link,side,call);
        }
        break;
    case audio_frame:
        require(!call.external,"audio requires CoC");
        ingest_audio(call,reader,virtual_time(link));
        break;
    case call_stats: {
        require(!call.external,"probe requires CoC");
        const auto kind = reader.number(1);
        require(kind <= probe_echo && record.payload.size() == probe_payload,"invalid probe");
        if (call.phase != PL_CALL_PROBING) break;
        if (kind == 0) probe(link,side,call,probe_echo);
        else if (call.probe_sent && !call.local_ready) {
            const auto elapsed = virtual_time(link)-call.probe_at;
            call.rtt_ms = static_cast<std::uint32_t>((elapsed+999)/1000);
            if (elapsed > 150'000 || !modeled_voice_path(link)) {
                outcome(link,side,id,call_end,PL_UNSUPPORTED);
                terminate(link,side,call,PL_UNSUPPORTED);
            } else {
                call.local_ready = true;
                transmit(link,side,call_ready,id);
                activate(link,side,call);
            }
        }
        break;
    }
    case upgrade_offer: {
        require(call.external && call.phase == PL_CALL_PROBING && connection_initiator(link,side) &&
            !call.media_offered,"unauthorized CoC offer");
        const auto psm = reader.number(2);
        require(psm >= 0x80 && psm <= 0xff,"invalid LE CoC PSM");
        call.media_token = reader.array<32>(); reader.end();
        require(call.media_token != Fingerprint{},"invalid media token");
        call.media_psm = psm; call.media_offered = true;
        emit_call(link,side,call,PL_CALL_CHANGED);
        break;
    }
    default: require(record.flags == 1,"upgrade path unavailable");
    }
}
}

pl_result pl_start_call_ex(pl_service* service, pl_peer peer, const pl_call_config* config, pl_uuid* id) {
    if (!service || !id) return PL_INVALID;
    if (!config || config->size < sizeof(*config) || config->abi_version != PL_ABI_VERSION || config->video > 1) return PL_INVALID;
    if (!(pl_capabilities(service->owner) & PL_CAP_VOICE)) return PL_UNSUPPORTED;
    pl::Connection* link{};
    unsigned side{};
    if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
    if (!pl::peer_supports_voice(*link,side)) return PL_UNSUPPORTED;
    if (config->video && !pl::native_connection(*link)) return PL_UNSUPPORTED;
    return pl::boundary([&] {
        auto& call = pl::voice_state(*link,side);
        if (pl::running(call) || pl::voice_busy(*link,side)) return PL_CONFLICT;
        pl::VoiceState next;
        pl::random_bytes(next.id);
        next.service = service->id;
        next.phase = PL_CALL_OFFERED;
        next.external = pl::native_connection(*link);
        next.video = config->video != 0;
        next.started = pl::virtual_time(*link);
        pl::Bytes body(next.id.begin(),next.id.end());
        pl::append(body,next.service);
        pl::put(body,next.external ? (next.video ? 3 : 2) : pl::profile,1);
        pl::transmit(*link,side,pl::call_offer,body);
        call = std::move(next);
        *id = pl::to_c<pl_uuid>(call.id);
        pl::emit_call(*link,side,call,PL_CALL_CHANGED);
        return PL_OK;
    });
}
pl_result pl_start_call(pl_service* service,pl_peer peer,pl_uuid* id) {
    const pl_call_config config{sizeof(config),PL_ABI_VERSION,0};
    return pl_start_call_ex(service,peer,&config,id);
}
pl_result pl_accept_call(pl_service* service, pl_peer peer, const pl_uuid* id, uint32_t accepted) {
    if (accepted > 1) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        if (call.phase != PL_CALL_RINGING) return PL_CONFLICT;
        if (accepted && pl::virtual_time(link)-call.started < pl::offer_expiry && pl::prepare(link,side,call)) {
            pl::Bytes body(call.id.begin(),call.id.end());
            pl::put(body,call.external ? (call.video ? 3 : 2) : pl::profile,1);
            pl::transmit(link,side,pl::call_accept,body);
        } else {
            const auto reason = accepted ? PL_UNSUPPORTED : PL_CANCELLED;
            pl::outcome(link,side,call.id,pl::call_reject,reason);
            pl::terminate(link,side,call,reason);
        }
        return PL_OK;
    });
}
pl_result pl_end_call(pl_service* service, pl_peer peer, const pl_uuid* id) {
    return pl::use_call(service,peer,id,[](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        if (!pl::running(call)) return PL_CONFLICT;
        pl::outcome(link,side,call.id,pl::call_end,PL_OK);
        pl::terminate(link,side,call,PL_OK);
        return PL_OK;
    });
}
pl_result pl_set_mute(pl_service* service, pl_peer peer, const pl_uuid* id, uint32_t muted) {
    if (muted > 1) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection&,unsigned,pl::VoiceState& call) {
        if (call.phase != PL_CALL_ACTIVE) return PL_POLICY;
        call.muted = muted != 0;
        if (call.muted) call.buffers->outbound.clear();
        return PL_OK;
    });
}
pl_result pl_get_call(pl_service* service, pl_peer peer, const pl_uuid* id, pl_call_info* out) {
    if (!out || out->size < sizeof(*out) || out->abi_version != PL_ABI_VERSION) return PL_INVALID;
    const auto size = out->size;
    *out = {};
    out->size = size;
    out->abi_version = PL_ABI_VERSION;
    return pl::use_call(service,peer,id,[&](pl::Connection&,unsigned,pl::VoiceState& call) {
        out->state = call.phase;
        out->capture_allowed = call.phase == PL_CALL_ACTIVE && !call.muted;
        out->muted = call.muted;
        out->result = static_cast<pl_result>(call.result);
        out->probe_rtt_ms = call.rtt_ms;
        out->dropped = call.dropped;
        out->concealed = call.concealed;
        out->video = call.video;
        out->media_psm = call.media_psm;
        out->media_bound = call.media && call.media->bound();
        out->available_bps = call.media ? call.media->rate() : 0;
        return PL_OK;
    });
}
pl_result pl_submit_pcm(pl_service* service, pl_peer peer, const pl_uuid* id, const int16_t* pcm, uint32_t n) {
    if (!pcm || n != PL_PCM_SAMPLES) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        if (call.phase != PL_CALL_ACTIVE || call.muted) return PL_POLICY;
        const auto now = pl::virtual_time(link);
        if ((call.submitted && now-call.last_submit < pl::frame_duration) ||
            call.buffers->outbound.full()) return PL_BACKPRESSURE;
        auto& packet = call.buffers->outbound.next_slot();
        const auto encoded = opus_encode(call.encoder.get(),pcm,PL_PCM_SAMPLES,
                                         packet.content.data(),packet.content.size());
        if (encoded < 1) return PL_IO;
        if (call.submitted)
            call.sequence += static_cast<std::uint32_t>((now-call.last_submit)/pl::frame_duration);
        packet.sequence = call.sequence;
        packet.time = now;
        packet.length = static_cast<std::size_t>(encoded);
        call.buffers->outbound.push_back();
        call.submitted = true;
        call.last_submit = now;
        return PL_OK;
    });
}
pl_result pl_poll_pcm(pl_service* service, pl_peer peer, const pl_uuid* id, int16_t* pcm, uint32_t n) {
    if (!pcm || n < PL_PCM_SAMPLES) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        if (call.phase != PL_CALL_ACTIVE) return PL_POLICY;
        const auto now = pl::virtual_time(link);
        if (!call.playout || now < call.next_playout) return PL_EMPTY;
        if (now-call.next_playout > pl::end_deadline) {
            const auto skip = (now-call.next_playout)/pl::frame_duration;
            call.expected += static_cast<std::uint32_t>(skip);
            call.next_playout += skip*pl::frame_duration;
            for (auto& packet : call.buffers->inbound)
                if (packet.length && packet.sequence-call.expected >= pl::voice_jitter_frames)
                    packet.length = 0;
        }
        const auto expected = call.expected++;
        auto& next = call.buffers->inbound[expected % pl::voice_jitter_frames];
        call.next_playout += pl::frame_duration;
        const bool present = next.length && next.sequence == expected;
        const auto decoded = opus_decode(call.decoder.get(),present ? next.content.data() : nullptr,
            present ? static_cast<int>(next.length) : 0,pcm,PL_PCM_SAMPLES,0);
        if (present) next.length = 0;
        else ++call.concealed;
        if (decoded != PL_PCM_SAMPLES) {
            std::fill_n(pcm,PL_PCM_SAMPLES,0);
            return PL_INTEGRITY;
        }
        return PL_OK;
    });
}
pl_result pl_call_media_listen(pl_service* service,pl_peer peer,const pl_uuid* id,uint32_t psm) {
    if (psm < 0x80 || psm > 0xff) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        if (!call.external || call.phase != PL_CALL_PROBING || pl::connection_initiator(link,side) || call.media_offered)
            return PL_POLICY;
        pl::random_bytes(call.media_token);
        pl::Bytes body(call.id.begin(),call.id.end());
        pl::put(body,psm,2); pl::append(body,call.media_token);
        pl::transmit(link,side,pl::upgrade_offer,body);
        call.media_offered = true; call.media_psm = psm;
        pl::emit_call(link,side,call,PL_CALL_CHANGED);
        return PL_OK;
    });
}
pl_result pl_media_attach(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media* out) {
    if (!out) return PL_INVALID;
    *out = 0;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        if (!call.external || call.phase != PL_CALL_PROBING || !call.media_offered || call.media_used ||
            pl::virtual_time(link)-call.started >= 15'000'000) return PL_POLICY;
        static std::atomic<std::uint64_t> next{1};
        const auto handle = next.fetch_add(1,std::memory_order_relaxed);
        if (!handle) return PL_QUOTA;
        call.media = std::make_unique<pl::MediaLane>(*service->owner->identity,pl::connection_initiator(link,side),
            pl::remote_fingerprint(link,side),pl::parent_binding(link,side),call.media_token,
            call.service,call.id,call.video,pl::virtual_time(link),handle);
        call.media_used = true;
        *out = handle;
        return PL_OK;
    });
}
namespace {
template<class Action>
pl_result use_media(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle,Action action) {
    if (!handle) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        if (!call.media || call.media->handle != handle) return PL_NOT_FOUND;
        try { return action(link,side,call); }
        catch (...) {
            pl::outcome(link,side,call.id,pl::call_end,PL_INTEGRITY);
            pl::terminate(link,side,call,PL_INTEGRITY);
            return PL_INTEGRITY;
        }
    });
}
}
pl_result pl_media_feed(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle,const uint8_t* bytes,uint32_t count) {
    if (!bytes || !count || count > pl::max_body) return PL_INVALID;
    return use_media(service,peer,id,handle,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        call.media->feed(call,{bytes,count},pl::virtual_time(link)); return PL_OK;
    });
}
pl_result pl_media_peek(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle,const uint8_t** bytes,uint32_t* count) {
    if (!bytes || !count) return PL_INVALID;
    *bytes = nullptr; *count = 0;
    return use_media(service,peer,id,handle,[&](pl::Connection&,unsigned,pl::VoiceState& call) {
        const auto data = call.media->peek();
        *bytes = data.data(); *count = static_cast<uint32_t>(data.size());
        return data.empty() ? PL_EMPTY : PL_OK;
    });
}
pl_result pl_media_commit(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle,uint32_t accepted) {
    return use_media(service,peer,id,handle,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        call.media->commit(accepted,pl::virtual_time(link)); return PL_OK;
    });
}
pl_result pl_media_step(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle) {
    return use_media(service,peer,id,handle,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        call.media->step(call,pl::virtual_time(link));
        if (call.media->active() && call.phase == PL_CALL_PROBING) {
            call.local_ready = call.remote_ready = true;
            call.rtt_ms = call.media->rtt(); pl::activate(link,side,call);
        }
        return PL_OK;
    });
}
pl_result pl_media_detach(pl_service* service,pl_peer peer,const pl_uuid* id,pl_media handle) {
    return use_media(service,peer,id,handle,[&](pl::Connection& link,unsigned side,pl::VoiceState& call) {
        pl::outcome(link,side,call.id,pl::call_end,PL_DISCONNECTED);
        pl::terminate(link,side,call,PL_DISCONNECTED); return PL_OK;
    });
}
pl_result pl_submit_video(pl_service* service,pl_peer peer,const pl_uuid* id,const uint8_t* bytes,uint32_t count,uint32_t width,uint32_t height) {
    if (!bytes || count < 4 || count > 1400 || !width || width > 128 || !height || height > 96 ||
        bytes[0] != 0xff || bytes[1] != 0xd8 || bytes[count-2] != 0xff || bytes[count-1] != 0xd9) return PL_INVALID;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        if (call.phase != PL_CALL_ACTIVE || !call.video || !call.media) return PL_POLICY;
        auto& lane = *call.media;
        const auto now = pl::virtual_time(link);
        if (lane.outgoing_video.length || (lane.last_video && now-lane.last_video < 500'000)) return PL_BACKPRESSURE;
        auto& frame = lane.outgoing_video;
        std::copy_n(bytes,count,frame.data.begin());
        frame.length = count; frame.width = width; frame.height = height; frame.time = lane.last_video = now;
        return PL_OK;
    });
}
pl_result pl_poll_video(pl_service* service,pl_peer peer,const pl_uuid* id,uint8_t* bytes,uint32_t capacity,uint32_t* count) {
    if (!bytes || !count) return PL_INVALID;
    *count = 0;
    return pl::use_call(service,peer,id,[&](pl::Connection& link,unsigned,pl::VoiceState& call) {
        if (call.phase != PL_CALL_ACTIVE || !call.video || !call.media) return PL_POLICY;
        auto& frame = call.media->incoming_video;
        if (frame.length && pl::virtual_time(link)-frame.time >= 500'000) { frame.length = 0; ++call.dropped; }
        if (!frame.length) return PL_EMPTY;
        if (capacity < frame.length) return PL_INVALID;
        *count = frame.length; std::copy_n(frame.data.begin(),frame.length,bytes);
        frame.length = 0; return PL_OK;
    });
}
#else
namespace pl {
bool pause_bulk(Connection&,unsigned) { return false; }
bool pump_voice(Connection&,unsigned) { return false; }
void receive_voice(Connection&,unsigned,const Record& record) { require(record.flags == 1,"voice disabled"); }
void close_voice(Connection&,unsigned) noexcept {}
}
pl_result pl_start_call(pl_service*,pl_peer,pl_uuid*) { return PL_UNSUPPORTED; }
pl_result pl_start_call_ex(pl_service*,pl_peer,const pl_call_config*,pl_uuid*) { return PL_UNSUPPORTED; }
pl_result pl_accept_call(pl_service*,pl_peer,const pl_uuid*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_end_call(pl_service*,pl_peer,const pl_uuid*) { return PL_UNSUPPORTED; }
pl_result pl_set_mute(pl_service*,pl_peer,const pl_uuid*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_get_call(pl_service*,pl_peer,const pl_uuid*,pl_call_info* out) {
    if (out && out->size >= sizeof(*out)) out->capture_allowed = 0;
    return PL_UNSUPPORTED;
}
pl_result pl_submit_pcm(pl_service*,pl_peer,const pl_uuid*,const int16_t*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_poll_pcm(pl_service*,pl_peer,const pl_uuid*,int16_t*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_call_media_listen(pl_service*,pl_peer,const pl_uuid*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_media_attach(pl_service*,pl_peer,const pl_uuid*,pl_media* out) { if (out) *out = 0; return PL_UNSUPPORTED; }
pl_result pl_media_feed(pl_service*,pl_peer,const pl_uuid*,pl_media,const uint8_t*,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_media_peek(pl_service*,pl_peer,const pl_uuid*,pl_media,const uint8_t** out,uint32_t* count) {
    if (out) *out = nullptr; if (count) *count = 0; return PL_UNSUPPORTED;
}
pl_result pl_media_commit(pl_service*,pl_peer,const pl_uuid*,pl_media,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_media_step(pl_service*,pl_peer,const pl_uuid*,pl_media) { return PL_UNSUPPORTED; }
pl_result pl_media_detach(pl_service*,pl_peer,const pl_uuid*,pl_media) { return PL_UNSUPPORTED; }
pl_result pl_submit_video(pl_service*,pl_peer,const pl_uuid*,const uint8_t*,uint32_t,uint32_t,uint32_t) { return PL_UNSUPPORTED; }
pl_result pl_poll_video(pl_service*,pl_peer,const pl_uuid*,uint8_t*,uint32_t,uint32_t* count) {
    if (count) *count = 0; return PL_UNSUPPORTED;
}
#endif
