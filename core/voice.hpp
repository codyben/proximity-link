#pragma once
#include "simulator.hpp"
#include "voice_state.hpp"

namespace pl {
VoiceState& voice_state(Connection&, unsigned);
bool peer_supports_voice(const Connection&, unsigned);
bool modeled_voice_path(const Connection&);
bool voice_busy(Connection&, unsigned);
bool pause_bulk(Connection&, unsigned);
bool pump_voice(Connection&, unsigned);
void receive_voice(Connection&, unsigned, const Record&);
void close_voice(Connection&, unsigned) noexcept;
}
