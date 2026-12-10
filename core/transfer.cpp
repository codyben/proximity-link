#include "transfer.hpp"
#include "voice.hpp"
#include <sqlite3.h>
#include <cstring>
#include <fstream>

namespace pl {
namespace {
constexpr std::uint64_t global_quota = 256ull * 1024 * 1024;
constexpr std::size_t max_transfers = 4096;
constexpr unsigned max_active_inbound = 8, max_inbound_from_peer = 2;
constexpr std::uint64_t timeout = 30'000'000;
enum Action { fresh, waiting_offer, sending, waiting_ack, waiting_complete, parked };

pl_service* owner(pl_runtime& runtime, const Id& id) {
    const auto it = runtime.services.find(id);
    return it == runtime.services.end() ? nullptr : it->second.get();
}
void send(Connection& link, unsigned side, unsigned opcode, const Manifest& m, View body) {
    send_application(link,side,opcode,record_stream(m.kind),body);
}
void reason(Connection& link, unsigned side, unsigned stream, unsigned opcode, const Id& id, pl_result result) {
    std::array<std::uint8_t,16+2> body;
    PacketWriter writer(body);
    writer.append(id);
    writer.put(result,2);
    send_application(link,side,opcode,stream,body);
}
std::uint64_t progress_bytes(const Transfer& t) {
    const auto& m = t.manifest;
    return m.encoded_size ? t.committed * m.total / m.encoded_size : t.committed;
}
void notify(Connection* link, unsigned side, pl_service& service, const TransferKey& key,
            const Transfer& t, unsigned kind) {
    pl_event e{};
    e.type = kind;
    e.fingerprint = to_c<pl_fingerprint>(key.peer);
    e.transfer = to_c<pl_uuid>(key.id);
    e.inbound = key.inbound;
    if (link) e.peer = service_peer(*link,side,service.id);
    e.bytes = progress_bytes(t);
    e.total = t.manifest.total;
    e.result = static_cast<pl_result>(t.result);
    emit(service,e);
}
void send_ack(Connection& link, unsigned side, const Transfer& t) {
    std::array<std::uint8_t,16+8+1+TransferRanges::capacity*16+4> body;
    PacketWriter writer(body);
    writer.append(t.manifest.id);
    writer.put(t.committed,8);
    writer.put(t.received.size(),1);
    for (const auto& [start,end] : t.received) {
        writer.put(start,8);
        writer.put(end,8);
    }
    writer.put(credit,4);
    send(link,side,ack,t.manifest,View(body).first(body.size()-writer.remaining()));
}
void respond(Connection& link, unsigned side, const Transfer& t, bool include_accept) {
    if (t.state == PL_VERIFIED) {
        std::array<std::uint8_t,16+32> body;
        PacketWriter writer(body);
        writer.append(t.manifest.id);
        writer.append(t.manifest.digest);
        send(link,side,complete,t.manifest,body);
    } else if (t.state == PL_TRANSFERRING) {
        if (include_accept) {
            std::array<std::uint8_t,16+2+4> body;
            PacketWriter writer(body);
            writer.append(t.manifest.id);
            writer.put(t.chunk,2);
            writer.put(credit,4);
            send(link,side,accept,t.manifest,body);
        }
        send_ack(link,side,t);
    } else if (terminal(t.state)) {
        reason(link,side,record_stream(t.manifest.kind),reject,t.manifest.id,static_cast<pl_result>(t.result));
    }
}
pl_result reserve(const pl_service& service, const TransferKey& key, std::uint64_t size) {
    service.owner->store->prune();
    const auto& rows = service.owner->store->transfers;
    if (rows.size() >= max_transfers) return PL_QUOTA;
    std::uint64_t global = 0, scoped = 0, peer_total = 0;
    unsigned incoming = 0, from_peer = 0;
    for (const auto& [k,t] : rows) {
        if (t.state == PL_FAILED || t.state == PL_TRANSFER_CANCELLED ||
            (t.state == PL_VERIFIED && !t.retained)) continue;
        global += t.manifest.total;
        if (t.manifest.service == service.id) scoped += t.manifest.total;
        if (k.inbound && k.peer == key.peer) peer_total += t.manifest.total;
        if (k.inbound && !terminal(t.state)) {
            ++incoming;
            if (k.peer == key.peer) ++from_peer;
        }
    }
    if (global + size > global_quota || scoped + size > service.quota) return PL_QUOTA;
    if (key.inbound && (peer_total + size > default_quota || incoming >= max_active_inbound ||
                        from_peer >= max_inbound_from_peer)) return PL_QUOTA;
    return PL_OK;
}
Transfer& insert(Store& store, const TransferKey& key, Transfer t, bool allocate, View initial) {
    auto [entry, added] = store.transfers.emplace(key,std::move(t));
    require(added,"duplicate transfer key");
    try { store.insert(key,entry->second,allocate,initial); }
    catch (...) { store.transfers.erase(entry); throw; }
    return entry->second;
}
bool is_aligned(const Transfer& t, std::uint64_t offset) {
    const auto size = t.manifest.wire_size();
    return offset <= size && (offset == size || (t.chunk && offset % t.chunk == 0));
}
void receive_offer(Connection& link, unsigned side, const Record& record) {
    auto m = decode_manifest(record.payload);
    require(record.stream == record_stream(m.kind),"wrong offer stream");
    auto& runtime = endpoint(link,side);
    auto& store = *runtime.store;
    const TransferKey key{remote_fingerprint(link,side),m.id,true};
    if (m.encoded_size && !peer_supports_compression(link,side)) {
        reason(link,side,record.stream,reject,m.id,PL_UNSUPPORTED);
        return;
    }
    auto* local = owner(runtime,m.service);
    if (!local || !service_eligible(link,side,m.service) || !authorized(*local,m)) {
        reason(link,side,record.stream,reject,m.id,PL_POLICY);
        return;
    }
    auto existing = store.transfers.find(key);
    if (existing != store.transfers.end()) {
        if (encode_manifest(existing->second.manifest) != encode_manifest(m)) {
            reason(link,side,record.stream,reject,m.id,PL_CONFLICT);
            return;
        }
        existing->second.reply = false;
        respond(link,side,existing->second,true);
        return;
    }
    if (const auto result = reserve(*local,key,m.total); result != PL_OK) {
        reason(link,side,record.stream,reject,m.id,result);
        return;
    }
    const bool auto_accept = m.kind == text && (local->receive_flags & PL_AUTO_TEXT);
    Transfer incoming;
    incoming.manifest = std::move(m);
    incoming.state = auto_accept ? PL_TRANSFERRING : PL_WAITING_CONSENT;
    incoming.chunk = auto_accept ? incoming.manifest.preferred_chunk : 0;
    try {
        auto& t = insert(store,key,std::move(incoming),auto_accept,{});
        if (auto_accept) respond(link,side,t,true);
        else notify(&link,side,*local,key,t,PL_OBJECT_OFFERED);
    } catch (const StoreError& e) {
        reason(link,side,record.stream,reject,key.id,storage_failure(e));
    }
}
void receive_data(Connection& link, unsigned side, Store& store, Transfer& t, Reader& reader) {
    const auto offset = reader.number(8);
    const auto count = reader.number(2);
    const auto content = reader.take(static_cast<std::size_t>(count));
    reader.end();
    require(t.chunk && is_aligned(t,offset) && count && count == std::min<std::uint64_t>(t.chunk,t.manifest.wire_size()-offset),
            "invalid DATA range");
    if (t.state == PL_VERIFIED && !t.retained) { respond(link,side,t,false); return; }
    if (t.state != PL_TRANSFERRING && t.state != PL_VERIFIED) return;
    const auto end = offset + count;
    const auto after = t.received.upper_bound(offset);
    const auto previous = after == t.received.begin() ? t.received.end() : std::prev(after);
    const bool duplicate = offset < t.committed || (previous != t.received.end() && previous->second > offset);
    if (duplicate) {
        std::array<std::uint8_t,2048> original{};
        auto span = std::span(original).first(static_cast<std::size_t>(count));
        store.read(t,offset,span);
        if (!std::ranges::equal(span,content)) {
            if (t.state != PL_VERIFIED) store.update(t,PL_FAILED,t.chunk,t.committed,PL_INTEGRITY,true);
            reason(link,side,record_stream(t.manifest.kind),reject,t.manifest.id,PL_INTEGRITY);
            return;
        }
        if (t.state == PL_VERIFIED) respond(link,side,t,false);
        else send_ack(link,side,t);
        return;
    }
    if (offset == t.committed && (t.received.empty() || t.received.begin()->first != end)) {
        store.write(t,offset,content,end,false);
        send_ack(link,side,t);
        return;
    }
    auto ranges = t.received;
    auto prefix = t.committed;
    if (offset == prefix) {
        prefix = end;
        if (const auto next = ranges.find(prefix); next != ranges.end()) {
            prefix = next->second;
            ranges.erase(next);
        }
    } else {
        auto start = offset;
        auto last = end;
        if (previous != t.received.end() && previous->second == start) {
            start = previous->first;
            ranges.erase(ranges.find(start));
        }
        if (const auto next = ranges.find(last); next != ranges.end()) {
            last = next->second;
            ranges.erase(next);
        }
        ranges.insert(start,last);
    }
    const bool ranges_changed = ranges != t.received;
    std::swap(t.received,ranges);
    try { store.write(t,offset,content,prefix,ranges_changed); }
    catch (...) { std::swap(t.received,ranges); throw; }
    send_ack(link,side,t);
}
void receive_ack(Transfer& t, Store& store, Reader& reader) {
    const auto prefix = reader.number(8);
    const auto count = reader.number(1);
    require(t.chunk && is_aligned(t,prefix) && count <= TransferRanges::capacity,"invalid ACK prefix or count");
    std::optional<TransferRanges> ranges;
    if (count) ranges.emplace();
    auto last = prefix;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto start = reader.number(8), end = reader.number(8);
        require(start > last && end > start && is_aligned(t,start) && is_aligned(t,end),"invalid ACK range");
        ranges->insert(start,end);
        last = end;
    }
    const auto window = reader.number(4);
    reader.end();
    require(window <= 32768,"invalid ACK credit");
    if (t.state != PL_TRANSFERRING || prefix < t.committed) return;
    if (prefix != t.committed) {
        store.acknowledge(t,prefix);
        t.attempts = 0;
    }
    if (ranges) t.received = *ranges;
    else t.received.clear();
    t.cursor = prefix;
    t.action = window >= std::min<std::uint64_t>(t.chunk,t.manifest.wire_size()-prefix) ? sending : waiting_ack;
}
void finish_receive(Connection& link, unsigned side, Store& store, Transfer& t, const TransferKey& key,
                    pl_service& service) {
    if (t.state == PL_TRANSFERRING && t.committed == t.manifest.wire_size()) {
        Utf8Validator utf8;
        bool valid = false;
        try {
            const auto digest = store.digest(t,t.manifest.kind == text ? &utf8 : nullptr);
            valid = digest == t.manifest.digest && utf8.complete();
        } catch (const ProtocolError&) {
            if (!t.manifest.encoded_size) throw;
        }
        store.update(t,valid ? PL_VERIFIED : PL_FAILED,t.chunk,t.committed,
                     valid ? PL_OK : PL_INTEGRITY,!valid);
        notify(&link,side,service,key,t,PL_TRANSFER_DONE);
    }
    respond(link,side,t,false);
}
bool advance_send(Connection& link, unsigned side, const TransferKey& key, Transfer& t,
                  pl_service& service, Store& store) {
    if (!authorized(service,t.manifest)) return false;
    const auto generation = connection_generation(link);
    const auto now = virtual_time(link);
    if (t.generation != generation) {
        t.generation = generation;
        t.action = fresh;
        t.cursor = t.committed;
        t.attempts = 0;
    }
    const auto& m = t.manifest;
    if (t.state == PL_TRANSFER_CANCELLED && t.action == fresh) {
        reason(link,side,record_stream(m.kind),cancel,m.id,PL_CANCELLED);
        t.action = parked;
        return true;
    }
    if (terminal(t.state) || t.state == PL_PAUSED) return false;
    if (m.encoded_size && !peer_supports_compression(link,side)) return false;
    if (t.action != fresh && t.action != sending && now - t.waiting_since >= timeout) {
        if (t.attempts >= 3) {
            store.update(t,PL_PAUSED,t.chunk,t.committed,PL_TIMEOUT);
            notify(&link,side,service,key,t,PL_TRANSFER_PROGRESS);
            return false;
        }
        ++t.attempts;
        if (t.chunk) {
            send(link,side,resume,m,m.id);
            t.waiting_since = now;
            t.action = waiting_ack;
        } else {
            send(link,side,offer,m,encode_manifest(m));
            t.waiting_since = now;
        }
        return true;
    }
    if (t.action == fresh) {
        if (t.chunk) {
            send(link,side,resume,m,m.id);
            t.action = waiting_ack;
        } else {
            send(link,side,offer,m,encode_manifest(m));
            t.action = waiting_offer;
        }
        t.waiting_since = now;
        return true;
    }
    if (t.action != sending) return false;
    if (const auto range = t.received.find(t.cursor); range != t.received.end()) t.cursor = range->second;
    if (t.cursor == m.wire_size()) {
        send(link,side,finish,m,m.id);
        t.action = waiting_complete;
    } else {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(t.chunk,m.wire_size()-t.cursor));
        std::array<std::uint8_t,16+8+2+2048> body;
        PacketWriter writer(body);
        writer.append(m.id);
        writer.put(t.cursor,8);
        writer.put(count,2);
        store.read(t,t.cursor,writer.take(count));
        send(link,side,data,m,View(body).first(body.size()-writer.remaining()));
        t.cursor += count;
        t.action = waiting_ack;
    }
    t.waiting_since = now;
    return true;
}
void status(const TransferKey& key, const Transfer& t, pl_transfer_info& out) {
    out = {};
    out.size = sizeof(out); out.abi_version = PL_ABI_VERSION;
    out.inbound = key.inbound; out.state = t.state; out.kind = t.manifest.kind;
    out.result = static_cast<pl_result>(t.result);
    out.bytes = progress_bytes(t); out.total = t.manifest.total;
    out.peer = to_c<pl_fingerprint>(key.peer); out.id = to_c<pl_uuid>(key.id);
    std::copy(t.manifest.digest.begin(),t.manifest.digest.end(),out.sha256);
    t.manifest.mime.copy(out.content_type,t.manifest.mime.size());
    t.manifest.name.copy(out.display_name,t.manifest.name.size());
    t.manifest.schema.copy(out.schema,t.manifest.schema.size());
    out.schema_version = t.manifest.schema_version;
}
Transfer* find(pl_service& service,const TransferKey& key) {
    auto& rows = service.owner->store->transfers;
    const auto it = rows.find(key);
    return it != rows.end() && it->second.manifest.service == service.id ? &it->second : nullptr;
}
TransferKey transfer_key(const pl_fingerprint& peer, const pl_uuid& id, bool inbound) {
    return {from_c<Fingerprint>(peer),from_c<Id>(id),inbound};
}
template<class Fn> pl_result storage_boundary(Fn fn) {
    return boundary([&]() -> pl_result {
        try { return fn(); }
        catch (const StoreError& e) { return storage_failure(e); }
        catch (const ProtocolError&) { return PL_INVALID; }
    });
}
}
bool terminal(unsigned state) { return state >= PL_VERIFIED && state <= PL_TRANSFER_CANCELLED; }
bool authorized(const pl_service& service, const Manifest& m) {
    if (m.kind == voice_clip) return false;
    if (m.schema.empty()) return m.kind != application_binary;
    const auto schema = service.schemas.find(m.schema);
    return schema != service.schemas.end() && schema->second == m.schema_version;
}
pl_result storage_failure(const StoreError& e) { return e.sqlite_code == SQLITE_FULL ? PL_QUOTA : PL_IO; }

