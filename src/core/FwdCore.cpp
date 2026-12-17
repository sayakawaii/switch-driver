#include "core/FwdCore.h"

#include "common/log.h"

namespace sd::core {

void FwdCore::reconcile() {
    SwitchState desired = resolve(intent_, hw_.capabilities());

    for (auto it = fatal_.begin(); it != fatal_.end();) {
        const Object* d = desired.find(it->first.first, it->first.second);
        if (d && *d == it->second) {
            desired.erase(it->first.first, it->first.second);
            ++it;
        } else {
            it = fatal_.erase(it);
        }
    }

    StateDelta delta = computeDelta(programmed_, desired);
    pending_ = false;
    std::map<std::string, Status> routeFailures;

    if (!delta.empty()) {
        hw::ApplyResult result = hw_.apply(delta);
        for (size_t i = 0; i < delta.size(); ++i) {
            const Change& c = delta[i];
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
            if (st.retryable()) {
                pending_ = true;
            } else if (c.op != Op::Remove) {
                fatal_[{c.type(), c.key}] = c.obj;
            }
            if (c.type() == ObjectType::Route && c.op != Op::Remove) routeFailures[c.key] = st;
        }
    }
    report(desired, routeFailures);
}

void FwdCore::report(const SwitchState& desired, const std::map<std::string, Status>& routeFailures) {
    if (!sink_) return;

    for (const auto& [prefix, ri] : intent_.routes) {
        auto failed = routeFailures.find(prefix);
        if (failed != routeFailures.end()) {
            if (failed->second.code != Code::NotExecuted && failureReported_.insert(prefix).second) {
                sink_->routeInstalled(ri, failed->second);
            }
            continue;
        }
        const Object* p = programmed_.find(ObjectType::Route, prefix);
        const Object* d = desired.find(ObjectType::Route, prefix);
        if (!p || !d || !(*p == *d)) continue;

        const auto& route = std::get<Route>(*p);
        auto it = reported_.find(prefix);
        if (it == reported_.end() || !(it->second == route) || failureReported_.count(prefix)) {
            sink_->routeInstalled(ri, Status::ok());
            reported_[prefix] = route;
            respKeys_[prefix] = ri.respKey;
            failureReported_.erase(prefix);
        }
    }

    for (auto it = reported_.begin(); it != reported_.end();) {
        const auto& prefix = it->first;
        if (!intent_.routes.count(prefix) && !programmed_.contains(ObjectType::Route, prefix)) {
            sink_->routeRemoved(respKeys_[prefix]);
            respKeys_.erase(prefix);
            it = reported_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = failureReported_.begin(); it != failureReported_.end();) {
        it = intent_.routes.count(*it) ? std::next(it) : failureReported_.erase(it);
    }
}

}  // namespace sd::core
