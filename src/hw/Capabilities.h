#pragma once

#include <cstdint>
#include <string>

namespace sd::hw {

enum class EcnMark { Wred, Fast };
enum class DropMonitorMethod { None, Mod, Tam };

// What the chip can do, as far as feature logic needs to know. Features decide
// what to ask for from these fields only; how it is programmed is up to the
// chip's programmers. Filled from the platform profile.
struct Capabilities {
    std::string chip = "generic";
    uint32_t queuesPerPort = 8;
    uint32_t cpuQueues = 8;
    uint32_t maxPolicers = 256;
    EcnMark ecnMark = EcnMark::Wred;
    bool egressSampling = false;
    DropMonitorMethod dropMonitor = DropMonitorMethod::None;
    uint64_t bufferBytes = 0;
    uint32_t maxEcmpMembers = 64;
};

const char* toString(DropMonitorMethod m);

}  // namespace sd::hw
