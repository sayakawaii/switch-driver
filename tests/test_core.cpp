#include <gtest/gtest.h>

#include <algorithm>

#include "core/FwdCore.h"
#include "hw/fake/FakeHwSwitch.h"

using namespace sd;
using namespace sd::core;

namespace {

struct Recorder : ResultSink {
    std::vector<std::pair<std::string, std::string>> installed;  // respKey, code
    std::vector<std::string> removed;
    std::vector<std::vector<RouteFeedback>> batches;

    void routeInstalled(const RouteIntent& r, const Status& st) override { installed.emplace_back(r.respKey, st.codeStr()); }
    void routeRemoved(const std::string& k) override { removed.push_back(k); }
    void routeFeedback(const std::vector<RouteFeedback>& batch) override { batches.push_back(batch); }
};

void addRoute(Intent& in, const std::string& prefix, std::vector<NextHopRef> nhs) {
    RouteIntent r;
    r.respKey = r.prefix = prefix;
    r.nexthops = std::move(nhs);
    in.routes[prefix] = r;
}

class CoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto& in = core.intent();
        in.interfaces = {"Ethernet0", "Ethernet4"};
        in.neighbors[neighborKey("Ethernet0", "10.0.0.1")] = {"Ethernet0", "10.0.0.1", "00:00:00:00:00:01"};
        in.neighbors[neighborKey("Ethernet4", "10.0.0.3")] = {"Ethernet4", "10.0.0.3", "00:00:00:00:00:03"};
    }

    hw::FakeHwSwitch fake;
    Recorder rec;
    FwdCore core{fake, &rec};
};

}  // namespace

TEST_F(CoreTest, EcmpRouteInstallsAndRemovesCleanly) {
    addRoute(core.intent(), "192.168.0.0/24", {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_EQ(fake.state().table(ObjectType::NextHopGroup).size(), 1u);
    ASSERT_EQ(rec.installed.size(), 1u);
    EXPECT_EQ(rec.installed[0].second, "SWSS_RC_SUCCESS");

    core.intent().routes.clear();
    core.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::Route).empty());
    EXPECT_TRUE(fake.state().table(ObjectType::NextHopGroup).empty());
    EXPECT_EQ(rec.removed, std::vector<std::string>{"192.168.0.0/24"});
    EXPECT_EQ(core.programmed(), fake.state());
}

