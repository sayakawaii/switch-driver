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

TEST(Parse, LoopbackAddressIsIp2meOnly) {
    Intent in;
    EXPECT_TRUE(applyIntf(in, "Loopback0:10.255.1.1/32", "SET", {{"scope", "global"}}));
    EXPECT_TRUE(in.addrs.empty());
    EXPECT_EQ(in.loopbackAddrs.at("Loopback0|10.255.1.1/32"), "10.255.1.1/32");
    EXPECT_TRUE(applyIntf(in, "Loopback0:10.255.1.1/32", "DEL", {}));
    EXPECT_TRUE(in.loopbackAddrs.empty());
}

TEST(Parse, PortTable) {
    Intent in;
    EXPECT_TRUE(applyPort(in, "Ethernet0", "SET",
                          {{"lanes", "25,26,27,28"}, {"speed", "40000"}, {"mtu", "9100"}, {"alias", "fortyGigE0/0"}}));
    const auto& p = in.ports.at("Ethernet0");
    EXPECT_EQ(p.lanes, (std::vector<uint32_t>{25, 26, 27, 28}));
    EXPECT_EQ(p.speed, 40000u);
    EXPECT_FALSE(p.adminUp);
    // portmgrd's partial update keeps lanes and speed.
    EXPECT_TRUE(applyPort(in, "Ethernet0", "SET", {{"admin_status", "up"}, {"mtu", "9000"}}));
    EXPECT_TRUE(p.adminUp);
    EXPECT_EQ(p.mtu, 9000u);
    EXPECT_EQ(p.speed, 40000u);
    EXPECT_FALSE(applyPort(in, "Ethernet4", "SET", {{"admin_status", "up"}})) << "no lanes";
    EXPECT_FALSE(applyPort(in, "PortConfigDone", "SET", {{"count", "32"}}));

    // orchagent's oper_status, as a shadow instance sees it.
    EXPECT_TRUE(applyPort(in, "Ethernet0", "SET", {{"oper_status", "down"}}));
    EXPECT_TRUE(in.operDown.count("Ethernet0"));
    EXPECT_TRUE(applyPort(in, "Ethernet0", "SET", {{"oper_status", "up"}}));
    EXPECT_FALSE(in.operDown.count("Ethernet0"));
}

TEST(Parse, CoppTableFromCoppmgrd) {
    Intent in;
    EXPECT_TRUE(applyCopp(in, "queue4_group1", "SET",
                          {{"trap_action", "trap"}, {"trap_priority", "4"}, {"queue", "4"}, {"meter_type", "packets"},
                           {"mode", "sr_tcm"}, {"cir", "600"}, {"cbs", "600"}, {"red_action", "drop"},
                           {"trap_ids", "bgp,bgpv6"}}));
    auto& g = in.copp.groups.at("queue4_group1");
    EXPECT_TRUE(g.hasPolicer);
    EXPECT_EQ(g.trapIds, (std::vector<std::string>{"bgp", "bgpv6"}));
    EXPECT_EQ(g.cir, 600u);

    // A later batch may only carry the changed field.
    EXPECT_TRUE(applyCopp(in, "queue4_group1", "SET", {{"cir", "300"}}));
    EXPECT_EQ(in.copp.groups.at("queue4_group1").cir, 300u);
    EXPECT_EQ(in.copp.groups.at("queue4_group1").queue, 4u);

    EXPECT_TRUE(applyCopp(in, "queue1_group1", "SET", {{"trap_ids", "ip2me"}, {"queue", "1"}, {"trap_action", "trap"}}));
    EXPECT_FALSE(in.copp.groups.at("queue1_group1").hasPolicer);
}

TEST(Parse, LabQosTables) {
    Intent in;
    EXPECT_TRUE(applyDscpToTc(in, "AI_ROCE", "SET", {{"26", "3"}, {"48", "6"}, {"0", "0"}}));
    EXPECT_TRUE(applyScheduler(in, "AI_DWRR", "SET", {{"type", "DWRR"}, {"weight", "50"}}));
    EXPECT_TRUE(applyScheduler(in, "AI_STRICT", "SET", {{"type", "STRICT"}}));
    EXPECT_TRUE(applyWred(in, "AI_ROCE_ECN", "SET",
                          {{"ecn", "ecn_all"}, {"wred_green_enable", "true"}, {"green_min_threshold", "2605532"},
                           {"green_max_threshold", "41688512"}, {"green_drop_probability", "100"}}));
    EXPECT_TRUE(applyQueue(in, "Ethernet0|3", "SET", {{"scheduler", "AI_DWRR"}, {"wred_profile", "AI_ROCE_ECN"}}));
    EXPECT_TRUE(applyQueue(in, "Ethernet4,Ethernet8|0-1", "SET", {{"scheduler", "[SCHEDULER|AI_DWRR]"}}));
    EXPECT_TRUE(applyPortQos(in, "Ethernet0", "SET",
                             {{"dscp_to_tc_map", "AI_ROCE"}, {"tc_to_queue_map", "AI_ROCE"}, {"pfc_enable", "3,4"},
                              {"pfcwd_sw_enable", "3"}}));

    EXPECT_EQ(in.qos.maps.at("dscp_to_tc|AI_ROCE").at(26), 3u);
    EXPECT_EQ(in.qos.schedulers.at("AI_DWRR").weight, 50u);
    EXPECT_EQ(in.qos.schedulers.at("AI_STRICT").type, "STRICT");
    const auto& w = in.qos.wred.at("AI_ROCE_ECN");
    EXPECT_TRUE(w.green.enable);
    EXPECT_FALSE(w.yellow.enable);
    EXPECT_EQ(w.green.maxThreshold, 41688512u);
    EXPECT_EQ(in.qos.queues.at("Ethernet0|3").wred, "AI_ROCE_ECN");
    EXPECT_EQ(in.qos.queues.at("Ethernet8|1").scheduler, "AI_DWRR");
    EXPECT_EQ(in.qos.queues.size(), 5u);
    EXPECT_EQ(in.qos.ports.at("Ethernet0").pfcPriorities, (std::set<uint32_t>{3, 4}));

    EXPECT_TRUE(applyQueue(in, "Ethernet4,Ethernet8|0-1", "DEL", {}));
    EXPECT_EQ(in.qos.queues.size(), 1u);
    EXPECT_FALSE(applyDscpToTc(in, "BAD", "SET", {{"x", "1"}}));
}

TEST(Parse, Ipv6NeighborKeySplitsOnFirstColon) {
    Intent in;
    EXPECT_TRUE(applyNeigh(in, "Ethernet0:fc00::1", "SET", {{"neigh", "00:11:22:33:44:01"}, {"family", "IPv6"}}));
    ASSERT_EQ(in.neighbors.size(), 1u);
    EXPECT_EQ(in.neighbors.begin()->second.ip, "fc00::1");
}
