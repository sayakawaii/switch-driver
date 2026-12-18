#pragma once

#include <set>
#include <string>

#include "core/model.h"
#include "hw/Capabilities.h"

namespace sd::features::dropmon {

enum class DropClass {
    ForwardingException,  // e.g. FIB miss
    BufferFull,
    PolicyDrop,           // e.g. ACL deny
};

const char* toString(DropClass c);

// CONFIG_DB SD_DROP_MONITOR|global.
struct Intent {
    bool enabled = false;
    std::set<DropClass> classes;
    bool includeInnerHeaders = true;  // report inner and outer headers for tunnels
};

// Adds a single DropMonitor object using the chip's method (Mirror-on-Drop or
// SAI TAM). Nothing is added on chips without drop monitoring.
void resolve(const Intent& intent, const hw::Capabilities& caps, core::SwitchState& out);

// Drop records go to the exporter process (see exporters/DropSource.h), which
// reports them to the collector (IPv4 or IPv6) from the management port.

}  // namespace sd::features::dropmon
