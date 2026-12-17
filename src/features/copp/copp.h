#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/model.h"
#include "hw/Capabilities.h"

namespace sd::features::copp {

// One COPP_TABLE entry (written by coppmgrd): a trap group, the traps that
// use it, and an optional policer. The dynamic flow control loop later
// rewrites cir/cbs in the same table.
struct GroupIntent {
    std::vector<std::string> trapIds;  // e.g. "bgp", "bgpv6"
    std::string action = "trap";       // trap | copy | drop | forward
    uint32_t priority = 0;
    uint32_t queue = 0;  // CPU queue
    bool hasPolicer = false;
    std::string meterType = "packets";
    std::string mode = "sr_tcm";
    uint64_t cir = 0;
    uint64_t cbs = 0;
    uint64_t pir = 0;
    uint64_t pbs = 0;
    std::string redAction = "drop";
};

struct Intent {
    std::map<std::string, GroupIntent> groups;  // key: group name
};

// Adds Policer, TrapGroup and Trap objects. Groups beyond the chip's policer
// count or using a CPU queue it does not have are left out.
void resolve(const Intent& intent, const hw::Capabilities& caps, core::SwitchState& out);

}  // namespace sd::features::copp
