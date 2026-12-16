#include <gtest/gtest.h>

#include "core/FwdCore.h"
#include "hw/fake/FakeHwSwitch.h"

using namespace sd;
using namespace sd::core;

namespace {

struct Recorder : ResultSink {
    std::vector<std::pair<std::string, std::string>> installed;  // respKey, code
    std::vector<std::string> removed;

    void routeInstalled(const RouteIntent& r, const Status& st) override { installed.emplace_back(r.respKey, st.codeStr()); }
    void routeRemoved(const std::string& k) override { removed.push_back(k); }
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