TEST_F(CoreTest, NeighborLossShrinksGroupToSingleNextHop) {
    addRoute(core.intent(), "192.168.0.0/24", {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    core.intent().neighbors.erase(neighborKey("Ethernet4", "10.0.0.3"));
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_TRUE(fake.state().table(ObjectType::NextHopGroup).empty());
    const auto& r = std::get<Route>(*fake.state().find(ObjectType::Route, "192.168.0.0/24"));
    EXPECT_EQ(r.target, RouteTarget::NextHop);
    EXPECT_EQ(rec.installed.size(), 2u);
}

TEST_F(CoreTest, TableFullFailsOneRouteWithoutBlockingOthers) {
    fake.setCapacity(ObjectType::Route, 1);
    addRoute(core.intent(), "192.168.1.0/24", {{"10.0.0.1", "Ethernet0"}});
    addRoute(core.intent(), "192.168.2.0/24", {{"10.0.0.3", "Ethernet4"}});
    core.reconcile();

    EXPECT_TRUE(core.hasPending());
    EXPECT_EQ(fake.state().table(ObjectType::Route).size(), 1u);
    ASSERT_EQ(rec.installed.size(), 2u);
    EXPECT_EQ(rec.installed[0], std::make_pair(std::string("192.168.1.0/24"), std::string("SWSS_RC_SUCCESS")));
    EXPECT_EQ(rec.installed[1], std::make_pair(std::string("192.168.2.0/24"), std::string("SWSS_RC_FULL")));

    core.reconcile();
    EXPECT_EQ(rec.installed.size(), 2u) << "failure is reported once, not on every retry";

    fake.clearCapacity(ObjectType::Route);
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_EQ(fake.state().table(ObjectType::Route).size(), 2u);
    EXPECT_EQ(rec.installed.back(), std::make_pair(std::string("192.168.2.0/24"), std::string("SWSS_RC_SUCCESS")));
}

TEST_F(CoreTest, FatalErrorIsParkedUntilIntentChanges) {
    addRoute(core.intent(), "192.168.1.0/24", {{"10.0.0.1", "Ethernet0"}});
    fake.failOnce(ObjectType::Route, "192.168.1.0/24", Status::error(Code::InvalidParam, "bad"));
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    auto calls = fake.applyCalls();
    core.reconcile();
    EXPECT_EQ(fake.applyCalls(), calls) << "parked object is not retried";

    addRoute(core.intent(), "192.168.1.0/24", {{"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    EXPECT_TRUE(fake.state().contains(ObjectType::Route, "192.168.1.0/24"));
}

TEST_F(CoreTest, InterfaceRemovalTearsDownDependents) {
    addRoute(core.intent(), "192.168.0.0/24", {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    core.intent().interfaces.erase("Ethernet4");
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_FALSE(fake.state().contains(ObjectType::Rif, "Ethernet4"));
    EXPECT_EQ(core.programmed(), fake.state());
}

TEST_F(CoreTest, LastNeighborLossAndRecoveryUseTheSameIntentGeneration) {
    const std::string prefix = "192.168.1.0/24";
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}});
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 1u);
    const auto initial = rec.batches.back().at(0);
    EXPECT_EQ(initial.phase, RoutePhase::Ready);

    auto neighbors = core.intent().neighbors;
    core.intent().neighbors.clear();
    core.reconcile();
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 2u);
    const auto& lost = rec.batches.back().at(0);
    EXPECT_EQ(lost.generation, initial.generation);
    EXPECT_EQ(lost.phase, RoutePhase::Pending);
    EXPECT_FALSE(lost.programmed);
    EXPECT_EQ(lost.active, 0u);
    EXPECT_EQ(lost.requested, 1u);
    EXPECT_EQ(rec.installed.back().second, "SWSS_RC_NOT_EXECUTED");
    EXPECT_TRUE(rec.removed.empty());

    core.intent().neighbors = neighbors;
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 3u);
    const auto& recovered = rec.batches.back().at(0);
    EXPECT_EQ(recovered.phase, RoutePhase::Ready);
    EXPECT_EQ(recovered.generation, initial.generation);
    EXPECT_TRUE(recovered.programmed);
    EXPECT_EQ(rec.installed.back().second, "SWSS_RC_SUCCESS");
}

TEST_F(CoreTest, DegradedEcmpAndAllLinksDownDoNotLookFullyReady) {
    const std::string prefix = "192.168.0.0/24";
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.intent().operDown = {"Ethernet4"};
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 1u);
    const auto first = rec.batches.back().at(0);
    EXPECT_EQ(first.phase, RoutePhase::Degraded);
    EXPECT_EQ(first.requested, 2u);
    EXPECT_EQ(first.active, 1u);
    EXPECT_TRUE(first.programmed);
    EXPECT_TRUE(first.status.isOk());  // fpmsyncd can use a single available path

    core.intent().operDown.clear();
    core.reconcile();
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Ready);
    EXPECT_EQ(rec.batches.back().at(0).active, 2u);
    auto calls = fake.applyCalls();
    core.intent().operDown = {"Ethernet0", "Ethernet4"};
    core.reconcile();
    EXPECT_EQ(fake.applyCalls(), calls) << "resolve retains the group when all links are down";
    const auto& down = rec.batches.back().at(0);
    EXPECT_EQ(down.generation, first.generation);
    EXPECT_TRUE(down.programmed);
    EXPECT_EQ(down.active, 0u);
    EXPECT_EQ(down.phase, RoutePhase::Pending);
    EXPECT_FALSE(down.status.isOk());
}

