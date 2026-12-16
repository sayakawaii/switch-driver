#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>

#include "common/status.h"
#include "core/delta.h"
#include "core/intent.h"
#include "hw/HwSwitch.h"

namespace sd::core {

// Receives per-route install results, e.g. to publish them to fpmsyncd.
class ResultSink {
public:
    virtual ~ResultSink() = default;
    virtual void routeInstalled(const RouteIntent& route, const Status& status) = 0;
    virtual void routeRemoved(const std::string& respKey) = 0;
};

// Single-threaded reconcile loop: resolve intent into desired state, diff it
// against what the hardware has accepted, apply the delta, and keep only the
// changes that succeeded. Retryable failures are picked up by the next
// reconcile(); fatal ones are parked until their intent changes.
class FwdCore {
public:
    FwdCore(hw::HwSwitch& hw, ResultSink* sink) : hw_(hw), sink_(sink) {}

    Intent& intent() { return intent_; }
    void reconcile();

    bool hasPending() const { return pending_; }
    const SwitchState& programmed() const { return programmed_; }

private:
    using ObjectId = std::pair<ObjectType, std::string>;

    void report(const SwitchState& desired, const std::map<std::string, Status>& routeFailures);

    hw::HwSwitch& hw_;
    ResultSink* sink_;
    Intent intent_;
    SwitchState programmed_;
    std::map<ObjectId, Object> fatal_;
    std::map<std::string, Route> reported_;         // prefix -> route reported as installed
    std::map<std::string, std::string> respKeys_;   // prefix -> response key
    std::set<std::string> failureReported_;
    bool pending_ = false;
};

}  // namespace sd::core
