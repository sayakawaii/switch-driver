#include <gtest/gtest.h>

#include "sysdb/parse.h"

using namespace sd::core;
using namespace sd::sysdb;

TEST(Parse, FpmsyncdEcmpRoute) {
    Intent in;
    EXPECT_TRUE(applyRoute(in, "192.168.0.0/24", "SET",
                           {{"protocol", "bgp"}, {"nexthop", "10.0.0.1,10.0.0.3"}, {"ifname", "Ethernet0,Ethernet4"}}));
    const auto& r = in.routes.at("192.168.0.0/24");
    EXPECT_EQ(r.nexthops.size(), 2u);
    EXPECT_EQ(r.nexthops[1].ifname, "Ethernet4");
    EXPECT_EQ(r.fields.size(), 3u);

    EXPECT_TRUE(applyRoute(in, "192.168.0.0/24", "DEL", {}));
    EXPECT_TRUE(in.routes.empty());
}

TEST(Parse, HostRouteKeyWithoutMask) {
    Intent in;
    EXPECT_TRUE(applyRoute(in, "10.1.1.1", "SET", {{"nexthop", "10.0.0.1"}, {"ifname", "Ethernet0"}}));
    ASSERT_EQ(in.routes.size(), 1u);
    EXPECT_EQ(in.routes.begin()->first, "10.1.1.1/32");
    EXPECT_EQ(in.routes.begin()->second.respKey, "10.1.1.1");
}

TEST(Parse, DirectlyConnectedAndVrfRoutesIgnored) {
    Intent in;
    EXPECT_FALSE(applyRoute(in, "10.0.0.0/31", "SET", {{"nexthop", "0.0.0.0"}, {"ifname", "Ethernet0"}}));
    EXPECT_FALSE(applyRoute(in, "Vrf-red:10.2.0.0/24", "SET", {{"nexthop", "10.0.0.1"}, {"ifname", "Ethernet0"}}));
    EXPECT_TRUE(in.routes.empty());
}

TEST(Parse, InterfaceAndAddress) {
    Intent in;
    EXPECT_TRUE(applyIntf(in, "Ethernet0", "SET", {}));
    EXPECT_TRUE(applyIntf(in, "Ethernet0:10.0.0.0/31", "SET", {{"scope", "global"}, {"family", "IPv4"}}));
    EXPECT_FALSE(applyIntf(in, "Loopback0", "SET", {}));
    ASSERT_EQ(in.addrs.size(), 1u);
    const auto& a = in.addrs.begin()->second;
    EXPECT_EQ(a.subnet, "10.0.0.0/31");
    EXPECT_EQ(a.hostPrefix, "10.0.0.0/32");
}

TEST(Parse, Ipv6NeighborKeySplitsOnFirstColon) {
    Intent in;
    EXPECT_TRUE(applyNeigh(in, "Ethernet0:fc00::1", "SET", {{"neigh", "00:11:22:33:44:01"}, {"family", "IPv6"}}));
    ASSERT_EQ(in.neighbors.size(), 1u);
    EXPECT_EQ(in.neighbors.begin()->second.ip, "fc00::1");
}
