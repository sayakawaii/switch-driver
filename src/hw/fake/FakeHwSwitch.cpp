#include "hw/fake/FakeHwSwitch.h"

namespace sd::hw {

using namespace sd::core;

Status FakeHwSwitch::verifyRoute(const Route& expected, std::string& difference) const {
    const Object* obj = state_.find(ObjectType::Route, expected.prefix);
    if (!obj) return Status::error(Code::NotFound, "route absent");
    const auto& actual = std::get<Route>(*obj);
    difference.clear();
    if (actual != expected) {
        difference = "expected " + std::to_string(static_cast<int>(expected.target)) + "/" + expected.targetKey +
                     ", read " + std::to_string(static_cast<int>(actual.target)) + "/" + actual.targetKey;
    }
    return Status::ok();
}

Status FakeHwSwitch::nextRouteKey(const std::string& after, std::string& prefix) const {
    const auto& table = state_.table(ObjectType::Route);
    auto it = table.upper_bound(after);
    prefix = it == table.end() ? "" : it->first;
    return Status::ok();
}

ApplyResult FakeHwSwitch::apply(const StateDelta& delta) {
    ++applyCalls_;
    ApplyResult result;
    for (const auto& c : delta) {
        Status st = check(c);
        auto injected = failures_.find({c.type(), c.key});
        if (st.isOk() && injected != failures_.end()) {
            st = injected->second;
            failures_.erase(injected);
        }
        if (st.isOk()) applyChange(state_, c);
        result.results.push_back(st);
    }
    return result;
}

Status FakeHwSwitch::check(const Change& c) const {
    const ObjectType t = c.type();
    if (c.op == Op::Remove) {
        if (!state_.contains(t, c.key)) return Status::error(Code::NotFound, c.key);
        if (referenced(t, c.key)) return Status::error(Code::InUse, c.key);
        return Status::ok();
    }
    if (c.op == Op::Create) {
        if (state_.contains(t, c.key)) return Status::error(Code::Exists, c.key);
        auto cap = capacity_.find(t);
        if (cap != capacity_.end() && state_.table(t).size() >= cap->second) {
            return Status::error(Code::Full, std::string(toString(t)) + " table full");
        }
    } else if (!state_.contains(t, c.key)) {
        return Status::error(Code::NotFound, c.key);
    }

    for (const auto& [rt, rk] : refsOf(c.obj)) {
        if (!state_.contains(rt, rk)) {
            return Status::error(Code::NotExecuted, std::string(toString(rt)) + " " + rk + " not programmed");
        }
    }
    return Status::ok();
}

bool FakeHwSwitch::referenced(ObjectType t, const std::string& key) const {
    for (size_t i = static_cast<size_t>(t) + 1; i < kObjectTypeCount; ++i) {
        for (const auto& [_, obj] : state_.table(static_cast<ObjectType>(i))) {
            for (const auto& ref : refsOf(obj)) {
                if (ref.first == t && ref.second == key) return true;
            }
        }
    }
    return false;
}

Status FakeHwSwitch::queueStats(const std::string& port, uint32_t index, QueueStats& out) const {
    if (index >= caps_.queuesPerPort) return Status::error(Code::InvalidParam, port + " queue " + std::to_string(index));
    out = {};
    return Status::ok();
}

}  // namespace sd::hw
