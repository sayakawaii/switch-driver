#include <gtest/gtest.h>

#include "core/delta.h"
#include "core/intent.h"

using namespace sd::core;

namespace {

Intent twoPathIntent() {
    Intent in;
    in.interfaces = {"Ethernet0", "Ethernet4"};
    in.neighbors[neighborKey("Ethernet0", "10.0.0.1")] = {"Ethernet0", "10.0.0.1", "00:00:00:00:00:01"};
    in.neighbors[neighborKey("Ethernet4", "10.0.0.3")] = {"Ethernet4", "10.0.0.3", "00:00:00:00:00:03"};
    RouteIntent r;
    r.respKey = r.prefix = "192.168.0.0/24";
    r.nexthops = {{"10.0.0.1", "Ethernet0"}, {"10.0.0.3", "Ethernet4"}};
    in.routes[r.prefix] = r;
    return in;
}

size_t indexOf(const StateDelta& d, ObjectType t, Op op) {
    for (size_t i = 0; i < d.size(); ++i) {
        if (d[i].type() == t && d[i].op == op) return i;
    }
    return d.size();
}

}  // namespace

TEST(Resolve, EcmpRouteUsesGroup) {
    auto s = resolve(twoPathIntent());
    const auto* r = s.find(ObjectType::Route, "192.168.0.0/24");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(std::get<Route>(*r).target, RouteTarget::NextHopGroup);
    EXPECT_EQ(s.table(ObjectType::NextHopGroup).size(), 1u);
    EXPECT_EQ(s.table(ObjectType::NextHop).size(), 2u);
}

TEST(Resolve, SingleResolvedNextHopSkipsGroup) {
    auto in = twoPathIntent();
    in.neighbors.erase(neighborKey("Ethernet4", "10.0.0.3"));
    auto s = resolve(in);
    const auto& r = std::get<Route>(*s.find(ObjectType::Route, "192.168.0.0/24"));
    EXPECT_EQ(r.target, RouteTarget::NextHop);
    EXPECT_TRUE(s.table(ObjectType::NextHopGroup).empty());
}

TEST(Resolve, NextHopOnDownPortLeavesGroup) {
    auto in = twoPathIntent();
    in.operDown = {"Ethernet4"};
    auto s = resolve(in);
    const auto& r = std::get<Route>(*s.find(ObjectType::Route, "192.168.0.0/24"));
    EXPECT_EQ(r.target, RouteTarget::NextHop);
    EXPECT_EQ(r.targetKey, neighborKey("Ethernet0", "10.0.0.1"));
    EXPECT_TRUE(s.contains(ObjectType::NextHop, neighborKey("Ethernet4", "10.0.0.3"))) << "next hop itself stays";

    in.operDown = {"Ethernet0", "Ethernet4"};
    s = resolve(in);
    EXPECT_EQ(std::get<Route>(*s.find(ObjectType::Route, "192.168.0.0/24")).target, RouteTarget::NextHopGroup)
        << "with every member down the route is left to the routing protocol";
}

TEST(Resolve, UnresolvedRouteIsLeftOut) {
    auto in = twoPathIntent();
    in.neighbors.clear();
    EXPECT_FALSE(resolve(in).contains(ObjectType::Route, "192.168.0.0/24"));
}

TEST(Resolve, ConnectedRouteWins) {
    auto in = twoPathIntent();
    in.addrs["Ethernet0|192.168.0.1/24"] = {"Ethernet0", "192.168.0.0/24", "192.168.0.1/32"};
    auto s = resolve(in);
    EXPECT_EQ(std::get<Route>(*s.find(ObjectType::Route, "192.168.0.0/24")).target, RouteTarget::Rif);
    EXPECT_EQ(std::get<Route>(*s.find(ObjectType::Route, "192.168.0.1/32")).target, RouteTarget::Cpu);
}

