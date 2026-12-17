#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "core/model.h"
#include "hw/Capabilities.h"

namespace sd::features::qos {

// Map types, as used in QosMap keys and PortQos::maps.
inline constexpr const char* kDscpToTc = "dscp_to_tc";
inline constexpr const char* kTcToQueue = "tc_to_queue";
inline constexpr const char* kTcToPg = "tc_to_pg";
inline constexpr const char* kPfcToQueue = "pfc_to_queue";

std::string mapKey(const std::string& type, const std::string& name);

struct QueueIntent {
    std::string scheduler;
    std::string wred;
};

struct PortQosIntent {
    std::map<std::string, std::string> maps;  // map type -> map name
    std::set<uint32_t> pfcPriorities;
};

// QoS configuration as read from CONFIG_DB. Buffer pools/profiles and PFC
// watchdog are out of scope.
struct Intent {
    std::map<std::string, std::map<uint32_t, uint32_t>> maps;  // mapKey(type, name) -> entries
    std::map<std::string, core::Scheduler> schedulers;
    std::map<std::string, core::Wred> wred;
    std::map<std::string, QueueIntent> queues;  // key: port|queue index
    std::map<std::string, PortQosIntent> ports;
};

// Adds QosMap, Scheduler, Wred, QueueBinding and PortQos objects. A binding
// that names a missing profile is left out until the profile shows up; queues
// beyond the chip's queue count are dropped. Fast ECN marking is only asked for
// when the chip has it.
void resolve(const Intent& intent, const hw::Capabilities& caps, core::SwitchState& out);

}  // namespace sd::features::qos
