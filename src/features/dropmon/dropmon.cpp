#include "features/dropmon/dropmon.h"

#include "common/log.h"

namespace sd::features::dropmon {

using namespace sd::core;

const char* toString(DropClass c) {
    switch (c) {
        case DropClass::ForwardingException: return "forwarding_exception";
        case DropClass::BufferFull: return "buffer_full";
        case DropClass::PolicyDrop: return "policy_drop";
    }
    return "?";
}

void resolve(const Intent& intent, const hw::Capabilities& caps, SwitchState& out) {
    if (!intent.enabled) return;
    if (caps.dropMonitor == hw::DropMonitorMethod::None) {
        SD_WARN("drop monitoring not supported on %s", caps.chip.c_str());
        return;
    }
    DropMonitor dm;
    dm.method = hw::toString(caps.dropMonitor);
    for (auto c : intent.classes) dm.classes.push_back(toString(c));
    dm.innerHeaders = intent.includeInnerHeaders;
    out.put("global", dm);
}

}  // namespace sd::features::dropmon