TEST_F(CoreTest, AdminDownInvalidatesAPathBeforeOperNotificationAndWaitsForSuccessfulReenable) {
    const std::string prefix = "192.168.0.0/24";
    auto& in = core.intent();
    in.ports["Ethernet0"] = Port{{1, 2, 3, 4}, true};
    addRoute(in, prefix, {{"10.0.0.1", "Ethernet0"}});
    core.reconcile();
    ASSERT_EQ(rec.batches.back()[0].phase, RoutePhase::Ready);
    auto generation = rec.batches.back()[0].generation;
    in.ports["Ethernet0"].adminUp = false;
    core.reconcile();
    EXPECT_EQ(rec.batches.back()[0].active, 0u);
    EXPECT_EQ(rec.batches.back()[0].phase, RoutePhase::Pending);
    in.ports["Ethernet0"].adminUp = true;
    fake.failOnce(ObjectType::Port, "Ethernet0", Status::error(Code::Full, "retry port"));
    core.reconcile();
    EXPECT_EQ(rec.batches.back()[0].phase, RoutePhase::Pending);
    core.reconcile();
    EXPECT_EQ(rec.batches.back()[0].phase, RoutePhase::Ready);
    EXPECT_EQ(rec.batches.back()[0].generation, generation);
}

TEST_F(CoreTest, AStaleNeighborInTheProgrammedGroupCannotBeTreatedAsSafeDegradation) {
    const std::string prefix = "192.168.0.0/24";
    const auto key = neighborKey("Ethernet4", "10.0.0.3");
    auto& in = core.intent();
    addRoute(in, prefix, {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    in.neighbors.at(key).mac = "00:00:00:00:00:05";
    fake.failOnce(ObjectType::Neighbor, key, Status::error(Code::Full, "retry neighbor"));
    core.reconcile();
    const auto stale = rec.batches.back()[0];
    EXPECT_EQ(stale.active, 1u);
    EXPECT_EQ(stale.phase, RoutePhase::Pending);
    EXPECT_EQ(stale.status.code, Code::NotExecuted);
    core.reconcile();
    EXPECT_EQ(rec.batches.back()[0].phase, RoutePhase::Ready);
    EXPECT_EQ(rec.batches.back()[0].active, 2u);
}

TEST_F(CoreTest, FailedUpdateKeepsPreviouslyAcceptedGroupAndItsDependencies) {
    const std::string prefix = "192.168.0.0/24";
    const auto member = neighborKey("Ethernet4", "10.0.0.3");
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.reconcile();
    const auto before = fake.state();

    // The route replacement and deletion of its old group appear in one delta.
    core.intent().neighbors.erase(member);
    fake.failOnce(ObjectType::Route, prefix, Status::error(Code::InvalidParam, "rejected update"));
    core.reconcile();
    EXPECT_EQ(fake.state(), before);
    EXPECT_FALSE(core.hasPending());
    auto calls = fake.applyCalls();
    core.reconcile();
    EXPECT_EQ(fake.applyCalls(), calls);
    EXPECT_EQ(fake.state(), before);
    EXPECT_EQ(core.programmed(), before);
    ASSERT_EQ(rec.batches.size(), 2u);
    const auto& failed = rec.batches.back().at(0);
    EXPECT_EQ(failed.phase, RoutePhase::Failed);
    EXPECT_TRUE(failed.programmed);
    EXPECT_EQ(failed.active, 1u);  // stale neighbor is not usable
    EXPECT_EQ(failed.status.code, Code::InvalidParam);

    core.intent().routes.clear();
    core.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::NextHopGroup).empty());
    EXPECT_FALSE(fake.state().contains(ObjectType::NextHop, member));
    EXPECT_FALSE(fake.state().contains(ObjectType::Neighbor, member));
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Removed);
}