void receive_application(Connection& link, unsigned side, const Record& record) {
    if (record.type == offer) {
        receive_offer(link,side,record);
        return;
    }
    if (record.type < accept || record.type > cancel) {
        receive_room(link,side,record);
        return;
    }
    Reader r{record.payload};
    const auto id = r.array<16>();
    const bool inbound = record.type == data || record.type == resume || record.type == finish ||
                         record.type == cancel;
    auto& runtime = endpoint(link,side);
    auto& store = *runtime.store;
    const TransferKey key{remote_fingerprint(link,side),id,inbound};
    const auto existing = store.transfers.find(key);
    if (existing == store.transfers.end()) return;
    auto& t = existing->second;
    auto* service = owner(runtime,t.manifest.service);
    if (!service || !service_eligible(link,side,t.manifest.service) ||
        !authorized(*service,t.manifest)) return;
    require(record.stream == record_stream(t.manifest.kind),"wrong transfer stream");
    if (!inbound && terminal(t.state)) return;
    try {
        switch (record.type) {
        case accept: {
            const auto chunk = r.number(2), window = r.number(4);
            r.end();
            require(chunk && chunk <= t.manifest.preferred_chunk && (!t.chunk || chunk == t.chunk) &&
                    window <= 32768,"invalid ACCEPT");
            const auto state = t.state == PL_PAUSED ? PL_PAUSED : PL_TRANSFERRING;
            store.update(t,state,static_cast<unsigned>(chunk),t.committed);
            t.action = waiting_ack;
            t.waiting_since = virtual_time(link);
            break;
        }
        case reject: {
            const auto result = r.number(2);
            r.end();
            require(result && result <= PL_NO_COMMON_SERVICE,"invalid rejection");
            store.update(t,PL_FAILED,t.chunk,t.committed,static_cast<unsigned>(result),true);
            notify(&link,side,*service,key,t,PL_TRANSFER_DONE);
            break;
        }
        case data: receive_data(link,side,store,t,r); break;
        case ack: {
            const auto previous = t.committed;
            receive_ack(t,store,r);
            if (t.committed != previous &&
                (t.committed == t.manifest.wire_size() || t.committed / 32768 != previous / 32768))
                notify(&link,side,*service,key,t,PL_TRANSFER_PROGRESS);
            break;
        }
        case resume:
            r.end();
            respond(link,side,t,false);
            break;
        case finish:
            r.end();
            finish_receive(link,side,store,t,key,*service);
            break;
        case complete: {
            const auto digest = r.array<32>();
            r.end();
            require(t.chunk && t.committed == t.manifest.wire_size() && digest == t.manifest.digest,
                    "unexpected COMPLETE or digest mismatch");
            store.update(t,PL_VERIFIED,t.chunk,t.manifest.wire_size(),PL_OK,true);
            notify(&link,side,*service,key,t,PL_TRANSFER_DONE);
            break;
        }
        case cancel:
            require(r.number(2) == PL_CANCELLED,"invalid cancellation");
            r.end();
            if (!terminal(t.state)) {
                store.update(t,PL_TRANSFER_CANCELLED,t.chunk,t.committed,PL_CANCELLED,true);
                notify(&link,side,*service,key,t,PL_TRANSFER_DONE);
            }
            break;
        }
    } catch (const StoreError& e) {
        if (!inbound) throw;
        reason(link,side,record.stream,reject,id,storage_failure(e));
        store.update(t,PL_FAILED,t.chunk,t.committed,storage_failure(e),true);
        notify(&link,side,*service,key,t,PL_TRANSFER_DONE);
    }
}
bool poll_application(Connection& link) {
    bool sent = false;
    for (unsigned side = 0; side < side_count(link); ++side) {
        if (!can_send(link,side)) continue;
        if (pump_voice(link,side)) {
            sent = true;
            continue;
        }
        const bool defer_bulk = pause_bulk(link,side);
        if (!defer_bulk && poll_room(link,side)) {
            sent = true;
            continue;
        }
        auto& runtime = endpoint(link,side);
        auto& store = *runtime.store;
        const auto& peer = remote_fingerprint(link,side);
        for (auto it = store.transfers.lower_bound({peer,{},false});
             it != store.transfers.end() && it->first.peer == peer; ++it) {
            auto& [key,t] = *it;
            if ((key.inbound && !t.reply) || (!key.inbound && (t.state == PL_VERIFIED || t.state == PL_FAILED)))
                continue;
            auto* service = owner(runtime,t.manifest.service);
            if (!service || !service_eligible(link,side,t.manifest.service)) continue;
            if (key.inbound) {
                if (authorized(*service,t.manifest)) respond(link,side,t,true);
                t.reply = false;
                sent = true;
                break;
            }
            if (defer_bulk && t.manifest.kind != text && t.state != PL_TRANSFER_CANCELLED) continue;
            if (advance_send(link,side,key,t,*service,store)) {
                sent = true;
                break;
            }
        }
    }
    return sent;
}
namespace {
template<class Stage>
pl_result queue_outbound(pl_service& service, Connection& link, unsigned side, Manifest m,
                         pl_uuid& id, Stage&& stage) {
    m.service = service.id;
    random_bytes(m.id);
    if (!authorized(service,m)) return PL_POLICY;
    (void)encode_manifest(m);
    const TransferKey key{remote_fingerprint(link,side),m.id,false};
    const auto replacement = reserve(service,key,m.total);
    if (replacement != PL_OK) return replacement;
    Transfer row;
    row.manifest = std::move(m);
    row.state = PL_QUEUED;
    auto& store = *service.owner->store;
    auto [it,added] = store.transfers.emplace(key,std::move(row));
    if (!added) return PL_CONFLICT;
    pl_result result;
    try { result = stage(store,key,it->second); }
    catch (...) { store.transfers.erase(it); throw; }
    if (result != PL_OK) {
        store.transfers.erase(it);
        return result;
    }
    id = to_c<pl_uuid>(key.id);
    return PL_OK;
}
pl_result read_memory(void* context, uint8_t* buffer, uint32_t capacity, uint32_t* read) {
    auto& bytes = *static_cast<View*>(context);
    const auto count = std::min<std::size_t>(bytes.size(),capacity);
    if (count) std::memcpy(buffer,bytes.data(),count);
    bytes = bytes.subspan(count);
    *read = static_cast<uint32_t>(count);
    return PL_OK;
}
pl_result read_file(void* context, uint8_t* buffer, uint32_t capacity, uint32_t* read) {
    auto& input = *static_cast<std::ifstream*>(context);
    input.read(reinterpret_cast<char*>(buffer),capacity);
    *read = static_cast<uint32_t>(input.gcount());
    return input.bad() || (input.fail() && !input.eof()) ? PL_IO : PL_OK;
}
pl_result queue_transfer(pl_service& service, pl_peer peer, Manifest m, View content, pl_uuid& id,
                         bool try_compression = false) {
    Connection* link{};
    unsigned side{};
    if (!has_remote(service,peer,link,side)) return PL_DISCONNECTED;
    m.total = content.size();
    const auto compress = try_compression && peer_supports_compression(*link,side);
    return queue_outbound(service,*link,side,std::move(m),id,
                          [&](Store& store, const TransferKey& key, Transfer& t) {
        if (compress) return store.snapshot(key,t,read_memory,&content,true);
        t.manifest.digest = sha256(content);
        store.insert(key,t,false,content);
        return static_cast<pl_result>(PL_OK);
    });
}
}
}

