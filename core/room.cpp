#include "cbor.hpp"
#include "simulator.hpp"
#include <chrono>

namespace pl {
namespace {
constexpr std::size_t cache_messages = 1000, cache_bytes = 2 * 1024 * 1024;
constexpr std::size_t seen_limit = 10000, origins_limit = 1024, page_limit = 16;
constexpr std::uint64_t lifetime_seconds = 600, residence = lifetime_seconds * 1'000'000;
constexpr std::uint64_t dedup_retention = 24ull * 60 * 60 * 1'000'000;
constexpr unsigned hop_limit = 3;
constexpr unsigned plaintext_page_bit = 0x80;
constexpr std::string_view domain = "ProximityLink/ROOM_MESSAGE/v2/ML-DSA-65";
constexpr std::size_t signed_fields_cap = 3200, fragment_header = 20;

void key(Bytes& bytes, unsigned n) { cbor::head(bytes,0,n); }
void key(Reader& reader, unsigned n) { require(cbor::head(reader,0) == n,"bad room field"); }
Bytes signature_input(View fields) {
    Bytes message;
    message.reserve(domain.size()+fields.size());
    append(message,cbor::utf8(domain));
    append(message,fields);
    return message;
}
Bytes immutable_fields(const RoomMessage& msg) {
    Bytes bytes;
    cbor::head(bytes,5,8);
    key(bytes,1); cbor::head(bytes,0,msg.plaintext ? 3 : 2);
    key(bytes,2); cbor::bytes(bytes,2,msg.key.service);
    key(bytes,3); cbor::bytes(bytes,2,msg.key.message);
    key(bytes,4); cbor::bytes(bytes,2,msg.signing);
    key(bytes,5); cbor::bytes(bytes,2,msg.key.room);
    key(bytes,6); cbor::bytes(bytes,3,msg.content);
    key(bytes,7); cbor::head(bytes,0,msg.created);
    key(bytes,8); cbor::head(bytes,0,msg.lifetime);
    return bytes;
}
RoomMessage parse(View packet, bool plaintext) {
    Reader outer{packet};
    require(cbor::head(outer,4) == 3,"bad room envelope");
    const auto length = cbor::head(outer,2);
    require(length <= signed_fields_cap && length > 0,"bad room field length");
    const auto fields = outer.take(static_cast<std::size_t>(length));
    const auto signature = cbor::byte_field<signature_size>(outer);
    const auto budget = cbor::head(outer,0);
    require(budget && budget <= hop_limit,"bad relay budget");
    outer.end();
    Reader r{fields};
    RoomMessage msg;
    require(cbor::head(r,5) == 8,"bad room message map");
    key(r,1); require(cbor::head(r,0) == (plaintext ? 3u : 2u),"wrong signed room version for transport");
    msg.plaintext = plaintext;
    key(r,2); msg.key.service = cbor::byte_field<16>(r);
    key(r,3); msg.key.message = cbor::byte_field<16>(r);
    key(r,4); msg.signing = cbor::byte_field<signing_key_size>(r);
    key(r,5); msg.key.room = cbor::byte_field<16>(r);
    key(r,6); const auto content = cbor::string_field(r,1024);
    const View text = cbor::utf8(content);
    msg.content.assign(text.begin(),text.end());
    key(r,7); msg.created = cbor::head(r,0);
    key(r,8); msg.lifetime = cbor::head(r,0);
    r.end();
    require(msg.key.service != Id{} && msg.key.room != Id{} && msg.key.message != Id{} &&
            msg.lifetime && msg.lifetime <= lifetime_seconds,"invalid room fields");
    msg.key.origin = identity_fingerprint(msg.signing);
    msg.signed_fields.assign(fields.begin(),fields.end());
    msg.signature.assign(signature.begin(),signature.end());
    msg.hops = static_cast<unsigned>(budget - 1);
    return msg;
}
Bytes encode(const RoomMessage& m) {
    Bytes result;
    cbor::head(result,4,3);
    cbor::bytes(result,2,m.signed_fields);
    cbor::bytes(result,2,m.signature);
    cbor::head(result,0,m.hops);
    return result;
}
void send_envelope(Connection& link,unsigned side,const RoomMessage& message,bool plaintext) {
    const auto body = encode(message);
    require(body.size() <= RoomSync::envelope_cap,"signed room envelope cap");
    const auto maximum = (plaintext ? max_room_envelope : max_payload)-fragment_header;
    for (std::size_t offset = 0; offset < body.size();) {
        const auto count = std::min(maximum,body.size()-offset);
        Bytes fragment;
        fragment.reserve(fragment_header+count);
        append(fragment,message.key.message); put(fragment,body.size(),2); put(fragment,offset,2);
        append(fragment,View(body).subspan(offset,count));
        if (plaintext) send_plaintext_room(link,side,fragment);
        else send_application(link,side,room_message,1,fragment);
        offset += count;
    }
}
std::size_t cost(const RoomMessage& msg) { return sizeof(RoomMessage)+msg.signed_fields.size()+
                                                msg.signature.size()+msg.content.size(); }
void remove_message(RoomBook& book, const std::map<RoomKey,RoomMessage>::iterator& pos) {
    book.bytes -= cost(pos->second);
    book.messages.erase(pos);
    ++book.revision;
}
void prune(RoomBook& book, std::uint64_t now) {
    if (now < book.next_prune) return;
    book.next_prune = now + 1'000'000;
    for (auto it = book.messages.begin(); it != book.messages.end();) {
        auto current = it++;
        if (now-current->second.accepted >= current->second.lifetime * 1'000'000) remove_message(book,current);
    }
    std::erase_if(book.seen,[&](const auto& entry) { return now-entry.second >= dedup_retention; });
    std::erase_if(book.limits,[&](const auto& entry) { return now-entry.second.touched >= residence; });
}
bool permit_origin(RoomBook& book, const RoomKey& key, std::uint64_t now) {
    const auto origin = std::pair{key.service,key.origin};
    auto it = book.limits.find(origin);
    if (it == book.limits.end()) {
        if (book.limits.size() >= origins_limit) return false;
        it = book.limits.emplace(origin,RoomBook::Bucket{now,now,5000}).first;
    }
    auto& bucket = it->second;
    bucket.touched = now;
    const auto refill = (now-bucket.updated) / 6000;
    bucket.tokens = static_cast<unsigned>(std::min<std::uint64_t>(5000,bucket.tokens+refill));
    bucket.updated += refill*6000;
    if (bucket.tokens < 1000) return false;
    bucket.tokens -= 1000;
    return true;
}
void store(pl_service& service, RoomMessage message, pl_peer link_peer, std::uint64_t now) {
    auto& book = service.owner->room_book;
    while (book.messages.size() >= cache_messages || book.bytes+cost(message) > cache_bytes) {
        const auto oldest = std::ranges::min_element(book.messages,{},[](const auto& item) {
            return item.second.accepted;
        });
        remove_message(book,oldest);
    }
    if (book.seen.size() >= seen_limit) {
        const auto oldest = std::ranges::min_element(book.seen,{},[](const auto& item) { return item.second; });
        book.seen.erase(oldest);
    }
    message.accepted = now;
    const auto key = message.key;
    const auto [entry,inserted] = book.messages.emplace(key,std::move(message));
    if (!inserted) return;
    try { book.seen.emplace(key,now); }
    catch (...) { book.messages.erase(entry); throw; }
    book.bytes += cost(entry->second);
    ++book.revision;
    pl_event event{};
    event.type = PL_ROOM_MESSAGE;
    event.room = to_c<pl_uuid>(key.room);
    event.transfer = to_c<pl_uuid>(key.message);
    event.fingerprint = to_c<pl_fingerprint>(key.origin);
    event.peer = link_peer;
    event.bytes = entry->second.content.size();
    emit(service,event);
}
pl_service* eligible(Connection& link, unsigned side, const Id& service, const Id& room) {
    auto& runtime = endpoint(link,side);
    const auto found = runtime.services.find(service);
    if (found == runtime.services.end() || !service_eligible(link,side,service) ||
        !found->second->rooms.contains(room)) return nullptr;
    return found->second.get();
}
bool forward(const pl_service& service, const RoomMessage& m) {
    return !service.blocked.contains(m.key.origin) && m.hops &&
           (m.local || (service.rooms.at(m.key.room) & PL_ROOM_RELAY));
}
bool allows_plaintext(const pl_service& service, const Id& room) {
    const auto found = service.rooms.find(room);
    return found != service.rooms.end() && (found->second & PL_ROOM_ALLOW_PLAINTEXT);
}
bool use_plaintext(const pl_service& service, const Id& room, const RoomSync& sync) {
    return allows_plaintext(service,room) && sync.remote_plaintext.contains({service.id,room});
}
void send_subscription(Connection& link, unsigned side, const RoomScope& scope, bool enabled) {
    std::array<std::uint8_t,33> payload{};
    PacketWriter out(payload);
    out.append(scope.first);
    out.append(scope.second);
    out.put(enabled,1);
    send_application(link,side,room_plaintext_subscription,0,payload);
}
bool poll_subscriptions(Connection& link, unsigned side, RoomSync& sync, const pl_runtime& runtime) {
    const auto revision = runtime.room_book.subscriptions_revision;
    if (sync.subscriptions_revision == revision) return false;
    for (auto it = sync.local_plaintext.begin(); it != sync.local_plaintext.end(); ++it) {
        const auto& [service_id,room] = *it;
        const auto* service = eligible(link,side,service_id,room);
        if (service && allows_plaintext(*service,room)) continue;
        send_subscription(link,side,*it,false);
        std::erase_if(sync.requested,[&](const auto& item) {
            return item.second && item.first.service == service_id && item.first.room == room;
        });
        sync.local_plaintext.erase(it);
        return true;
    }
    for (const auto& [service_id,service] : runtime.services) {
        if (!service_eligible(link,side,service_id)) continue;
        for (const auto& [room,flags] : service->rooms) {
            if ((flags & PL_ROOM_ALLOW_PLAINTEXT) && sync.local_plaintext.emplace(service_id,room).second) {
                send_subscription(link,side,{service_id,room},true);
                return true;
            }
        }
    }
    sync.subscriptions_revision = revision;
    return false;
}
void receive_subscription(Connection& link, unsigned side, RoomSync& sync, View payload) {
    Reader r{payload};
    const RoomScope scope{r.array<16>(),r.array<16>()};
    const auto enabled = r.number(1);
    r.end();
    require(scope.first != Id{} && scope.second != Id{} && enabled <= 1,"invalid room subscription");
    if (!endpoint(link,side).services.contains(scope.first)) return;
    if (!enabled) {
        sync.remote_plaintext.erase(scope);
        return;
    }
    if (sync.remote_plaintext.contains(scope)) return;
    auto it = sync.remote_plaintext.lower_bound({scope.first,{}});
    unsigned count = 0;
    for (; it != sync.remote_plaintext.end() && it->first == scope.first; ++it) ++count;
    require(count < rooms_per_service,"too many plaintext room subscriptions");
    sync.remote_plaintext.insert(scope);
    sync.revision = 0;
}
Bytes page(const Id& service, const Id& room, const std::vector<RoomKey>& items, bool plaintext) {
    Bytes reply;
    append(reply,service);
    append(reply,room);
    put(reply,items.size() | (plaintext ? plaintext_page_bit : 0),1);
    for (const auto& item : items) {
        append(reply,item.origin);
        append(reply,item.message);
    }
    return reply;
}
std::uint64_t unix_time() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}
}
void receive_room_message(Connection& link, unsigned side, View payload, bool plaintext) {
    auto& sync = room_sync(link,side);
    Reader fragment{payload};
    const auto fragment_id = fragment.array<16>();
    const auto total = fragment.number(2), offset = fragment.number(2);
    require(fragment_id != Id{} && total && total <= RoomSync::envelope_cap &&
        offset < total && !fragment.data.empty() && fragment.data.size() <= total-offset,
        "invalid signed room fragment");
    if (!sync.envelope_size) {
        require(offset == 0,"missing room envelope prefix");
        sync.envelope_id = fragment_id; sync.envelope_size = total; sync.envelope_used = 0;
        sync.envelope_started = virtual_time(link); sync.envelope_plaintext = plaintext;
    }
    require(sync.envelope_id == fragment_id && sync.envelope_size == total &&
        sync.envelope_used == offset && sync.envelope_plaintext == plaintext &&
        virtual_time(link)-sync.envelope_started <= 10'000'000,"conflicting room envelope fragment");
    std::copy(fragment.data.begin(),fragment.data.end(),sync.envelope.begin()+offset);
    sync.envelope_used += fragment.data.size();
    if (sync.envelope_used != total) return;
    sync.envelope_size = sync.envelope_used = 0;
    auto msg = parse(View(sync.envelope).first(total),plaintext);
    require(msg.key.message == fragment_id,"room fragment identity mismatch");
    auto* service = eligible(link,side,msg.key.service,msg.key.room);
    if (!service) return;
    const auto pending = sync.requested.find({msg.key,plaintext});
    if (pending == sync.requested.end()) return;
    auto& book = service->owner->room_book;
    const auto now = virtual_time(link);
    prune(book,now);
    const auto time = unix_time();
    if ((plaintext && !use_plaintext(*service,msg.key.room,sync)) ||
        book.seen.contains(msg.key) || book.messages.contains(msg.key) || service->blocked.contains(msg.key.origin) ||
        msg.created > time + 600 || (msg.created <= time && time-msg.created >= msg.lifetime)) {
        sync.requested.erase(pending);
        return;
    }
    if (!verify_signature(msg.signing,signature_input(msg.signed_fields),msg.signature)) return;
    sync.requested.erase(pending);
    if (!permit_origin(book,msg.key,now)) return;
    store(*service,std::move(msg),service_peer(link,side,service->id),now);
}
void receive_room(Connection& link, unsigned side, const Record& record) {
    auto& sync = room_sync(link,side);
    if (record.type == room_message) {
        receive_room_message(link,side,record.payload,false);
        return;
    }
    if (record.type == room_plaintext_subscription) {
        receive_subscription(link,side,sync,record.payload);
        return;
    }
    require(record.type == room_inventory || record.type == room_request,"unsupported room opcode");
    Reader r{record.payload};
    const auto service_id = r.array<16>(), room = r.array<16>();
    const auto header = r.number(1);
    const bool plaintext = header & plaintext_page_bit;
    const auto count = header & ~plaintext_page_bit;
    require(count && count <= page_limit && r.data.size() == count * 48,"bad room page");
    auto* service = eligible(link,side,service_id,room);
    if (!service || (plaintext && !use_plaintext(*service,room,sync))) return;
    auto& book = service->owner->room_book;
    prune(book,virtual_time(link));
    std::vector<RoomKey> requested;
    for (std::uint64_t i = 0; i < count; ++i) {
        RoomKey listed{service_id,room,r.array<32>(),r.array<16>()};
        if (listed.message == Id{} || service->blocked.contains(listed.origin)) continue;
        if (record.type == room_inventory) {
            if (!book.seen.contains(listed) && !book.messages.contains(listed) &&
                sync.requested.size() < 128 && sync.requested.emplace(listed,plaintext).second)
                requested.push_back(listed);
        } else {
            const auto it = book.messages.find(listed);
            if (it == book.messages.end() || it->second.plaintext != plaintext || !forward(*service,it->second))
                continue;
            const auto item = std::pair{listed,plaintext};
            if (sync.pending_messages.size() < 128 &&
                std::ranges::find(sync.pending_messages,item) == sync.pending_messages.end())
                sync.pending_messages.push_back(item);
        }
    }
    if (!requested.empty()) send_application(link,side,room_request,1,page(service_id,room,requested,plaintext));
}
bool poll_room(Connection& link, unsigned side) {
    auto& runtime = endpoint(link,side);
    auto& book = runtime.room_book;
    auto& sync = room_sync(link,side);
    require(!sync.envelope_size || virtual_time(link)-sync.envelope_started <= 10'000'000,
        "incomplete signed room envelope timeout");
    while (!sync.pending_messages.empty()) {
        const auto [key,plaintext] = sync.pending_messages.front();
        sync.pending_messages.erase(sync.pending_messages.begin());
        const auto* service = eligible(link,side,key.service,key.room);
        const auto message = book.messages.find(key);
        if (!service || message == book.messages.end() || !forward(*service,message->second) ||
            (plaintext && !use_plaintext(*service,key.room,sync))) continue;
        send_envelope(link,side,message->second,plaintext);
        return true;
    }
    if (poll_subscriptions(link,side,sync,runtime)) return true;
    prune(book,virtual_time(link));
    if (sync.revision != book.revision) {
        sync.revision = book.revision;
        sync.cursor.reset();
        sync.sent_all = false;
    }
    if (sync.sent_all) return false;
    auto it = sync.cursor ? book.messages.upper_bound(*sync.cursor) : book.messages.begin();
    std::vector<RoomKey> items;
    bool plaintext = false;
    for (; it != book.messages.end(); ++it) {
        const auto& [key,msg] = *it;
        if (!items.empty() && (items.front().service != key.service || items.front().room != key.room ||
                              plaintext != msg.plaintext)) break;
        sync.cursor = key;
        const auto* service = eligible(link,side,key.service,key.room);
        if (!service || !forward(*service,msg) || (msg.plaintext && !use_plaintext(*service,key.room,sync))) continue;
        plaintext = msg.plaintext;
        items.push_back(key);
        if (items.size() == page_limit) break;
    }
    if (it == book.messages.end()) sync.sent_all = true;
    if (items.empty()) return false;
    send_application(link,side,room_inventory,1,page(items.front().service,items.front().room,items,plaintext));
    return true;
}
}

