#include "features/copp/copp.h"

#include "common/log.h"

namespace sd::features::copp {

using namespace sd::core;

void resolve(const Intent& intent, const hw::Capabilities& caps, SwitchState& out) {
    uint32_t policers = 0;
    for (const auto& [name, g] : intent.groups) {
        if (g.queue >= caps.cpuQueues) {
            SD_WARN("copp group %s: cpu queue %u not available (chip has %u)", name.c_str(), g.queue, caps.cpuQueues);
            continue;
        }
        std::string policer;
        if (g.hasPolicer) {
            if (policers >= caps.maxPolicers) {
                SD_WARN("copp group %s: policer limit %u reached", name.c_str(), caps.maxPolicers);
                continue;
            }
            ++policers;
            out.put(name, Policer{g.meterType, g.mode, g.cir, g.cbs, g.pir, g.pbs, g.redAction});
            policer = name;
        }
        out.put(name, TrapGroup{g.queue, policer});
        for (const auto& id : g.trapIds) {
            if (const auto* prev = out.find(ObjectType::Trap, id)) {
                SD_WARN("trap %s in groups %s and %s, keeping %s", id.c_str(), std::get<Trap>(*prev).group.c_str(),
                        name.c_str(), name.c_str());
            }
            out.put(id, Trap{name, g.action, g.priority});
        }
    }
    // orchagent's copporch traps TTL errors to the default group without any COPP_TABLE entry.
    if (out.find(ObjectType::TrapGroup, "default") && !out.find(ObjectType::Trap, "ttl_error")) {
        out.put("ttl_error", Trap{"default", "trap", 1});
    }
}

}  // namespace sd::features::copp
