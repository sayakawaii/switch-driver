#include "core/RouteAudit.h"

#include <limits>
#include <utility>

namespace sd::core {

const char* toString(RouteAuditKind kind) {
    switch (kind) {
        case RouteAuditKind::Missing: return "missing";
        case RouteAuditKind::Unexpected: return "unexpected";
        case RouteAuditKind::Mismatched: return "mismatched";
        case RouteAuditKind::Unknown: return "unknown";
    }
    return "unknown";
}

void RouteAuditor::record(RouteIssue issue) {
    if (report_.issues.size() < maxIssues_) report_.issues.push_back(std::move(issue));
}

void RouteAuditor::checkRoute(const hw::HwSwitch& hw, const Route& route) {
    ++report_.checked;
    std::string difference;
    auto st = hw.verifyRoute(route, difference);
    if (st.code == Code::NotFound) {
        ++report_.missing;
        record({route.prefix, RouteAuditKind::Missing, std::move(st.message)});
    } else if (!st.isOk()) {
        ++report_.unknown;
        record({route.prefix, RouteAuditKind::Unknown, std::move(st.message)});
    } else if (!difference.empty()) {
        ++report_.mismatched;
        record({route.prefix, RouteAuditKind::Mismatched, std::move(difference)});
    }
}

std::optional<RouteAudit> RouteAuditor::step(const hw::HwSwitch& hw, const SwitchState& programmed, size_t budget) {
    if (!budget) return std::nullopt;
    const auto& routes = programmed.table(ObjectType::Route);
    auto expected = routes.upper_bound(after_);
    for (;;) {
        std::string actual;
        if (report_.enumerated) {
            auto st = hw.nextRouteKey(after_, actual);
            if (!st.isOk() || (!actual.empty() && actual <= after_)) {
                report_.enumerated = false;
                report_.enumerationError = st.isOk() ? "non-advancing route cursor" : st.message;
                actual.clear();
            }
        }
        if (expected == routes.end() && actual.empty()) {
            after_.clear();
            return std::exchange(report_, {});
        }
        if (!budget) return std::nullopt;
        --budget;
        if (!actual.empty() && (expected == routes.end() || actual < expected->first)) {
            ++report_.unexpected;
            record({actual, RouteAuditKind::Unexpected, "route outside programmed state"});
            after_ = std::move(actual);
        } else {
            checkRoute(hw, std::get<Route>(expected->second));
            after_ = expected->first;
            ++expected;
        }
    }
}

RouteAudit auditRoutes(const hw::HwSwitch& hw, const SwitchState& programmed) {
    RouteAuditor auditor(std::numeric_limits<size_t>::max());
    for (;;) {
        if (auto report = auditor.step(hw, programmed, 256)) return std::move(*report);
    }
}

}  // namespace sd::core
