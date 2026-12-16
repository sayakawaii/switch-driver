#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace sd::features::copp {

// Rate limit for one class of punted packets. Read from sysDB; the dynamic flow
// control loop later rewrites cir/cbs in the same table.
struct TrapGroupIntent {
    std::string name;                // e.g. "bgp", "lacp", "arp"
    std::vector<std::string> traps;  // SAI hostif trap types, e.g. "bgp", "bgpv6"
    uint32_t queue = 0;              // CPU queue
    uint64_t cir = 0;                // packets per second
    uint64_t cbs = 0;
    std::string action = "trap";     // trap | copy | drop
};

struct CpuPortIntent {
    uint64_t pps = 0;  // aggregate CPU port limit
    std::map<uint32_t, uint32_t> queueWeights;  // scheduling of punted packets
};

struct Intent {
    std::map<std::string, TrapGroupIntent> groups;
    CpuPortIntent cpuPort;
};

// Object types to add to core::ObjectType, in creation order:
//   Policer, HostifTrapGroup, HostifTrap, CpuQueueScheduler

}  // namespace sd::features::copp
