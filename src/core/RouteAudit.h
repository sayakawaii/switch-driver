#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "hw/HwSwitch.h"

namespace sd::core {

enum class RouteAuditKind { Missing, Unexpected, Mismatched, Unknown };
const char* toString(RouteAuditKind kind);

struct RouteIssue {
    std::string prefix;
    RouteAuditKind kind;
    std::string detail;
};

struct RouteAudit {
    size_t checked = 0;  // expected prefixes attempted, including failed reads
    size_t missing = 0;
    size_t unexpected = 0;
    size_t mismatched = 0;
    size_t unknown = 0;
    bool enumerated = true;
    std::string enumerationError;
    std::vector<RouteIssue> issues;

    // Known-key-only SAI reads cannot rule out extra hardware routes.
    bool clean() const { return enumerated && !missing && !unexpected && !mismatched && !unknown; }
};

// Read-only rolling scan. Each step checks the current state, not a snapshot
// across ticks. New keys inserted behind the cursor are visited next cycle.
// No iterators are retained across reconciliation or hardware updates.
class RouteAuditor {
public:
    // Keep aggregate counts exact while bounding memory during mass drift.
    explicit RouteAuditor(size_t maxIssues = 32) : maxIssues_(maxIssues) {}

    // Return a report only at the end of a cycle. A zero budget pauses it.
    std::optional<RouteAudit> step(const hw::HwSwitch& hw, const SwitchState& programmed, size_t budget);

private:
    void checkRoute(const hw::HwSwitch& hw, const Route& route);
    void record(RouteIssue issue);
    size_t maxIssues_;
    std::string after_;
    RouteAudit report_;
};

// One-shot convenience for tests or offline diagnostics.
RouteAudit auditRoutes(const hw::HwSwitch& hw, const SwitchState& programmed);

}  // namespace sd::core
