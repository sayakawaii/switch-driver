#pragma once

#include <vector>

#include "common/status.h"
#include "core/delta.h"

namespace sd::hw {

struct ApplyResult {
    std::vector<Status> results;  // one per change, same order as the delta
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
};

}  // namespace sd::hw
