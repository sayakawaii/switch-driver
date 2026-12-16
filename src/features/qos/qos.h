#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace sd::features::qos {

struct SchedulerIntent {
    std::string type = "DWRR";  // STRICT | DWRR
    uint32_t weight = 1;
};

struct WredIntent {
    bool ecnMark = true;
    uint32_t minThreshold = 0;  // bytes
    uint32_t maxThreshold = 0;
    uint32_t markProbability = 0;  // percent
    bool fastMark = false;         // fast ECN congestion marking, may need Extended SAI
};

struct QueueIntent {
    std::string scheduler;
    std::string wred;
    std::string bufferProfile;
};

struct Intent {
    std::map<std::string, std::map<uint32_t, uint32_t>> dscpToTc;  // map name -> dscp -> tc
    std::map<std::string, std::map<uint32_t, uint32_t>> tcToQueue;
    std::map<std::string, SchedulerIntent> schedulers;
    std::map<std::string, WredIntent> wred;
    std::map<std::string, QueueIntent> queues;  // key: port|queue index
};

// Object types to add to core::ObjectType, in creation order:
//   QosMap, Scheduler, Wred, BufferPool, BufferProfile, QueueBinding, PortQosBinding
// Per-queue ECN counters are read through a stats interface on HwSwitch.

}  // namespace sd::features::qos
