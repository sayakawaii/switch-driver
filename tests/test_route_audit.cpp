#include <gtest/gtest.h>

#include "core/RouteAudit.h"
#include "hw/fake/FakeHwSwitch.h"

using namespace sd;
using namespace sd::core;

namespace {

void put(SwitchState& s, const std::string& prefix, RouteTarget target = RouteTarget::Drop) {
    s.put(prefix, Route{prefix, target, ""});
}

void program(hw::FakeHwSwitch& sw, const SwitchState& s) {
    for (const auto& st : sw.apply(computeDelta(sw.state(), s)).results) {
        ASSERT_TRUE(st.isOk()) << st.message;
    }
}

TEST(RouteAudit, RollingScanOf64000RoutesPreservesCountsAndBoundsMemory) {
    SwitchState expected;
    for (size_t i = 0; i < 64000; ++i) {
        put(expected, "10." + std::to_string(i / 256) + "." + std::to_string(i % 256) + ".0/24");
    }
    hw::FakeHwSwitch sw;
    program(sw, expected);
    auto scan = [&](bool drifted) {
        RouteAuditor auditor;
        const auto before = sw.applyCalls();
        size_t steps = 0;
        std::optional<RouteAudit> result;
        while (!result && steps < 300) {
            ++steps;
            result = auditor.step(sw, expected, 256);
        }
        ASSERT_TRUE(result);
        EXPECT_EQ(sw.applyCalls(), before);
        EXPECT_EQ(result->checked, 64000u);
        EXPECT_EQ(steps, drifted ? 251u : 250u);
        EXPECT_EQ(result->missing, drifted ? 100u : 0u);
        EXPECT_EQ(result->mismatched, drifted ? 100u : 0u);
        EXPECT_EQ(result->unexpected, drifted ? 1u : 0u);
        EXPECT_EQ(result->issues.size(), drifted ? 32u : 0u);
        EXPECT_EQ(result->clean(), !drifted);
    };
    scan(false);
    auto drift = expected;
    for (size_t i = 0; i < 100; ++i) {
        const auto subnet = "10." + std::to_string(i);
        drift.erase(ObjectType::Route, subnet + ".0.0/24");
        put(drift, subnet + ".1.0/24", RouteTarget::Cpu);
    }
    put(drift, "2001:db8::/64");
    program(sw, drift);
    scan(true);
    program(sw, expected);
    scan(false);
}

TEST(RouteAudit, DetectsIndependentDriftAndRecoveryWithoutWriting) {
    SwitchState expected;
    put(expected, "192.0.2.0/24");
    put(expected, "198.51.100.0/24");
    put(expected, "2001:db8::/64", RouteTarget::Cpu);
    hw::FakeHwSwitch sw;
    program(sw, expected);
    EXPECT_TRUE(auditRoutes(sw, expected).clean());

    auto drift = expected;
    drift.erase(ObjectType::Route, "192.0.2.0/24");
    put(drift, "203.0.113.0/24");
    put(drift, "2001:db8::/64");
    program(sw, drift);
    auto calls = sw.applyCalls();
    auto report = auditRoutes(sw, expected);
    EXPECT_EQ(report.checked, 3u);
    EXPECT_EQ(report.missing, 1u);
    EXPECT_EQ(report.unexpected, 1u);
    EXPECT_EQ(report.mismatched, 1u);
    EXPECT_EQ(report.unknown, 0u);
    ASSERT_EQ(report.issues.size(), 3u);
    EXPECT_EQ(report.issues[0].prefix, "192.0.2.0/24");
    EXPECT_EQ(report.issues[0].kind, RouteAuditKind::Missing);
    EXPECT_EQ(report.issues[1].prefix, "2001:db8::/64");
    EXPECT_EQ(report.issues[1].kind, RouteAuditKind::Mismatched);
    EXPECT_EQ(report.issues[2].prefix, "203.0.113.0/24");
    EXPECT_EQ(report.issues[2].kind, RouteAuditKind::Unexpected);
    EXPECT_FALSE(report.clean());
    EXPECT_EQ(sw.applyCalls(), calls);
    EXPECT_EQ(sw.state(), drift);

    program(sw, expected);
    EXPECT_TRUE(auditRoutes(sw, expected).clean());
}

TEST(RouteAudit, NoReadbackIsUnknownEvenIfProgrammedMatches) {
    class NoReadback : public hw::HwSwitch {
    public:
        hw::ApplyResult apply(const StateDelta&) override { return {}; }
        const hw::Capabilities& capabilities() const override { return caps; }
        hw::Capabilities caps;
    } sw;
    SwitchState expected;
    put(expected, "192.0.2.0/24");
    auto report = auditRoutes(sw, expected);
    EXPECT_FALSE(report.enumerated);
    EXPECT_FALSE(report.enumerationError.empty());
    EXPECT_EQ(report.checked, 1u);
    EXPECT_EQ(report.unknown, 1u);
    EXPECT_EQ(report.missing, 0u);
    EXPECT_FALSE(report.clean());
    ASSERT_EQ(report.issues.size(), 1u);
    EXPECT_EQ(report.issues[0].kind, RouteAuditKind::Unknown);
    EXPECT_FALSE(auditRoutes(sw, {}).clean());
}

TEST(RouteAudit, RollingScanUsesFreshValuesAndRestartsAfterLastBatch) {
    hw::FakeHwSwitch sw;
    SwitchState expected;
    put(expected, "10.0.0.0/24");
    put(expected, "10.0.1.0/24");
    put(expected, "10.0.2.0/24");
    program(sw, expected);
    RouteAuditor auditor;
    EXPECT_FALSE(auditor.step(sw, expected, 0));
    EXPECT_FALSE(auditor.step(sw, expected, 1));
    put(expected, "10.0.1.0/24", RouteTarget::Cpu);
    expected.erase(ObjectType::Route, "10.0.2.0/24");
    EXPECT_FALSE(auditor.step(sw, expected, 1));
    auto result = auditor.step(sw, expected, 1);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->checked, 2u);
    EXPECT_EQ(result->mismatched, 1u);
    EXPECT_EQ(result->unexpected, 1u);
    program(sw, expected);
    result = auditor.step(sw, expected, 2);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->checked, 2u);
    EXPECT_TRUE(result->clean());
}

TEST(RouteAudit, ExtraRoutesAlsoConsumeBudget) {
    hw::FakeHwSwitch sw;
    SwitchState actual;
    put(actual, "10.0.0.0/24");
    put(actual, "10.0.1.0/24");
    program(sw, actual);
    RouteAuditor auditor(1);
    EXPECT_FALSE(auditor.step(sw, {}, 1));
    auto report = auditor.step(sw, {}, 1);
    ASSERT_TRUE(report);
    EXPECT_EQ(report->checked, 0u);
    EXPECT_EQ(report->unexpected, 2u);
    EXPECT_EQ(report->issues.size(), 1u);
    EXPECT_FALSE(report->clean());
    EXPECT_EQ(auditRoutes(sw, {}).issues.size(), 2u);
    EXPECT_EQ(sw.state(), actual);
}

}  // namespace
