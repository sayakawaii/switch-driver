#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/status.h"
#include "core/delta.h"
#include "hw/Capabilities.h"

namespace sd::hw {

struct ApplyResult {
    std::vector<Status> results;  // one per change, same order as the delta
};

struct QueueStats {
    uint64_t packets = 0;
    uint64_t bytes = 0;
    uint64_t droppedPackets = 0;
    uint64_t ecnMarkedPackets = 0;
};

// The only interface between the forwarding core and the hardware. Calls are
// synchronous and every change gets its own status. A change whose
// dependencies are not programmed must return Code::NotExecuted without
// touching the hardware.
//
// Today this is an in-process call. Splitting per ASIC later means putting an
// RPC implementation behind this same interface.
class HwSwitch {
public:
    virtual ~HwSwitch() = default;
    virtual ApplyResult apply(const core::StateDelta& delta) = 0;
    virtual const Capabilities& capabilities() const = 0;

    // Read the route from the backend. A successful read returns an empty
    // difference for a match, otherwise a description of the actual drift.
    // Only a missing route is NotFound. Other read errors mean unknown.
    virtual Status verifyRoute(const core::Route&, std::string&) const {
        return Status::error(Code::Unimplemented, "route readback");
    }

    // Enumeration is optional, independently of per-prefix readback. Return
    // the first canonical prefix strictly after 'after' in lexicographic
    // order, or an empty string on successful end of table.
    virtual Status nextRouteKey(const std::string&, std::string&) const {
        return Status::error(Code::Unimplemented, "route enumeration");
    }

    virtual Status queueStats(const std::string& port, uint32_t index, QueueStats& out) const {
        (void)port, (void)index, (void)out;
        return Status::error(Code::Unimplemented, "queue stats");
    }
};

}  // namespace sd::hw