pl_result pl_send_text(pl_service* service, pl_peer peer, const uint8_t* text, uint64_t length, pl_uuid* id) {
    if (!service || !id || (length && !text) || length > 64 * 1024) return PL_INVALID;
    return pl::storage_boundary([&] {
        const pl::View bytes(text,static_cast<std::size_t>(length));
        if (!pl::valid_utf8(bytes)) return static_cast<pl_result>(PL_INVALID);
        pl::Manifest m;
        m.kind = pl::text;
        m.mime = "text/plain";
        return pl::queue_transfer(*service,peer,std::move(m),bytes,*id);
    });
}
pl_result pl_get_transfer(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id,
                          uint32_t inbound, pl_transfer_info* info) {
    if (!service || !peer || !id || inbound > 1 || !info ||
        info->size < sizeof(*info) || info->abi_version != PL_ABI_VERSION) return PL_INVALID;
    const auto key = pl::transfer_key(*peer,*id,inbound != 0);
    const auto* t = pl::find(*service,key);
    if (!t) return PL_NOT_FOUND;
    pl::status(key,*t,*info);
    return PL_OK;
}
pl_result pl_list_transfers(pl_service* service, pl_transfer_info* buffer, uint32_t capacity,
                            uint32_t* count) {
    if (!service || !count || (capacity && !buffer)) return PL_INVALID;
    *count = 0;
    for (const auto& [key,t] : service->owner->store->transfers) {
        if (t.manifest.service != service->id) continue;
        if (*count < capacity) pl::status(key,t,buffer[*count]);
        ++*count;
    }
    return PL_OK;
}
pl_result pl_read_received(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id,
                           uint64_t offset, uint8_t* buffer, uint32_t capacity, uint32_t* count) {
    if (!service || !peer || !id || !count || (capacity && !buffer)) return PL_INVALID;
    *count = 0;
    return pl::storage_boundary([&] {
        const auto* t = pl::find(*service,pl::transfer_key(*peer,*id,true));
        if (!t) return PL_NOT_FOUND;
        if (t->state != PL_VERIFIED) return PL_POLICY;
        if (!t->retained) return PL_NOT_FOUND;
        if (offset > t->manifest.total) return PL_INVALID;
        const auto length = static_cast<std::uint32_t>(std::min<std::uint64_t>(t->manifest.total-offset,capacity));
        service->owner->store->read_original(*t,offset,{buffer,length});
        *count = length;
        return PL_OK;
    });
}
pl_result pl_accept_object(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id, uint32_t accepted) {
    if (!service || !peer || !id || accepted > 1) return PL_INVALID;
    return pl::storage_boundary([&]() -> pl_result {
        const auto key = pl::transfer_key(*peer,*id,true);
        auto* t = pl::find(*service,key);
        if (!t) return PL_NOT_FOUND;
        if (!service->visible || service->blocked.contains(key.peer) || !pl::authorized(*service,t->manifest))
            return PL_POLICY;
        if (t->state != PL_WAITING_CONSENT) return PL_CONFLICT;
        auto& store = *service->owner->store;
        if (accepted) {
            try { store.accept(*t,t->manifest.preferred_chunk); }
            catch (const pl::StoreError& e) {
                const auto result = pl::storage_failure(e);
                store.update(*t,PL_FAILED,0,0,result,true);
                pl::notify(nullptr,0,*service,key,*t,PL_TRANSFER_DONE);
                t->reply = true;
                return result;
            }
        } else {
            store.update(*t,PL_FAILED,0,0,PL_POLICY,true);
            pl::notify(nullptr,0,*service,key,*t,PL_TRANSFER_DONE);
        }
        t->reply = true;
        return PL_OK;
    });
}