TEST_F(CoreTest, DeleteFailureRetriesWithOneGenerationAndNoFalseSuccess) {
    const std::string prefix = "192.168.0.0/24";
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}});
    core.reconcile();
    core.intent().routes.clear();
    for (int i = 0; i < 2; ++i) {
        fake.failOnce(ObjectType::Route, prefix, Status::error(Code::Internal, "busy"));
        core.reconcile();
        EXPECT_TRUE(core.hasPending());
        EXPECT_TRUE(fake.state().contains(ObjectType::Route, prefix));
        EXPECT_TRUE(rec.removed.empty());
    }
    ASSERT_EQ(rec.batches.size(), 2u);
    const auto failed = rec.batches.back().at(0);
    EXPECT_EQ(failed.phase, RoutePhase::DeleteFailed);
    EXPECT_TRUE(failed.programmed);
    EXPECT_EQ(failed.status.code, Code::Internal);
    EXPECT_EQ(rec.installed.back().second, "SWSS_RC_INTERNAL");

    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_EQ(rec.removed, std::vector<std::string>{prefix});
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Removed);
    EXPECT_EQ(rec.batches.back().at(0).generation, failed.generation);
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}});
    core.reconcile();
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Ready);
    EXPECT_GT(rec.batches.back().at(0).generation, failed.generation);
}

TEST_F(CoreTest, MixedBatchDoesNotHideOneFailureOrBlockOtherRoutes) {
    // Equal-width keys sort in numerical order, including the 42nd operation.
    for (int i = 101; i <= 200; ++i) {
        addRoute(core.intent(), "192.168." + std::to_string(i) + ".0/24", {{"10.0.0.1", "Ethernet0"}});
    }
    const std::string failedKey = "192.168.142.0/24";
    fake.failOnce(ObjectType::Route, failedKey, Status::error(Code::Full, "table full"));
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 1u);
    const auto& batch = rec.batches[0];
    ASSERT_EQ(batch.size(), 100u);
    EXPECT_EQ(std::count_if(batch.begin(), batch.end(), [](const auto& f) { return f.phase == RoutePhase::Ready; }),
              99);
    EXPECT_EQ(batch[41].prefix, failedKey);
    EXPECT_EQ(batch[41].phase, RoutePhase::Failed);
    EXPECT_FALSE(batch[41].programmed);
    const auto generation = batch[41].generation;
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 2u);
    ASSERT_EQ(rec.batches.back().size(), 1u);
    const auto& recovered = rec.batches.back()[0];
    EXPECT_EQ(recovered.prefix, failedKey);
    EXPECT_EQ(recovered.generation, generation);
    EXPECT_EQ(recovered.phase, RoutePhase::Ready);
}

TEST_F(CoreTest, SameTargetNewRequestAndDependencyChangesAreNotDeduplicated) {
    const std::string prefix = "192.168.0.0/24";
    addRoute(core.intent(), prefix, {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}});
    core.intent().operDown.insert("Ethernet4");
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 1u);
    const auto generation = rec.batches.front().at(0).generation;
    core.intent().operDown = {"Ethernet0"};
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 2u);
    EXPECT_EQ(rec.batches.back().at(0).generation, generation);
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Degraded);
    auto calls = fake.applyCalls();
    core.intent().routes[prefix].fields.emplace_back("protocol", "bgp");
    core.reconcile();
    EXPECT_EQ(fake.applyCalls(), calls);
    ASSERT_EQ(rec.batches.size(), 3u);
    EXPECT_GT(rec.batches.back().at(0).generation, generation);
}

TEST_F(CoreTest, AnIntentionalBlackholeIsReadyButAnUnresolvedRouteIsNot) {
    const std::string prefix = "192.168.0.0/24";
    addRoute(core.intent(), prefix, {{"10.0.0.9", "Ethernet0"}});
    core.reconcile();
    ASSERT_EQ(rec.batches.size(), 1u);
    EXPECT_EQ(rec.batches.back().at(0).phase, RoutePhase::Pending);
    EXPECT_FALSE(rec.batches.back().at(0).programmed);
    EXPECT_FALSE(rec.batches.back().at(0).status.isOk());
    core.intent().routes[prefix].blackhole = true;
    core.reconcile();
    const auto& drop = rec.batches.back().at(0);
    EXPECT_EQ(drop.phase, RoutePhase::Ready);
    EXPECT_TRUE(drop.programmed);
    EXPECT_EQ(drop.requested, 0u);
    EXPECT_EQ(drop.active, 0u);
}
