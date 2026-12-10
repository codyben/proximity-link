#include "simulator.hpp"
#include "voice.hpp"
#include "wire_queue.hpp"
#include <pl/transport.h>
#include <atomic>

namespace pl {
namespace {
constexpr std::uint64_t handshake_timeout = 10'000'000;
constexpr std::uint64_t reconnect_delay = 1'000'000;
std::atomic<std::uint64_t> next_peer{1};

Registry registry(const pl_runtime& runtime) {
    Registry result;
    for (const auto& [id, service] : runtime.services)
        if (service->visible) result.emplace(id, service->major);
    return result;
}
bool discoverable(const pl_runtime& runtime) {
    return runtime.running && std::ranges::any_of(runtime.services, [](const auto& item) {
        return item.second->visible;
    });
}

class SimLane final : public Link {
    pl_simulator& sim_;
    const std::size_t max_;
    std::array<std::uint8_t,512> in_flight_{};
    std::size_t used_{};
    std::uint64_t at_{};
public:
    unsigned fault{};
    std::uint64_t remaining{};
    SimLane(pl_simulator& sim, std::size_t max) : sim_(sim), max_(max) {}
    std::size_t max_value() const override { return max_; }
    bool pending() const { return used_ != 0; }
    std::uint64_t next() const { return at_; }
    std::size_t write(View ordered_bytes) override {
        if (used_) return 0;
        auto count = std::min(max_, ordered_bytes.size());
        if (fault && remaining < count) {
            if (fault == PL_SIM_DISCONNECT) {
                if (!remaining) {
                    fault = 0;
                    throw ProtocolError("simulated link interruption");
                }
                count = static_cast<std::size_t>(remaining);
            }
        }
        std::copy_n(ordered_bytes.begin(), count, in_flight_.begin());
        if (fault == PL_SIM_CORRUPT && remaining < count) {
            in_flight_[static_cast<std::size_t>(remaining)] ^= 0x80;
            fault = 0;
        }
        if (fault) remaining -= count;
        used_ = count;
        const auto speed = sim_.config.bytes_per_second;
        at_ = sim_.now + std::uint64_t(sim_.config.latency_ms) * 1000 +
              (speed ? (count * 1'000'000ull + speed - 1) / speed : 0);
        ++sim_.stats.slices;
        sim_.stats.wire_bytes += count;
        return count;
    }
    View ready(std::uint64_t time_us) const override {
        return time_us >= at_ ? View(in_flight_.data(), used_) : View{};
    }
    void consumed() override { used_ = 0; }
};

struct Endpoint {
    pl_runtime& runtime;
    SecureChannel security;
    Framer framer;
    WireQueue outgoing;
    std::uint64_t last_byte{}, seen_room_revision{};
    bool identity_sent{}, identity_received{}, hello_received{}, peers_announced{}, compression{};
    Hello remote;
    std::map<Id,pl_peer> tokens;
    Endpoint(pl_runtime& node, bool initiator) : runtime(node), security(*node.identity, initiator) {}
    void send(unsigned opcode, unsigned stream, View payload) {
        require(payload.size() <= max_payload,"record exceeds capacity");
        const auto size = wire_prefix + record_header + payload.size() + secure_overhead;
        const auto slot = outgoing.reserve(size);
        security.seal(slot,opcode,stream,payload);
        outgoing.publish(size);
    }
};
}

struct Connection {
    pl_simulator* simulator{};
    std::optional<Endpoint> sides[2];
    std::optional<SimLane> lanes[2];
    RoomSync room_state[2];
    VoiceState voice[2];
    const std::uint64_t created, generation;
    const bool initiates;
    unsigned max_tx[2]{}, max_rx[2]{};
    unsigned last_peek{};
    Connection(pl_simulator& s, pl_runtime& a, pl_runtime& b, bool first_initiates)
        : simulator(&s), created(s.now), generation(s.stats.links_opened + 1), initiates(first_initiates) {
        sides[0].emplace(a,first_initiates);
        sides[1].emplace(b,!first_initiates);
        lanes[0].emplace(s,s.config.forward_slice);
        lanes[1].emplace(s,s.config.reverse_slice);
        max_tx[0] = max_rx[1] = s.config.forward_slice;
        max_tx[1] = max_rx[0] = s.config.reverse_slice;
    }
    Connection(pl_runtime& runtime, const pl_link_config& config, std::uint64_t key)
        : created(runtime.native_time), generation(key), initiates(config.initiator != 0) {
        sides[0].emplace(runtime,initiates);
        max_tx[0] = config.max_transmit;
        max_rx[0] = config.max_receive;
    }
    Endpoint& end(unsigned index) { return *sides[index]; }
    const Endpoint& end(unsigned index) const { return *sides[index]; }
    unsigned count() const { return sides[1] ? 2 : 1; }
    std::uint64_t now() const { return simulator ? simulator->now : end(0).runtime.native_time; }
    ~Connection() {
        for (unsigned index = 0; index < count(); ++index) {
            close_voice(*this,index);
            const auto& side = end(index);
            for (const auto& [id, token] : side.tokens) {
                auto entry = side.runtime.services.find(id);
                if (entry == side.runtime.services.end()) continue;
                pl_event event{};
                event.type = PL_PEER_DOWN;
                event.peer = token;
                event.fingerprint = to_c<pl_fingerprint>(side.security.remote_id);
                emit(*entry->second, event);
            }
        }
    }
    void exchange(unsigned index, MutableView body, bool plaintext_room) {
        auto& side = end(index);
        if (plaintext_room) {
            require(side.hello_received && hello_sent[index], "plaintext room before HELLO");
            receive_room_message(*this,index,body,true);
            return;
        }
        const auto plaintext = side.security.receive(body);
        if (plaintext.empty()) return;
        const auto message = decode_record(plaintext);
        if (!side.identity_received) {
            require(message.type == identity, "IDENTITY required");
            side.security.verify_identity(message.payload);
            require(side.security.remote_id != side.runtime.identity->fingerprint, "self link");
            side.identity_received = true;
        } else if (!side.hello_received) {
            require(message.type == hello, "HELLO required");
            side.remote = decode_hello(message.payload);
            side.hello_received = true;
        } else if (message.type == ping) {
            require(message.payload.size() == 8, "invalid PING");
            side.send(pong, 0, message.payload);
        } else if (message.type == pong) {
            require(message.payload.size() == 8, "invalid PONG");
        } else if (message.type == error) {
            require(message.payload.size() == 2, "invalid ERROR");
        } else if (message.type == room_plaintext_subscription) {
            receive_room(*this,index,message);
        } else if (message.type == transfer_compression) {
            require(message.payload.empty(),"invalid compression capability");
            side.compression = true;
        } else if (message.type >= call_offer && message.type <= call_stats) {
            receive_voice(*this,index,message);
        } else if (message.type >= room_message && message.type <= cancel) {
            receive_application(*this, index, message);
        } else {
            require(message.flags == 1 && message.type != identity && message.type != hello,
                    "unexpected opcode");
        }
    }
    void refresh_side(unsigned index) {
        auto& side = end(index);
        if (!side.hello_received) return;
        for (const auto& [id, service] : side.runtime.services) {
            auto existing = side.tokens.find(id);
            const bool eligible = service_eligible(*this, index, id);
            if (eligible == (existing != side.tokens.end())) continue;
            pl_event event{};
            event.fingerprint = to_c<pl_fingerprint>(side.security.remote_id);
            if (eligible) {
                event.type = PL_PEER_UP;
                event.peer = next_peer.fetch_add(1, std::memory_order_relaxed);
                side.tokens.emplace(id, event.peer);
            } else {
                event.type = PL_PEER_DOWN;
                event.peer = existing->second;
                side.tokens.erase(existing);
            }
            emit(*service, event);
        }
    }
    bool receive_bytes(unsigned index, View bytes) {
        auto& side = end(index);
        side.last_byte = now();
        bool delivered = false;
        side.framer.feed(bytes, [&](MutableView body, bool plaintext_room) {
            exchange(index,body,plaintext_room);
            delivered = true;
        });
        return delivered;
    }
    bool advance_protocol(unsigned i) {
        auto& side = end(i);
        bool progress = false;
        require(side.hello_received || now() - created <= handshake_timeout,"session negotiation timeout");
        require(!side.framer.partial() || now() - side.last_byte <= handshake_timeout,"incomplete record timeout");
        // Drain every bounded TLS handshake fragment before writing application
        // records, including the client's final flight after TLS becomes ready.
        for (unsigned fragment = 0; fragment < 8; ++fragment) {
            const auto wire = side.security.advance();
            if (wire.empty()) break;
            side.outgoing.push(wire);
            progress = true;
        }
        if (side.security.ready() && !side.identity_sent) {
            side.send(identity, 0, side.security.identity_confirmation());
            side.identity_sent = true;
            progress = true;
        }
        if (side.identity_received && !hello_sent[i]) {
            Hello local;
            local.services = registry(side.runtime);
            local.roles = static_cast<std::uint8_t>(side.runtime.roles);
            local.peers = PL_MAX_DIRECT_PEERS;
            local.write_limit = static_cast<std::uint16_t>(max_tx[i]);
            local.notify_limit = static_cast<std::uint16_t>(max_rx[i]);
#ifdef PL_WITH_VOICE
            local.audio_codecs = 1;
#endif
            side.send(hello, 0, encode_hello(local));
            side.send(transfer_compression,0,{});
            hello_sent[i] = true;
            progress = true;
        }
        return progress;
    }
    View pending(unsigned i) const { return end(i).outgoing.pending(); }
    void consume(unsigned i, std::size_t accepted) { end(i).outgoing.consume(accepted); }
    bool tick(bool force_poll = true) {
        const auto clock = now();
        const bool time_changed = clock != last_tick;
        last_tick = clock;
        bool poll = force_poll || time_changed || application_pending;
        bool progress = false;
        for (unsigned i = 0; i < count(); ++i) {
            auto& side = end(i);
            if (simulator) {
                const auto bytes = lanes[1-i]->ready(clock);
                if (!bytes.empty()) {
                    poll |= receive_bytes(i,bytes);
                    lanes[1-i]->consumed();
                    progress = true;
                }
            }
            const auto room_revision = side.runtime.room_book.revision;
            poll |= room_revision != side.seen_room_revision;
            side.seen_room_revision = room_revision;
            if (time_changed || !side.hello_received || !hello_sent[i]) {
                const bool advanced = advance_protocol(i);
                poll |= advanced;
                progress |= advanced;
            }
            if (simulator) {
                const auto bytes = side.outgoing.pending();
                if (!bytes.empty()) {
                    const auto accepted = lanes[i]->write(bytes);
                    consume(i,accepted);
                    if (accepted != 0) {
                        poll |= side.outgoing.empty();
                        progress = true;
                    }
                }
            }
        }
        // Partial slices at the same virtual time cannot change application
        // readiness. The first turn of a public advance picks up host work.
        if (!poll) return progress;
        bool ready = true;
        for (unsigned i = 0; i < count(); ++i) {
            auto& side = end(i);
            if (side.hello_received && !side.peers_announced) {
                refresh_side(i);
                side.peers_announced = true;
            }
            ready &= side.hello_received && hello_sent[i];
        }
        application_pending = ready && poll_application(*this);
        return progress || application_pending;
    }
    std::uint64_t last_tick{};
    bool application_pending{};
    bool hello_sent[2]{};
};

void emit(pl_service& service, pl_event event) {
    event.size = sizeof(event);
    event.abi_version = PL_ABI_VERSION;
    if (service.events.full()) {
        service.overflow = true;
        return;
    }
    service.events.next_slot() = event;
    service.events.push_back();
}
pl_peer_info peer_info(pl_peer token, const Fingerprint& id, bool verified) {
    return {token, to_c<pl_fingerprint>(id), verified ? 1u : 0u};
}
bool service_eligible(Connection& link, unsigned side, const Id& id) {
    const auto& node = link.end(side);
    const auto local = node.runtime.services.find(id);
    const auto remote = node.remote.services.find(id);
    return node.hello_received && local != node.runtime.services.end() && local->second->visible &&
           remote != node.remote.services.end() && local->second->major == remote->second &&
           !local->second->blocked.contains(node.security.remote_id);
}
pl_runtime& endpoint(Connection& link, unsigned side) { return link.end(side).runtime; }
const Fingerprint& remote_fingerprint(Connection& link, unsigned side) {
    return link.end(side).security.remote_id;
}
Fingerprint parent_binding(Connection& link,unsigned side) { return link.end(side).security.channel_binding(); }
bool native_connection(const Connection& link) { return !link.simulator; }
bool connection_initiator(const Connection& link,unsigned side) { return side == 0 ? link.initiates : !link.initiates; }
template<class F>
void for_each_link(pl_runtime& node, F callback) {
    if (node.simulator) {
        for (auto& [key,link] : node.simulator->links) {
            if (key.first == node.node) callback(*link,0u);
            if (key.second == node.node) callback(*link,1u);
        }
    } else {
        for (auto& [key,link] : node.native_links) callback(*link,0u);
    }
}
VoiceState& voice_state(Connection& link, unsigned side) { return link.voice[side]; }
bool peer_supports_voice(const Connection& link, unsigned side) {
    return link.end(side).remote.audio_codecs == 1;
}
bool modeled_voice_path(const Connection& link) {
    if (!link.simulator) return false;
    const auto latency = static_cast<std::uint64_t>(link.simulator->config.latency_ms) * 1000;
    const auto bandwidth = link.simulator->config.bytes_per_second;
    std::uint64_t aggregate = 0;
    for (unsigned side = 0; side < 2; ++side) {
        const auto slices = (88 + link.max_tx[side]-1) / link.max_tx[side];
        const auto elapsed = latency*slices + (bandwidth ? (88'000'000ull+bandwidth-1)/bandwidth : 0);
        if (elapsed > 20'000) return false;
        aggregate += elapsed ? 704'000'000ull / elapsed : 120'000;
    }
    return aggregate >= 120'000;
}
bool voice_busy(Connection& connection, unsigned side) {
    bool busy = false;
    for_each_link(connection.end(side).runtime,[&](Connection& link,unsigned index) {
        const auto phase = voice_state(link,index).phase;
        if (&link != &connection && phase && phase != PL_CALL_ENDED) busy = true;
    });
    return busy;
}
void refresh(pl_runtime& node) {
    for_each_link(node,[](Connection& link,unsigned side) { link.refresh_side(side); });
}
void refresh_rooms(pl_runtime& node) {
    for_each_link(node,[](Connection& link,unsigned) {
        for (auto& state : link.room_state) state.revision = 0;
    });
}
void disconnect_links(pl_runtime& node) {
    if (node.simulator) node.simulator->close_links(node);
    node.native_links.clear();
}
std::uint64_t runtime_time(const pl_runtime& node) {
    return node.simulator ? node.simulator->now : node.native_time;
}
unsigned side_count(const Connection& link) { return link.count(); }
bool has_remote(const pl_service& service, pl_peer token, Connection*& link, unsigned& side) {
    if (!token) return false;
    link = nullptr;
    for_each_link(*service.owner,[&](Connection& candidate,unsigned index) {
        const auto& tokens = candidate.end(index).tokens;
        const auto iter = tokens.find(service.id);
        if (iter != tokens.end() && iter->second == token && service_eligible(candidate,index,service.id)) {
            link = &candidate;
            side = index;
        }
    });
    return link != nullptr;
}
void send_application(Connection& connection, unsigned side, unsigned opcode, unsigned stream, View view) {
    connection.end(side).send(opcode, stream, view);
}
void send_plaintext_room(Connection& connection, unsigned side, View body) {
    require(!body.empty() && body.size() <= max_room_envelope,"invalid plaintext room size");
    auto& queue = connection.end(side).outgoing;
    const auto size = wire_prefix + body.size();
    PacketWriter frame(queue.reserve(size));
    frame.put(plaintext_room_bit | body.size(),wire_prefix);
    frame.append(body);
    queue.publish(size);
}
std::uint64_t connection_generation(const Connection& link) { return link.generation; }
std::uint64_t virtual_time(const Connection& link) { return link.now(); }
pl_peer service_peer(const Connection& link, unsigned side, const Id& id) {
    const auto& tokens = link.end(side).tokens;
    const auto it = tokens.find(id);
    return it == tokens.end() ? 0 : it->second;
}
RoomSync& room_sync(Connection& link, unsigned side) { return link.room_state[side]; }
bool can_send(const Connection& link, unsigned side) { return link.end(side).outgoing.empty(); }
bool peer_supports_compression(Connection& link, unsigned side) { return link.end(side).compression; }
}

namespace {
using NodePair = std::pair<std::uint64_t,std::uint64_t>;
NodePair pair_of(std::uint64_t a, std::uint64_t b) { return {std::min(a,b), std::max(a,b)}; }
bool includes(NodePair pair, std::uint64_t node) { return pair.first == node || pair.second == node; }
bool valid_pair(pl_simulator* sim, pl_runtime* a, pl_runtime* b) {
    return sim && a && b && a != b && a->simulator == sim && b->simulator == sim;
}
}

pl_runtime::pl_runtime() = default;
pl_runtime::~pl_runtime() = default;
pl_simulator::pl_simulator() = default;
pl_simulator::~pl_simulator() = default;
void pl_simulator::remove(pl_runtime& node) {
    close_links(node);
    std::erase_if(unreachable, [&](auto pair) { return includes(pair, node.node); });
    std::erase_if(retry_after, [&](const auto& pair) { return includes(pair.first, node.node); });
    nodes.erase(node.node);
}
void pl_simulator::close_links(pl_runtime& node) {
    std::erase_if(links, [&](const auto& pair) { return includes(pair.first, node.node); });
}
void pl_simulator::advance(std::uint64_t microseconds) {
    clock += microseconds;
    for (auto first = nodes.begin(); first != nodes.end(); ++first) {
        if (!pl::discoverable(*first->second)) continue;
        auto second = std::next(first);
        for (; second != nodes.end(); ++second) {
            const NodePair key{first->first, second->first};
            if (!pl::discoverable(*second->second) || unreachable.contains(key) || links.contains(key))
                continue;
            const auto after = retry_after.find(key);
            if (after != retry_after.end() && now < after->second) continue;
            const auto degree = [&](std::uint64_t node) {
                return std::ranges::count_if(links, [&](const auto& link) { return includes(link.first, node); });
            };
            if (degree(key.first) >= PL_MAX_DIRECT_PEERS || degree(key.second) >= PL_MAX_DIRECT_PEERS) continue;
            const bool first_can_initiate = (first->second->roles & PL_SIM_CENTRAL) &&
                                            (second->second->roles & PL_SIM_PERIPHERAL);
            const bool second_can_initiate = (second->second->roles & PL_SIM_CENTRAL) &&
                                             (first->second->roles & PL_SIM_PERIPHERAL);
            if (!first_can_initiate && !second_can_initiate) continue;
            const bool first_initiates = first_can_initiate && (!second_can_initiate ||
                first->second->identity->fingerprint < second->second->identity->fingerprint);
            try {
                links.emplace(key, std::make_unique<pl::Connection>(*this, *first->second, *second->second,
                                                                   first_initiates));
                ++stats.links_opened;
            } catch (const pl::ProtocolError&) {
                retry_after[key] = now + pl::reconnect_delay;
                ++stats.links_failed;
            }
        }
    }
    for (unsigned budget = 0; budget < 65536; ++budget) {
        auto next = clock;
        bool progress = false;
        for (auto link = links.begin(); link != links.end();) {
            try {
                progress |= link->second->tick(budget == 0);
                for (const auto& lane : link->second->lanes)
                    if (lane->pending()) next = std::min(next, lane->next());
                ++link;
            } catch (const pl::ProtocolError&) {
                retry_after[link->first] = now + pl::reconnect_delay;
                link = links.erase(link);
                ++stats.links_failed;
            } catch (...) {
                links.erase(link);
                ++stats.links_failed;
                throw;
            }
        }
        if (!progress && now == clock) break;
        if (!progress) now = next;
    }
}
pl_result pl_sim_create(const pl_sim_config* config, pl_simulator** output) {
    if (!output) return PL_INVALID;
    *output = nullptr;
    if (!config || config->size < sizeof(*config) || config->abi_version != PL_ABI_VERSION ||
        !config->forward_slice || config->forward_slice > 512 || !config->reverse_slice ||
        config->reverse_slice > 512 || config->latency_ms > 10000)
        return PL_INVALID;
    return pl::boundary([&] {
        auto sim = std::make_unique<pl_simulator>();
        sim->config = *config;
        sim->stats.size = sizeof(pl_sim_stats);
        sim->stats.abi_version = PL_ABI_VERSION;
        *output = sim.release();
        return PL_OK;
    });
}
pl_result pl_sim_destroy(pl_simulator* sim) {
    if (!sim) return PL_INVALID;
    if (!sim->nodes.empty()) return PL_CONFLICT;
    delete sim;
    return PL_OK;
}
pl_result pl_sim_advance(pl_simulator* sim, uint32_t milliseconds) {
    if (!sim) return PL_INVALID;
    return pl::boundary([&] {
        sim->advance(std::uint64_t(milliseconds) * 1000);
        return PL_OK;
    });
}
pl_result pl_sim_get_stats(pl_simulator* sim, pl_sim_stats* out) {
    if (!sim || !out || out->size < sizeof(*out) || out->abi_version != PL_ABI_VERSION)
        return PL_INVALID;
    *out = sim->stats;
    return PL_OK;
}
pl_result pl_sim_set_reachable(pl_simulator* sim, pl_runtime* a, pl_runtime* b, uint32_t value) {
    if (!valid_pair(sim,a,b) || value > 1) return PL_INVALID;
    return pl::boundary([&] {
        const auto key = pair_of(a->node,b->node);
        if (value) sim->unreachable.erase(key);
        else {
            sim->unreachable.insert(key);
            sim->links.erase(key);
        }
        return PL_OK;
    });
}
pl_result pl_sim_set_storage_limit(pl_runtime* runtime, uint32_t pages) {
    if (!runtime || !runtime->simulator || !pages) return PL_INVALID;
    return pl::boundary([&] { runtime->store->restrict_pages(pages); return PL_OK; });
}
pl_result pl_sim_set_roles(pl_runtime* runtime, uint32_t roles) {
    if (!runtime || !runtime->simulator || roles > 3) return PL_INVALID;
    if (runtime->roles == roles) return PL_OK;
    runtime->roles = roles;
    runtime->simulator->close_links(*runtime);
    return PL_OK;
}
pl_result pl_sim_send_record(pl_service* service, pl_peer peer, uint32_t opcode, uint32_t stream,
                             const uint8_t* payload, uint32_t length) {
    if (!service || !service->owner->simulator || (length && !payload) || length > pl::max_payload ||
        opcode < pl::room_message || opcode > pl::call_stats || stream > 3) return PL_INVALID;
    pl::Connection* link{};
    unsigned side{};
    if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
    return pl::boundary([&] {
        pl::send_application(*link,side,opcode,stream,{payload,length});
        return PL_OK;
    });
}
pl_result pl_sim_inject(pl_simulator* sim, pl_runtime* a, pl_runtime* b, uint32_t fault, uint64_t bytes) {
    if (!valid_pair(sim,a,b) || (fault != PL_SIM_CORRUPT && fault != PL_SIM_DISCONNECT)) return PL_INVALID;
    const auto key = pair_of(a->node,b->node);
    const auto entry = sim->links.find(key);
    if (entry == sim->links.end()) return PL_DISCONNECTED;
    auto& lane = *entry->second->lanes[a->node == key.first ? 0 : 1];
    lane.fault = fault;
    lane.remaining = bytes;
    return PL_OK;
}
pl_result pl_list_peers(pl_service* service, pl_peer_info* buffer, uint32_t capacity, uint32_t* count) {
    if (!service || !count || (capacity && !buffer)) return PL_INVALID;
    *count = 0;
    pl::for_each_link(*service->owner,[&](pl::Connection& link,unsigned index) {
        const auto& side = link.end(index);
        const auto token = side.tokens.find(service->id);
        if (token == side.tokens.end()) return;
        if (*count < capacity) {
            const auto& fingerprint = side.security.remote_id;
            buffer[*count] = pl::peer_info(token->second,fingerprint,service->verified.contains(fingerprint));
        }
        ++*count;
    });
    return PL_OK;
}
pl_result pl_poll_events(pl_service* service, pl_event* event) {
    if (!service || !event || event->size < sizeof(*event) || event->abi_version != PL_ABI_VERSION)
        return PL_INVALID;
    if (service->overflow) {
        *event = {};
        event->size = sizeof(pl_event);
        event->abi_version = PL_ABI_VERSION;
        event->type = PL_EVENTS_OVERFLOW;
        service->overflow = false;
        service->events.clear();
        return PL_OK;
    }
    if (service->events.empty()) return PL_EMPTY;
    *event = service->events.front();
    service->events.pop_front();
    return PL_OK;
}
namespace {
pl_result set_peer_policy(pl_service& service, const pl::Fingerprint& id, bool verified, bool blocked) {
    return pl::boundary([&] {
        using PolicySet = std::set<pl::Fingerprint>;
        PolicySet verify_node, block_node;
        if (verified && !service.verified.contains(id)) {
            if (service.verified.size() >= 256) return PL_QUOTA;
            verify_node.insert(id);
        }
        if (blocked && !service.blocked.contains(id)) {
            if (service.blocked.size() >= 256) return PL_QUOTA;
            block_node.insert(id);
        }
        service.owner->store->persist_policy(service.id,id,verified,blocked);
        if (verified) service.verified.merge(verify_node);
        else service.verified.erase(id);
        if (blocked) service.blocked.merge(block_node);
        else service.blocked.erase(id);
        ++service.owner->room_book.revision;
        ++service.owner->room_book.subscriptions_revision;
        pl::refresh(*service.owner);
        return PL_OK;
    });
}
}
pl_result pl_verify_peer(pl_service* service, pl_peer peer, const pl_fingerprint* fingerprint) {
    if (!service || !fingerprint) return PL_INVALID;
    pl::Connection* link{};
    unsigned side{};
    if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
    const auto id = pl::from_c<pl::Fingerprint>(*fingerprint);
    if (pl::remote_fingerprint(*link,side) != id) return PL_INTEGRITY;
    return set_peer_policy(*service,id,true,service->blocked.contains(id));
}
pl_result pl_block_peer(pl_service* service, const pl_fingerprint* fingerprint, uint32_t blocked) {
    if (!service || !fingerprint || blocked > 1) return PL_INVALID;
    const auto id = pl::from_c<pl::Fingerprint>(*fingerprint);
    return set_peer_policy(*service,id,service->verified.contains(id),blocked != 0);
}
pl_result pl_forget_peer(pl_service* service, const pl_fingerprint* fingerprint) {
    if (!service || !fingerprint) return PL_INVALID;
    return set_peer_policy(*service,pl::from_c<pl::Fingerprint>(*fingerprint),false,false);
}

namespace {
template<class Action>
pl_result native_call(pl_runtime* runtime, pl_link id, Action action) {
    if (!runtime || !runtime->host_transport || !id) return PL_INVALID;
    return pl::boundary([&]() -> pl_result {
        auto entry = runtime->native_links.find(id);
        if (entry == runtime->native_links.end()) return PL_DISCONNECTED;
        try { return action(*entry->second); }
        catch (const pl::ProtocolError&) {
            runtime->native_links.erase(entry);
            return PL_INTEGRITY;
        } catch (...) {
            runtime->native_links.erase(entry);
            throw;
        }
    });
}
void close_duplicates(pl_runtime& runtime) {
    std::map<pl::Fingerprint,std::uint64_t> winners;
    std::vector<pl_link> dropped;
    for (auto& [id,link] : runtime.native_links) {
        if (!link->end(0).identity_received) continue;
        const auto& remote = link->end(0).security.remote_id;
        const auto [entry,added] = winners.emplace(remote,id);
        if (added) continue;
        auto& prior = *runtime.native_links.at(entry->second);
        const bool preferred = runtime.identity->fingerprint < remote;
        if (link->initiates == preferred && prior.initiates != preferred) {
            dropped.push_back(entry->second);
            entry->second = id;
        } else dropped.push_back(id);
    }
    for (const auto id : dropped) runtime.native_links.erase(id);
}
}
pl_result pl_use_host_transport(pl_runtime* runtime) {
    if (!runtime || runtime->simulator || runtime->running) return PL_INVALID;
    runtime->host_transport = true;
    return PL_OK;
}
pl_result pl_transport_attach(pl_runtime* runtime, const pl_link_config* cfg, pl_link* output) {
    if (!runtime || !runtime->host_transport || !cfg || cfg->size < sizeof(*cfg) ||
        cfg->abi_version != PL_ABI_VERSION || cfg->initiator > 1 || !cfg->max_transmit ||
        !cfg->max_receive || cfg->max_transmit > 512 || cfg->max_receive > 512 || !output)
        return PL_INVALID;
    *output = 0;
    if (!pl::discoverable(*runtime)) return PL_POLICY;
    if (runtime->native_links.size() >= PL_MAX_DIRECT_PEERS) return PL_QUOTA;
    return pl::boundary([&] {
        const auto key = runtime->next_link++;
        runtime->native_links.emplace(key,std::make_unique<pl::Connection>(*runtime,*cfg,key));
        *output = key;
        return PL_OK;
    });
}
pl_result pl_transport_feed(pl_runtime* runtime, pl_link id, const uint8_t* bytes, uint32_t length) {
    if (!bytes || !length) return PL_INVALID;
    return native_call(runtime,id,[&](pl::Connection& link) {
        if (length > link.max_rx[0]) return PL_INVALID;
        link.receive_bytes(0,{bytes,length});
        link.advance_protocol(0);
        return PL_OK;
    });
}
pl_result pl_transport_set_limits(pl_runtime* runtime,pl_link id,uint32_t tx,uint32_t rx) {
    if(!tx || !rx || tx>512 || rx>512)return PL_INVALID;
    return native_call(runtime,id,[&](pl::Connection& link) {
        if(link.last_peek)return PL_BACKPRESSURE;
        link.max_tx[0]=tx;link.max_rx[0]=rx;return PL_OK;
    });
}
pl_result pl_transport_peer(pl_runtime* runtime, pl_link id, pl_service* service, pl_peer_info* output) {
    if (!runtime || !service || !output || service->owner != runtime) return PL_INVALID;
    *output = {};
    return native_call(runtime,id,[&](pl::Connection& link) -> pl_result {
        const auto& side = link.end(0);
        const auto token = side.tokens.find(service->id);
        if (!side.identity_received || token == side.tokens.end() ||
            !pl::service_eligible(link,0,service->id)) return PL_EMPTY;
        *output = pl::peer_info(token->second,side.security.remote_id,
                               service->verified.contains(side.security.remote_id));
        return PL_OK;
    });
}
pl_result pl_transport_peek(pl_runtime* runtime, pl_link id, uint8_t* buffer, uint32_t capacity,
                             uint32_t* length) {
    if (!buffer || !capacity || !length) return PL_INVALID;
    *length = 0;
    return native_call(runtime,id,[&](pl::Connection& link) {
        link.tick();
        const auto bytes = link.pending(0);
        if (bytes.empty()) return PL_EMPTY;
        const auto size = std::min<std::size_t>({bytes.size(),capacity,link.max_tx[0]});
        std::copy_n(bytes.begin(),size,buffer);
        *length = static_cast<uint32_t>(size);
        link.last_peek = *length;
        return PL_OK;
    });
}
pl_result pl_transport_commit(pl_runtime* runtime, pl_link id, uint32_t length) {
    if (!length) return PL_INVALID;
    return native_call(runtime,id,[&](pl::Connection& link) {
        if (length > link.last_peek) return PL_INVALID;
        link.consume(0,length);
        link.last_peek = 0;
        return PL_OK;
    });
}
pl_result pl_transport_detach(pl_runtime* runtime, pl_link id) {
    if (!runtime || !runtime->host_transport || !id) return PL_INVALID;
    return runtime->native_links.erase(id) ? PL_OK : PL_DISCONNECTED;
}
pl_result pl_transport_step(pl_runtime* runtime, uint32_t elapsed_ms) {
    if (!runtime || !runtime->host_transport) return PL_INVALID;
    return pl::boundary([&] {
        runtime->native_time += std::uint64_t(elapsed_ms)*1000;
        close_duplicates(*runtime);
        for (auto it = runtime->native_links.begin(); it != runtime->native_links.end();) {
            try { it->second->tick(); ++it; }
            catch (const pl::ProtocolError&) { it = runtime->native_links.erase(it); }
            catch (...) { runtime->native_links.erase(it); throw; }
        }
        return PL_OK;
    });
}
