#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/status.h"

namespace sd::core {

// The version of the requested route and the health of its current
// dependencies are independent. A health change does not need a new intent.
enum class RoutePhase { Pending, Ready, Degraded, Failed, DeleteFailed, Removed };

inline const char* toString(RoutePhase phase) {
    switch (phase) {
        case RoutePhase::Pending: return "pending";
        case RoutePhase::Ready: return "ready";
        case RoutePhase::Degraded: return "degraded";
        case RoutePhase::Failed: return "failed";
        case RoutePhase::DeleteFailed: return "delete_failed";
        case RoutePhase::Removed: return "removed";
    }
    return "unknown";
}

struct RouteFeedback {
    std::string prefix;
    std::string respKey;
    uint64_t generation = 0;  // local to this driver epoch
    RoutePhase phase = RoutePhase::Pending;
    Status status;
    size_t requested = 0;
    size_t active = 0;
    bool programmed = false;  // last accepted entry exists, possibly an older version
};

}  // namespace sd::core
