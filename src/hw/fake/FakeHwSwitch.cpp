#include "hw/fake/FakeHwSwitch.h"

namespace sd::hw {

using namespace sd::core;

namespace {

Status missing(const char* what, const std::string& key) {
    return Status::error(Code::NotExecuted, std::string(what) + " " + key + " not programmed");
}

}  // namespace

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

    return std::visit(
        [&](const auto& o) -> Status {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, Neighbor> || std::is_same_v<T, NextHop>) {
                if (!state_.contains(ObjectType::Rif, o.ifname)) return missing("rif", o.ifname);
            } else if constexpr (std::is_same_v<T, NextHopGroup>) {
                for (const auto& m : o.members) {
                    if (!state_.contains(ObjectType::NextHop, m)) return missing("nexthop", m);
                }
            } else if constexpr (std::is_same_v<T, Route>) {
                switch (o.target) {
                    case RouteTarget::NextHop:
                        if (!state_.contains(ObjectType::NextHop, o.targetKey)) return missing("nexthop", o.targetKey);
                        break;
                    case RouteTarget::NextHopGroup:
                        if (!state_.contains(ObjectType::NextHopGroup, o.targetKey)) return missing("nhg", o.targetKey);
                        break;
                    case RouteTarget::Rif:
                        if (!state_.contains(ObjectType::Rif, o.targetKey)) return missing("rif", o.targetKey);
                        break;
                    case RouteTarget::Cpu:
                    case RouteTarget::Drop:
                        break;
                }
            }
            return Status::ok();
        },
        c.obj);
}

bool FakeHwSwitch::referenced(ObjectType t, const std::string& key) const {
    auto routeRefs = [&](RouteTarget target) {
        for (const auto& [_, obj] : state_.table(ObjectType::Route)) {
            const auto& r = std::get<Route>(obj);
            if (r.target == target && r.targetKey == key) return true;
        }
        return false;
    };
    switch (t) {
        case ObjectType::Rif:
            for (auto ref : {ObjectType::Neighbor, ObjectType::NextHop}) {
                for (const auto& [_, obj] : state_.table(ref)) {
                    const auto& ifname =
                        ref == ObjectType::Neighbor ? std::get<Neighbor>(obj).ifname : std::get<NextHop>(obj).ifname;
                    if (ifname == key) return true;
                }
            }
            return routeRefs(RouteTarget::Rif);
        case ObjectType::NextHop:
            for (const auto& [_, obj] : state_.table(ObjectType::NextHopGroup)) {
                for (const auto& m : std::get<NextHopGroup>(obj).members) {
                    if (m == key) return true;
                }
            }
            return routeRefs(RouteTarget::NextHop);
        case ObjectType::NextHopGroup:
            return routeRefs(RouteTarget::NextHopGroup);
        case ObjectType::Neighbor:
        case ObjectType::Route:
            return false;
    }
    return false;
}

}  // namespace sd::hw