namespace {
std::string bounded_string(const char* input, std::size_t cap) {
    std::string result;
    if (!input) return result;
    for (; *input; ++input) {
        pl::require(result.size() < cap,"string exceeds limit");
        result.push_back(*input);
    }
    return result;
}
pl::Manifest object_manifest(const pl_object_config& config) {
    pl::Manifest m;
    m.kind = config.kind;
    m.mime = config.content_type ? bounded_string(config.content_type,128) : "application/octet-stream";
    m.name = bounded_string(config.display_name,255);
    m.schema = bounded_string(config.schema,128);
    m.schema_version = config.schema_version;
    return m;
}
bool object_config(const pl_object_config* cfg) {
    return cfg && cfg->size >= sizeof(*cfg) && cfg->abi_version == PL_ABI_VERSION &&
           (cfg->kind == PL_KIND_FILE || cfg->kind == PL_KIND_APPLICATION);
}
pl_result transition(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id, unsigned state) {
    if (!service || !peer || !id) return PL_INVALID;
    return pl::storage_boundary([&] {
        const auto key = pl::transfer_key(*peer,*id,false);
        auto* t = pl::find(*service,key);
        if (!t) return static_cast<pl_result>(PL_NOT_FOUND);
        if (pl::terminal(t->state)) return static_cast<pl_result>(PL_CONFLICT);
        if (state == PL_QUEUED && (!service->visible || service->blocked.contains(key.peer) ||
                                   !pl::authorized(*service,t->manifest)))
            return static_cast<pl_result>(PL_POLICY);
        if (state == PL_QUEUED && t->state != PL_PAUSED) return static_cast<pl_result>(PL_CONFLICT);
        if (state == PL_QUEUED && t->chunk) state = PL_TRANSFERRING;
        service->owner->store->update(*t,state,t->chunk,t->committed,
                 state == PL_TRANSFER_CANCELLED ? PL_CANCELLED : PL_OK,state == PL_TRANSFER_CANCELLED);
        t->generation = 0;
        if (state == PL_TRANSFER_CANCELLED) pl::notify(nullptr,0,*service,key,*t,PL_TRANSFER_DONE);
        return static_cast<pl_result>(PL_OK);
    });
}
}
pl_result pl_send_object(pl_service* service, pl_peer peer, const pl_object_config* cfg,
                          const uint8_t* bytes, uint64_t length, pl_uuid* id) {
    return pl_send_object_ex(service,peer,cfg,bytes,length,0,id);
}
pl_result pl_send_object_ex(pl_service* service, pl_peer peer, const pl_object_config* cfg,
                            const uint8_t* bytes, uint64_t length, uint32_t flags, pl_uuid* id) {
    if (!service || !id || !object_config(cfg) || (length && !bytes) || length > pl::max_object ||
        (flags & ~PL_COMPRESS_IF_SMALLER))
        return PL_INVALID;
    return pl::storage_boundary([&] {
        return pl::queue_transfer(*service,peer,object_manifest(*cfg),
                                  {bytes,static_cast<std::size_t>(length)},*id,flags != 0);
    });
}
pl_result pl_send_file(pl_service* service, pl_peer peer, const pl_object_config* cfg,
                        const char* utf8_path, pl_uuid* id) {
    return pl_send_file_ex(service,peer,cfg,utf8_path,0,id);
}
pl_result pl_send_file_ex(pl_service* service, pl_peer peer, const pl_object_config* cfg,
                          const char* utf8_path, uint32_t flags, pl_uuid* id) {
    if (!service || !id || !object_config(cfg) || cfg->kind != PL_KIND_FILE || !utf8_path || !*utf8_path ||
        (flags & ~PL_COMPRESS_IF_SMALLER))
        return PL_INVALID;
    return pl::storage_boundary([&]() -> pl_result {
        pl::Connection* link{};
        unsigned side{};
        if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
        const std::filesystem::path source(reinterpret_cast<const char8_t*>(utf8_path));
        if (!std::filesystem::is_regular_file(source)) return PL_IO;
        auto m = object_manifest(*cfg);
        m.total = std::filesystem::file_size(source);
        if (m.total > pl::max_object) return PL_QUOTA;
        const auto compress = flags && pl::peer_supports_compression(*link,side);
        return pl::queue_outbound(*service,*link,side,std::move(m),*id,
                                  [&](pl::Store& store, const pl::TransferKey& key, pl::Transfer& t) {
            std::ifstream input(source,std::ios::binary);
            if (!input) return static_cast<pl_result>(PL_IO);
            return store.snapshot(key,t,pl::read_file,&input,compress);
        });
    });
}
pl_result pl_send_stream(pl_service* service, pl_peer peer, const pl_object_config* cfg, uint64_t length,
                          pl_stream_read_fn source, void* context, uint32_t flags, pl_uuid* id) {
    if (!service || !id || !object_config(cfg) || !source || length > pl::max_object ||
        (flags & ~PL_COMPRESS_IF_SMALLER))
        return PL_INVALID;
    return pl::storage_boundary([&]() -> pl_result {
        pl::Connection* link{};
        unsigned side{};
        if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
        auto m = object_manifest(*cfg);
        m.total = length;
        const auto compress = flags && pl::peer_supports_compression(*link,side);
        return pl::queue_outbound(*service,*link,side,std::move(m),*id,
                                  [&](pl::Store& store, const pl::TransferKey& key, pl::Transfer& t) {
            return store.snapshot(key,t,source,context,compress);
        });
    });
}
pl_result pl_pause_transfer(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id) {
    return transition(service,peer,id,PL_PAUSED);
}
pl_result pl_resume_transfer(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id) {
    return transition(service,peer,id,PL_QUEUED);
}
pl_result pl_cancel_transfer(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id) {
    return transition(service,peer,id,PL_TRANSFER_CANCELLED);
}
pl_result pl_discard_received(pl_service* service, const pl_fingerprint* peer, const pl_uuid* id) {
    if (!service || !peer || !id) return PL_INVALID;
    return pl::storage_boundary([&] {
        auto* t = pl::find(*service,pl::transfer_key(*peer,*id,true));
        if (!t) return PL_NOT_FOUND;
        if (t->state != PL_VERIFIED) return PL_POLICY;
        service->owner->store->update(*t,t->state,t->chunk,t->committed,PL_OK,true);
        return PL_OK;
    });
}
