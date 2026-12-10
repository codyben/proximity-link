#pragma once
#include "simulator.hpp"

namespace pl {
constexpr unsigned credit = 4096;
constexpr unsigned record_stream(unsigned kind) { return kind == text ? 1 : 2; }
bool terminal(unsigned state);
bool authorized(const pl_service&, const Manifest&);
bool poll_room(Connection&, unsigned);
pl_result storage_failure(const StoreError&);
}
