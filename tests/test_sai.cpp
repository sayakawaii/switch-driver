#include <gtest/gtest.h>

#include "core/delta.h"
#include "core/intent.h"
#include "hw/sai/SaiHwSwitch.h"

using namespace sd;
using namespace sd::core;

namespace {

// libsaivs supports one switch per process, so all cases share it.
hw::SaiHwSwitch* g_sai = nullptr;
Status g_initStatus;

hw::SaiHwSwitch& sai() { return *g_sai; }

class SaiEnv : public ::testing::Environment {
public:
    void SetUp() override {
        hw::SaiConfig cfg;
        cfg.profile = {{"SAI_VS_SWITCH_TYPE", "SAI_VS_SWITCH_TYPE_BCM56850"},
                       {"SAI_VS_HOSTIF_USE_TAP_DEVICE", "false"}};
        g_sai = new hw::SaiHwSwitch(cfg);
        g_initStatus = g_sai->init();
    }
};

const auto* g_env = ::testing::AddGlobalTestEnvironment(new SaiEnv);

class Sai : public ::testing::Test {
protected:
    void SetUp() override { ASSERT_TRUE(g_initStatus.isOk()) << g_initStatus.message; }
};

void expectAllOk(const hw::ApplyResult& r, const StateDelta& d) {
    ASSERT_EQ(r.results.size(), d.size());
    for (size_t i = 0; i < d.size(); ++i) {
        EXPECT_TRUE(r.results[i].isOk()) << toString(d[i].op) << " " << toString(d[i].type()) << " " << d[i].key
                                         << ": " << r.results[i].message;
    }
}

Intent ecmpIntent() {
    Intent in;
    in.interfaces = {"Ethernet0", "Ethernet4"};
    in.addrs["Ethernet0|10.0.0.0/31"] = {"Ethernet0", "10.0.0.0/31", "10.0.0.0/32"};
    in.neighbors[neighborKey("Ethernet0", "10.0.0.1")] = {"Ethernet0", "10.0.0.1", "00:00:00:00:00:01"};
    in.neighbors[neighborKey("Ethernet4", "10.0.0.3")] = {"Ethernet4", "10.0.0.3", "00:00:00:00:00:03"};
    RouteIntent r;
    r.respKey = r.prefix = "192.168.0.0/24";
    r.nexthops = {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}};
    in.routes[r.prefix] = r;
    RouteIntent v6;
    v6.respKey = v6.prefix = "2001:db8::/64";
    v6.blackhole = true;
    in.routes[v6.prefix] = v6;
    return in;
}

}  // namespace

TEST_F(Sai, PortsDiscovered) {
    EXPECT_EQ(sai().ports().size(), 32u);
    EXPECT_TRUE(sai().ports().count("Ethernet0"));
    EXPECT_TRUE(sai().ports().count("Ethernet124"));
}

TEST_F(Sai, EcmpRouteLifecycle) {
    auto desired = resolve(ecmpIntent());
    auto add = computeDelta({}, desired);
    expectAllOk(sai().apply(add), add);

    const auto& route = std::get<Route>(*desired.find(ObjectType::Route, "192.168.0.0/24"));
    sai_object_id_t nh = SAI_NULL_OBJECT_ID;
    ASSERT_EQ(sai().routeNextHop("192.168.0.0/24", nh), SAI_STATUS_SUCCESS);
    EXPECT_EQ(nh, sai().oidOf(ObjectType::NextHopGroup, route.targetKey));
    uint32_t members = 0;
    ASSERT_EQ(sai().groupMemberCount(route.targetKey, members), SAI_STATUS_SUCCESS);
    EXPECT_EQ(members, 2u);

    // Losing one neighbor moves the route to a single next hop and frees the group.
    auto in = ecmpIntent();
    in.neighbors.erase(neighborKey("Ethernet4", "10.0.0.3"));
    auto shrunk = resolve(in);
    auto change = computeDelta(desired, shrunk);
    expectAllOk(sai().apply(change), change);
    ASSERT_EQ(sai().routeNextHop("192.168.0.0/24", nh), SAI_STATUS_SUCCESS);
    EXPECT_EQ(nh, sai().oidOf(ObjectType::NextHop, neighborKey("Ethernet0", "10.0.0.1")));
    EXPECT_EQ(sai().oidOf(ObjectType::NextHopGroup, route.targetKey), SAI_NULL_OBJECT_ID);

    auto del = computeDelta(shrunk, {});
    expectAllOk(sai().apply(del), del);
    EXPECT_EQ(sai().routeNextHop("192.168.0.0/24", nh), SAI_STATUS_ITEM_NOT_FOUND);
}

TEST_F(Sai, MissingDependencyIsNotExecuted) {
    StateDelta d{{Op::Create, "192.168.9.0/24", Route{"192.168.9.0/24", RouteTarget::NextHop, "Ethernet0|10.9.9.9"}}};
    auto r = sai().apply(d);
    ASSERT_EQ(r.results.size(), 1u);
    EXPECT_EQ(r.results[0].code, Code::NotExecuted);
}

TEST_F(Sai, UnknownPortIsFatal) {
    StateDelta d{{Op::Create, "Ethernet999", Rif{"Ethernet999"}}};
    auto r = sai().apply(d);
    EXPECT_EQ(r.results[0].code, Code::InvalidParam);
    EXPECT_FALSE(r.results[0].retryable());
}