pl_result pl_room_subscribe(pl_service* service, const pl_uuid* room, uint32_t relay) {
    if (relay > 1) return PL_INVALID;
    return pl_room_subscribe_ex(service,room,relay ? PL_ROOM_RELAY : 0);
}
pl_result pl_room_subscribe_ex(pl_service* service, const pl_uuid* room, uint32_t flags) {
    if (!service || !room || (flags & ~(PL_ROOM_RELAY | PL_ROOM_ALLOW_PLAINTEXT))) return PL_INVALID;
    const auto id = pl::from_c<pl::Id>(*room);
    if (id == pl::Id{}) return PL_INVALID;
    return pl::boundary([&] {
        if (service->rooms.size() >= pl::rooms_per_service && !service->rooms.contains(id)) return PL_QUOTA;
        const auto was_plaintext = pl::allows_plaintext(*service,id);
        service->rooms.insert_or_assign(id,flags);
        auto& book = service->owner->room_book;
        if (was_plaintext != pl::allows_plaintext(*service,id)) ++book.subscriptions_revision;
        ++book.revision;
        pl::refresh_rooms(*service->owner);
        return PL_OK;
    });
}
pl_result pl_room_unsubscribe(pl_service* service, const pl_uuid* room) {
    if (!service || !room) return PL_INVALID;
    const auto id = pl::from_c<pl::Id>(*room);
    const auto was_plaintext = pl::allows_plaintext(*service,id);
    if (!service->rooms.erase(id)) return PL_NOT_FOUND;
    auto& book = service->owner->room_book;
    if (was_plaintext) ++book.subscriptions_revision;
    ++book.revision;
    return PL_OK;
}
namespace {
pl_result publish(pl_service* service, const pl_uuid* room, const uint8_t* text,
                  uint32_t length, pl_uuid* id, bool plaintext) {
    if (!service || !room || !text || !length || length > 1024 || !id) return PL_INVALID;
    return pl::boundary([&] {
        const auto scope = pl::from_c<pl::Id>(*room);
        const pl::View bytes(text,length);
        if (!pl::valid_utf8(bytes)) return PL_INVALID;
        auto& runtime = *service->owner;
        if (!service->rooms.contains(scope) || !service->visible || !runtime.running || (!runtime.simulator && !runtime.host_transport))
            return PL_POLICY;
        if (plaintext && !pl::allows_plaintext(*service,scope)) return PL_POLICY;
        auto& book = runtime.room_book;
        const auto now = pl::runtime_time(runtime);
        pl::prune(book,now);
        pl::RoomMessage msg;
        msg.key = {service->id,scope,runtime.identity->fingerprint,{}};
        if (!pl::permit_origin(book,msg.key,now)) return PL_BACKPRESSURE;
        pl::random_bytes(msg.key.message);
        msg.signing = runtime.identity->public_key;
        msg.created = pl::unix_time();
        msg.lifetime = pl::lifetime_seconds;
        msg.content.assign(bytes.begin(),bytes.end());
        msg.hops = pl::hop_limit;
        msg.local = true;
        msg.plaintext = plaintext;
        msg.signed_fields = pl::immutable_fields(msg);
        msg.signature = runtime.identity->sign(pl::signature_input(msg.signed_fields));
        *id = pl::to_c<pl_uuid>(msg.key.message);
        pl::store(*service,std::move(msg),0,now);
        return PL_OK;
    });
}
}
pl_result pl_room_publish(pl_service* service, const pl_uuid* room, const uint8_t* text,
                          uint32_t length, pl_uuid* id) {
    return publish(service,room,text,length,id,false);
}
pl_result pl_room_publish_plaintext(pl_service* service, const pl_uuid* room, const uint8_t* text,
                                    uint32_t length, pl_uuid* id) {
    return publish(service,room,text,length,id,true);
}
pl_result pl_room_list(pl_service* service, const pl_uuid* room, pl_room_message* buffer,
                        uint32_t capacity, uint32_t* count) {
    if (!service || !room || !count || (capacity && !buffer)) return PL_INVALID;
    const auto id = pl::from_c<pl::Id>(*room);
    if (!service->rooms.contains(id)) return PL_POLICY;
    *count = 0;
    auto& book = service->owner->room_book;
    const auto now = pl::runtime_time(*service->owner);
    pl::prune(book,now);
    for (auto it = book.messages.lower_bound({service->id,id,{},{}});
         it != book.messages.end() && it->first.service == service->id && it->first.room == id; ++it) {
        const auto& [key,msg] = *it;
        if (service->blocked.contains(key.origin)) continue;
        if (*count < capacity) {
            auto& out = buffer[*count];
            out = {};
            out.size = sizeof(out);
            out.abi_version = PL_ABI_VERSION;
            out.content_length = static_cast<uint32_t>(msg.content.size());
            out.originated_here = msg.local;
            out.id = pl::to_c<pl_uuid>(key.message);
            out.origin = pl::to_c<pl_fingerprint>(key.origin);
            out.created_time = msg.created;
            std::copy(msg.content.begin(),msg.content.end(),std::begin(out.content));
        }
        ++*count;
    }
    return PL_OK;
}
