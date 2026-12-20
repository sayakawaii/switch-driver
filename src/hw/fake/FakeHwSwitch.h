#pragma once

#include <map>
#include <utility>

#include "hw/HwSwitch.h"

namespace sd::hw {

// In-memory backend for tests and for running without an ASIC. Enforces the
// same reference rules a real SAI does (no dangling references, no removing
// objects in use) and supports capacity limits and one-shot failure injection.
// Every feature is accepted, subject to the configured capabilities.
class FakeHwSwitch : public HwSwitch {
public:
    explicit FakeHwSwitch(Capabilities caps = {}) : caps_(std::move(caps)) {}

    ApplyResult apply(const core::StateDelta& delta) override;
    const Capabilities& capabilities() const override { return caps_; }
    Status verifyRoute(const core::Route& expected, std::string& difference) const override;
    Status nextRouteKey(const std::string& after, std::string& prefix) const override;
    Status queueStats(const std::string& port, uint32_t index, QueueStats& out) const override;

    void setCapacity(core::ObjectType t, size_t n) { capacity_[t] = n; }
    void clearCapacity(core::ObjectType t) { capacity_.erase(t); }
    void failOnce(core::ObjectType t, const std::string& key, Status st) { failures_[{t, key}] = std::move(st); }

    const core::SwitchState& state() const { return state_; }
    size_t applyCalls() const { return applyCalls_; }

private:
    Status check(const core::Change& c) const;
    bool referenced(core::ObjectType t, const std::string& key) const;

    Capabilities caps_;
    core::SwitchState state_;
    std::map<core::ObjectType, size_t> capacity_;
    std::map<std::pair<core::ObjectType, std::string>, Status> failures_;
    size_t applyCalls_ = 0;
};

}  // namespace sd::hw
