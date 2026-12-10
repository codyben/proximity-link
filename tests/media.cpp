#include <pl/transport.h>
#include "../examples/common/sim_pair.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <cmath>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while(false)
using sample::check;
struct Node {
    pl_runtime* runtime{};
    pl_service *service{}, *other{};
    pl_link link{};
    pl_peer peer{};
    pl_media media{};
    explicit Node(bool central,unsigned identity=0) {
        const std::array<uint8_t,64> seed{static_cast<uint8_t>(identity)};
        const pl_config config{sizeof(config),PL_ABI_VERSION,nullptr,nullptr,identity ? seed.data() : nullptr}; check(pl_create(&config,&runtime));
        check(pl_use_host_transport(runtime));
        const pl_service_config svc{sizeof(svc),PL_ABI_VERSION,{{90}},2,0,nullptr,0,PL_AUTO_TEXT};
        check(pl_register_service(runtime,&svc,&service));
        auto foreign = svc; foreign.id.bytes[0] = 91;
        check(pl_register_service(runtime,&foreign,&other));
        check(pl_set_discoverable(service,1)); check(pl_set_discoverable(other,1)); check(pl_start(runtime));
        const pl_link_config lane{sizeof(lane),PL_ABI_VERSION,central ? 1u : 0u,512,512};
        check(pl_transport_attach(runtime,&lane,&link));
    }
    ~Node() { pl_destroy(runtime); }
};
bool control(Node& from,Node& to) {
    std::array<uint8_t,512> bytes{}; uint32_t count{};
    const auto status = pl_transport_peek(from.runtime,from.link,bytes.data(),bytes.size(),&count);
    if (status == PL_EMPTY) return false;
    check(status); check(pl_transport_feed(to.runtime,to.link,bytes.data(),count));
    check(pl_transport_commit(from.runtime,from.link,count)); return true;
}
void drain(Node& a,Node& b,unsigned elapsed = 0) {
    check(pl_transport_step(a.runtime,elapsed)); check(pl_transport_step(b.runtime,elapsed));
    for (unsigned i=0;i<4096;++i) { const bool first = control(a,b); if (!control(b,a) && !first) return; }
    throw std::runtime_error("control did not drain");
}
pl_call_info info(Node& node,const pl_uuid& id) {
    pl_call_info result{sizeof(result),PL_ABI_VERSION};
    check(pl_get_call(node.service,node.peer,&id,&result)); return result;
}
bool media(Node& from,Node& to,const pl_uuid& id) {
    const uint8_t* bytes{}; uint32_t size{};
    const auto status = pl_media_peek(from.service,from.peer,&id,from.media,&bytes,&size);
    if (status == PL_EMPTY) return false;
    check(status);
    const uint8_t* repeated{}; uint32_t again{};
    check(pl_media_peek(from.service,from.peer,&id,from.media,&repeated,&again));
    CHECK(repeated == bytes && again == size);
    const auto partial = std::min(size,37u);
    check(pl_media_feed(to.service,to.peer,&id,to.media,bytes,partial));
    check(pl_media_commit(from.service,from.peer,&id,from.media,partial)); return true;
}
void pump(Node& a,Node& b,const pl_uuid& id,unsigned elapsed = 20) {
    drain(a,b,elapsed);
    for (unsigned i=0;i<4096;++i) {
        check(pl_media_step(a.service,a.peer,&id,a.media)); check(pl_media_step(b.service,b.peer,&id,b.media));
        const bool first = media(a,b,id); if (!media(b,a,id) && !first) return;
    }
    throw std::runtime_error("media did not drain");
}
pl_uuid prepare(Node& a,Node& b,bool video) {
    drain(a,b);
    a.peer = sample::peer(a.service).handle; b.peer = sample::peer(b.service).handle;
    const pl_call_config config{sizeof(config),PL_ABI_VERSION,video ? 1u : 0u};
    pl_uuid id{}; check(pl_start_call_ex(a.service,a.peer,&config,&id)); drain(a,b);
    pl_media premature = 5;
    CHECK(pl_media_attach(b.service,b.peer,&id,&premature) == PL_POLICY && !premature);
    CHECK(!info(a,id).capture_allowed && !info(b,id).capture_allowed);
    check(pl_accept_call(b.service,b.peer,&id,1)); drain(a,b);
    CHECK(pl_call_media_listen(a.service,a.peer,&id,0x81) == PL_POLICY);
    CHECK(pl_call_media_listen(b.service,b.peer,&id,0x100) == PL_INVALID);
    check(pl_call_media_listen(b.service,b.peer,&id,0x81)); drain(a,b);
    CHECK(info(a,id).media_psm == 0x81 && !info(a,id).capture_allowed);
    check(pl_media_attach(a.service,a.peer,&id,&a.media)); check(pl_media_attach(b.service,b.peer,&id,&b.media));
    CHECK(a.media && b.media && a.media != b.media);
    CHECK(pl_media_attach(a.service,a.peer,&id,&premature) == PL_POLICY && !premature);
    const auto foreign = sample::peer(a.other).handle;
    CHECK(pl_media_step(a.other,foreign,&id,a.media) == PL_NOT_FOUND);
    CHECK(pl_media_step(a.service,a.peer,&id,b.media) == PL_NOT_FOUND);
    return id;
}
pl_uuid setup(Node& a,Node& b,bool video) {
    const auto id=prepare(a,b,video);
    pump(a,b,id,0);
    CHECK(!info(a,id).capture_allowed && !info(b,id).capture_allowed);
    for (unsigned i=0;i<105;++i) pump(a,b,id);
    CHECK(info(a,id).state == PL_CALL_ACTIVE && info(b,id).state == PL_CALL_ACTIVE);
    CHECK(info(a,id).media_bound && info(b,id).media_bound && info(a,id).available_bps >= 120000);
    return id;
}
void exchange_and_replay() {
    Node a(true),b(false); const auto id = setup(a,b,true);
    std::array<int16_t,PL_PCM_SAMPLES> pcm{}, received{};
    for (unsigned i=0;i<pcm.size();++i) pcm[i] = static_cast<int16_t>(6000*std::sin(i*0.125));
    unsigned played[2]{};
    for (unsigned i=0;i<35;++i) {
        check(pl_submit_pcm(a.service,a.peer,&id,pcm.data(),pcm.size()));
        check(pl_submit_pcm(b.service,b.peer,&id,pcm.data(),pcm.size()));
        CHECK(pl_submit_pcm(a.service,a.peer,&id,pcm.data(),pcm.size()) == PL_BACKPRESSURE);
        pump(a,b,id);
        unsigned side=0;
        for (auto* n : {&a,&b}) {
            const auto status=pl_poll_pcm(n->service,n->peer,&id,received.data(),received.size());
            CHECK(status == PL_OK || status == PL_EMPTY);
            if (status == PL_OK) { ++played[side]; CHECK(std::ranges::any_of(received,[](auto x){return x != 0;})); }
            ++side;
        }
    }
    CHECK(played[0] >= 30 && played[1] >= 30);
    const std::array<uint8_t,6> jpeg{0xff,0xd8,0,0,0xff,0xd9};
    check(pl_submit_video(a.service,a.peer,&id,jpeg.data(),jpeg.size(),64,48));
    CHECK(pl_submit_video(a.service,a.peer,&id,jpeg.data(),jpeg.size(),64,48) == PL_BACKPRESSURE);
    CHECK(pl_submit_video(a.service,a.peer,&id,jpeg.data(),jpeg.size(),129,48) == PL_INVALID);
    pump(a,b,id); std::array<uint8_t,1400> image{}; uint32_t count{};
    check(pl_poll_video(b.service,b.peer,&id,image.data(),image.size(),&count));
    CHECK(count == jpeg.size() && std::equal(jpeg.begin(),jpeg.end(),image.begin()));
    check(pl_set_mute(a.service,a.peer,&id,1)); CHECK(!info(a,id).capture_allowed);
    CHECK(pl_submit_pcm(a.service,a.peer,&id,pcm.data(),pcm.size()) == PL_POLICY);
    // Replaying a complete TLS record must end only this call, leaving chat up.
    check(pl_submit_pcm(b.service,b.peer,&id,pcm.data(),pcm.size()));
    check(pl_media_step(b.service,b.peer,&id,b.media));
    const uint8_t* bytes{}; check(pl_media_peek(b.service,b.peer,&id,b.media,&bytes,&count));
    std::array<uint8_t,4098> copy{}; std::copy_n(bytes,count,copy.begin());
    check(pl_media_feed(a.service,a.peer,&id,a.media,copy.data(),count));
    check(pl_media_commit(b.service,b.peer,&id,b.media,count));
    CHECK(pl_media_feed(a.service,a.peer,&id,a.media,copy.data(),count) == PL_INTEGRITY);
    CHECK(info(a,id).state == PL_CALL_ENDED && !info(a,id).capture_allowed);
    CHECK(pl_media_step(a.service,a.peer,&id,a.media) == PL_NOT_FOUND);
    CHECK(sample::peer(a.service).handle == a.peer);
}
void lifetime() {
    Node a(true),b(false); const auto id = setup(a,b,false);
    check(pl_transport_detach(a.runtime,a.link));
    CHECK(pl_media_step(a.service,a.peer,&id,a.media) == PL_DISCONNECTED);
}
void crossed_sessions(bool same_identities) {
    Node a(true,1),b(false,2),c(true,same_identities?1:3),d(false,same_identities?2:4);
    const auto first=prepare(a,b,false), second=prepare(c,d,false);
    bool rejected=false;
    for(unsigned i=0;i<4096&&!rejected;++i) {
        for(auto pair : {std::pair{&a,&d},std::pair{&d,&a}}) {
            auto& source=*pair.first;auto& target=*pair.second;
            const auto& source_id=pair.first==&a?first:second;
            const auto& target_id=pair.second==&a?first:second;
            const auto step=pl_media_step(source.service,source.peer,&source_id,source.media);
            if(step==PL_INTEGRITY){rejected=true;break;}
            check(step);
            const uint8_t* bytes{};uint32_t size{};
            const auto status=pl_media_peek(source.service,source.peer,&source_id,source.media,&bytes,&size);
            if(status==PL_EMPTY)continue;check(status);
            const auto prefix=std::min(size,244u);
            const auto accepted=pl_media_feed(target.service,target.peer,&target_id,target.media,bytes,prefix);
            if(accepted==PL_INTEGRITY){rejected=true;break;}
            check(accepted);check(pl_media_commit(source.service,source.peer,&source_id,source.media,prefix));
        }
    }
    CHECK(rejected);
    CHECK(!info(a,first).capture_allowed&&!info(d,second).capture_allowed);
    CHECK(sample::peer(a.service).handle==a.peer&&sample::peer(d.service).handle==d.peer);
}
void write_deadline() {
    Node a(true),b(false);const auto id=setup(a,b,false);
    std::array<int16_t,320> pcm{};check(pl_submit_pcm(a.service,a.peer,&id,pcm.data(),pcm.size()));
    check(pl_media_step(a.service,a.peer,&id,a.media));
    const uint8_t* bytes{};uint32_t count{};check(pl_media_peek(a.service,a.peer,&id,a.media,&bytes,&count));
    check(pl_media_commit(a.service,a.peer,&id,a.media,1));
    check(pl_transport_step(a.runtime,400));
    check(pl_media_peek(a.service,a.peer,&id,a.media,&bytes,&count));
    check(pl_media_commit(a.service,a.peer,&id,a.media,1));
    check(pl_transport_step(a.runtime,101));
    CHECK(info(a,id).state==PL_CALL_ENDED&&!info(a,id).capture_allowed);
    CHECK(info(a,id).result==PL_TIMEOUT);
    CHECK(sample::peer(a.service).handle==a.peer);
}
int main() try { exchange_and_replay(); lifetime(); crossed_sessions(false); crossed_sessions(true); write_deadline(); return 0; }
catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
