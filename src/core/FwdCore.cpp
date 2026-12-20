#include "core/FwdCore.h"

#include <algorithm>
#include <set>

#include "common/log.h"

namespace sd::core {
namespace {

// An update or removal was rejected. Keep the previous reference chain intact,
// including neighbors (forwarding dependencies, not SAI object references).
void retain(const SwitchState& programmed, const ObjectRef& id, std::set<ObjectRef>& keep) {
    const auto* obj = programmed.find(id.first, id.second);
    if (!obj || !keep.insert(id).second) return;
    for (const auto& ref : refsOf(*obj)) retain(programmed, ref, keep);
    if (id.first == ObjectType::NextHop) retain(programmed, {ObjectType::Neighbor, id.second}, keep);
    if (id.first == ObjectType::Rif) retain(programmed, {ObjectType::Port, id.second}, keep);
}

bool sameRequest(const RouteIntent& a, const RouteIntent& b) {
    return a.respKey == b.respKey && a.fields == b.fields && a.blackhole == b.blackhole &&
           std::equal(a.nexthops.begin(), a.nexthops.end(), b.nexthops.begin(), b.nexthops.end(),
                      [](const NextHopRef& x, const NextHopRef& y) { return x.ip == y.ip && x.ifname == y.ifname; });
}

// Count distinct requested paths, as resolve() deduplicates before creating an ECMP group.
size_t requestedPaths(const RouteIntent& ri) {
    if (ri.blackhole) return 0;
    if (ri.nexthops.size() < 2) return ri.nexthops.size();
    std::set<std::string> keys;
    for (const auto& nh : ri.nexthops) keys.insert(neighborKey(nh.ifname, nh.ip));
    return keys.size();
}

// A programmed next hop can remain in the table when all links are down.
// It can also outlive an unsuccessful neighbor update.
struct PathHealth {
    size_t active = 0;
    size_t installed = 0;
};

PathHealth paths(const Route& route, const SwitchState& programmed, const Intent& in) {
    auto active = [&](const std::string& key) {
        auto it = in.neighbors.find(key);
        if (it == in.neighbors.end()) return false;
        const auto& port = it->second.ifname;
        if (!in.interfaces.count(port) || in.operDown.count(port)) return false;
        if (!in.ports.empty()) {
            // Reject both a requested shutdown before the link event arrives
            // and a requested re-enable that the backend has not accepted.
            const auto requested = in.ports.find(port);
            const Object* accepted = programmed.find(ObjectType::Port, port);
            if (requested == in.ports.end() || !requested->second.adminUp ||
                !accepted || !std::get<Port>(*accepted).adminUp) return false;
        }
        const Object* neighbor = programmed.find(ObjectType::Neighbor, key);
        return neighbor && std::get<Neighbor>(*neighbor) == it->second &&
               programmed.contains(ObjectType::NextHop, key);
    };
    if (route.target == RouteTarget::NextHop) return {active(route.targetKey) ? 1u : 0u, 1};
    if (route.target != RouteTarget::NextHopGroup) return {};
    const auto* group = programmed.find(ObjectType::NextHopGroup, route.targetKey);
    if (!group) return {};
    const auto& members = std::get<NextHopGroup>(*group).members;
    return {static_cast<size_t>(std::count_if(members.begin(), members.end(), active)), members.size()};
}

bool sameResult(const RouteFeedback& a, const RouteFeedback& b) {
    return a.generation == b.generation && a.phase == b.phase && a.status.code == b.status.code &&
           a.status.message == b.status.message && a.programmed == b.programmed && a.active == b.active &&
           a.requested == b.requested;
}

}  // namespace

void FwdCore::reconcile() {
    const SwitchState desired = resolve(intent_, hw_.capabilities());
    // Park a rejected *operation*. Erasing it from desired would turn a failed
    // replacement into a deletion of the last accepted route on the next pass.
    std::erase_if(fatal_, [&](const auto& entry) {
        const auto& [id, rejected] = entry;
        const Object* d = desired.find(id.first, id.second);
        return !d || *d != rejected.target;
    });

    pending_ = false;
    std::map<std::string, Status> routeFailures;
    std::set<ObjectRef> keep;
    StateDelta batch;
    auto applyBatch = [&]() {
        if (batch.empty()) return;
        hw::ApplyResult result = hw_.apply(batch);
        for (size_t i = 0; i < batch.size(); ++i) {
            const Change& c = batch[i];
            const Status& st = i < result.results.size()
                                   ? result.results[i]
                                   : Status::error(Code::Internal, "missing result");
            if (st.isOk()) {
                applyChange(programmed_, c);
                continue;
            }
            if (st.code != Code::NotExecuted) {
                SD_WARN("%s %s %s: %s %s", toString(c.op), toString(c.type()), c.key.c_str(), st.codeStr(),
                        st.message.c_str());
            }
            const ObjectRef id{c.type(), c.key};
            retain(programmed_, id, keep);
            if (st.retryable() || (c.op == Op::Remove && (st.code == Code::InUse || st.code == Code::Internal))) {
                pending_ = true;
            } else if (c.op != Op::Remove) {
                fatal_[id] = {c.obj, st};
            }
            if (c.type() == ObjectType::Route) routeFailures[c.key] = st;
        }
        batch.clear();
    };

    // Updates precede deletes. Check the outcome before releasing each lower
    // dependency level, including on a later pass with a parked replacement.
    for (auto& c : computeDelta(programmed_, desired)) {
        if (c.op == Op::Remove) {
            if (!batch.empty() && (batch.back().op != Op::Remove || batch.back().type() != c.type())) applyBatch();
            if (keep.count({c.type(), c.key})) continue;
        } else if (!fatal_.empty()) {
            auto it = fatal_.find({c.type(), c.key});
            if (it != fatal_.end()) {
                retain(programmed_, it->first, keep);
                if (c.type() == ObjectType::Route) routeFailures[c.key] = it->second.error;
                continue;
            }
        }
        batch.push_back(std::move(c));
    }
    applyBatch();
    report(desired, routeFailures);
}

void FwdCore::report(const SwitchState& desired, const std::map<std::string, Status>& routeFailures) {
    if (!sink_) return;
    std::vector<RouteFeedback> changes;

    for (const auto& [prefix, ri] : intent_.routes) {
        auto [it, fresh] = reported_.try_emplace(prefix);
        Reported& old = it->second;
        const bool changed = fresh || old.deleting || !sameRequest(ri, old.intent);
        RouteFeedback next{prefix, ri.respKey, changed ? ++generation_ : old.feedback.generation,
                           RoutePhase::Pending, Status::ok()};
        const Object* p = programmed_.find(ObjectType::Route, prefix);
        const Object* d = desired.find(ObjectType::Route, prefix);
        const Route* route = p ? &std::get<Route>(*p) : nullptr;
        next.requested = changed ? requestedPaths(ri) : old.feedback.requested;
        next.programmed = p != nullptr;
        const auto health = route ? paths(*route, programmed_, intent_) : PathHealth{};
        next.active = health.active;

        auto failed = routeFailures.find(prefix);
        if (failed != routeFailures.end()) {
            next.status = failed->second;
            next.phase = !d ? RoutePhase::DeleteFailed
                            : next.status.code == Code::NotExecuted ? RoutePhase::Pending : RoutePhase::Failed;
        } else if (!p || !d || *p != *d || (!next.active && !(ri.blackhole && route->target == RouteTarget::Drop))) {
            next.status = Status::error(Code::NotExecuted, "no usable programmed path");
        } else if (health.active < health.installed) {
            // Degradation is safe only after the bad member has left the group.
            // A stale ECMP bucket can still receive live traffic.
            next.status = Status::error(Code::NotExecuted, "unusable member still installed in ECMP group");
        } else {
            next.phase = next.active < next.requested ? RoutePhase::Degraded : RoutePhase::Ready;
        }

        // Equal member counts do not imply equal ECMP membership.
        if (sameResult(next, old.feedback) && (route ? old.target == *route : !old.target)) continue;
        if (changed) old.intent = ri;
        old.target = route ? std::optional<Route>(*route) : std::nullopt;
        old.feedback = next;
        old.deleting = false;
        sink_->routeInstalled(ri, next.status);
        changes.push_back(std::move(next));
    }

    for (auto it = reported_.begin(); it != reported_.end();) {
        const auto& prefix = it->first;
        if (intent_.routes.count(prefix)) {
            ++it;
            continue;
        }
        Reported& old = it->second;
        RouteFeedback next{prefix, old.intent.respKey, old.deleting ? old.feedback.generation : ++generation_,
                           RoutePhase::Removed, Status::ok()};
        auto failure = routeFailures.find(prefix);
        if (failure != routeFailures.end()) {
            next.phase = RoutePhase::DeleteFailed;
            next.status = failure->second;
            next.programmed = programmed_.contains(ObjectType::Route, prefix);
            if (!sameResult(next, old.feedback)) {
                sink_->routeInstalled(old.intent, next.status);
                old.feedback = next;
                old.deleting = true;
                changes.push_back(std::move(next));
            }
            ++it;
        } else {
            sink_->routeRemoved(next.respKey);
            changes.push_back(std::move(next));
            it = reported_.erase(it);
        }
    }
    if (!changes.empty()) sink_->routeFeedback(changes);
}

}  // namespace sd::core
