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