TEST(Delta, CreatesBottomUpRemovesTopDown) {
    auto full = resolve(twoPathIntent());
    auto add = computeDelta({}, full);
    EXPECT_LT(indexOf(add, ObjectType::Rif, Op::Create), indexOf(add, ObjectType::NextHop, Op::Create));
    EXPECT_LT(indexOf(add, ObjectType::NextHop, Op::Create), indexOf(add, ObjectType::NextHopGroup, Op::Create));
    EXPECT_LT(indexOf(add, ObjectType::NextHopGroup, Op::Create), indexOf(add, ObjectType::Route, Op::Create));

    auto del = computeDelta(full, {});
    EXPECT_LT(indexOf(del, ObjectType::Route, Op::Remove), indexOf(del, ObjectType::NextHopGroup, Op::Remove));
    EXPECT_LT(indexOf(del, ObjectType::NextHopGroup, Op::Remove), indexOf(del, ObjectType::Rif, Op::Remove));
}

TEST(Delta, PathChangeUpdatesRouteBeforeRemovingGroup) {
    auto in = twoPathIntent();
    auto before = resolve(in);
    in.neighbors.erase(neighborKey("Ethernet4", "10.0.0.3"));
    auto d = computeDelta(before, resolve(in));
    auto upd = indexOf(d, ObjectType::Route, Op::Update);
    auto rmGroup = indexOf(d, ObjectType::NextHopGroup, Op::Remove);
    ASSERT_LT(upd, d.size());
    ASSERT_LT(rmGroup, d.size());
    EXPECT_LT(upd, rmGroup);
}

TEST(Delta, NoChangeIsEmpty) {
    auto s = resolve(twoPathIntent());
    EXPECT_TRUE(computeDelta(s, s).empty());
}

TEST(Resolve, ConfiguredPortsGetHostifsAndGateRifs) {
    auto in = twoPathIntent();
    in.ports["Ethernet0"] = Port{{25, 26, 27, 28}, true, 9100};
    auto s = resolve(in);
    EXPECT_TRUE(s.contains(ObjectType::Port, "Ethernet0"));
    EXPECT_TRUE(s.contains(ObjectType::Hostif, "Ethernet0"));
    EXPECT_TRUE(s.contains(ObjectType::Rif, "Ethernet0"));
    EXPECT_FALSE(s.contains(ObjectType::Rif, "Ethernet4")) << "Ethernet4 is not in CONFIG_DB PORT";
}

TEST(Resolve, LoopbackAddressIsIp2me) {
    Intent in;
    in.loopbackAddrs["Loopback0|10.255.1.1/32"] = "10.255.1.1/32";
    auto s = resolve(in);
    const auto* r = s.find(ObjectType::Route, "10.255.1.1/32");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(std::get<Route>(*r).target, RouteTarget::Cpu);
    EXPECT_TRUE(s.table(ObjectType::Rif).empty());
}

TEST(Model, ReferencesPointToEarlierTypes) {
    // Creation order is declaration order, so every reference must point back.
    std::vector<Object> samples = {
        Hostif{"Ethernet0"},
        Neighbor{"Ethernet0", "10.0.0.1", "00:00:00:00:00:01"},
        NextHop{"Ethernet0", "10.0.0.1"},
        NextHopGroup{{"a", "b"}},
        Route{"1.0.0.0/8", RouteTarget::NextHopGroup, "a,b"},
        Route{"1.0.0.0/8", RouteTarget::Rif, "Ethernet0"},
        TrapGroup{4, "bgp"},
        Trap{"bgp", "trap", 4},
        QueueBinding{"Ethernet0", 3, "s", "w"},
        PortQos{"Ethernet0", {{"dscp_to_tc", "dscp_to_tc|X"}}, 8},
        PortSample{"Ethernet0", "4096", "8192"},
    };
    for (const auto& o : samples) {
        auto refs = refsOf(o);
        EXPECT_FALSE(refs.empty()) << toString(typeOf(o));
        for (const auto& [t, _] : refs) EXPECT_LT(static_cast<int>(t), static_cast<int>(typeOf(o))) << toString(typeOf(o));
    }
}
