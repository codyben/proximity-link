#pragma once
#include "runtime.hpp"
#include <pl/simulator.h>
#include <deque>
#include <set>

namespace pl {
class Link {
public:
    virtual ~Link() = default;
    virtual std::size_t max_value() const = 0;
    virtual std::size_t write(View ordered_bytes) = 0;
    virtual View ready(std::uint64_t time_us) const = 0;
    virtual void consumed() = 0;
};
struct Connection;
void emit(pl_service&, pl_event);
void refresh(pl_runtime&);
void disconnect_links(pl_runtime&);
std::uint64_t runtime_time(const pl_runtime&);
unsigned side_count(const Connection&);
void refresh_rooms(pl_runtime&);
pl_peer_info peer_info(pl_peer token, const Fingerprint&, bool verified);
bool has_remote(const pl_service&, pl_peer, Connection*&, unsigned& side);
void send_application(Connection&, unsigned side, unsigned opcode, unsigned stream, View);
void send_plaintext_room(Connection&, unsigned side, View);
void receive_room(Connection&, unsigned side, const Record&);
void receive_room_message(Connection&, unsigned side, View, bool plaintext);
void receive_application(Connection&, unsigned receiver, const Record&);
bool poll_application(Connection&);
std::uint64_t connection_generation(const Connection&);
std::uint64_t virtual_time(const Connection&);
pl_peer service_peer(const Connection&, unsigned, const Id&);
bool can_send(const Connection&, unsigned);
RoomSync& room_sync(Connection&, unsigned);
pl_runtime& endpoint(Connection&, unsigned side);
const Fingerprint& remote_fingerprint(Connection&, unsigned side);
Fingerprint parent_binding(Connection&, unsigned side);
bool native_connection(const Connection&);
bool connection_initiator(const Connection&, unsigned side);
bool service_eligible(Connection&, unsigned side, const Id&);
bool peer_supports_compression(Connection&, unsigned side);
}

struct pl_simulator {
    pl_sim_config config{};
    pl_sim_stats stats{};
    std::uint64_t now{}, clock{}, next_node{1};
    std::map<std::uint64_t,pl_runtime*> nodes;
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::unique_ptr<pl::Connection>> links;
    std::set<std::pair<std::uint64_t,std::uint64_t>> unreachable;
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t> retry_after;
    pl_simulator();
    ~pl_simulator();
    void remove(pl_runtime&);
    void close_links(pl_runtime&);
    void advance(std::uint64_t microseconds);
};
