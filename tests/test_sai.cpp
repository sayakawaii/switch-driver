#include <gtest/gtest.h>

#include <cstdlib>
#include <swss/dbconnector.h>

#include "core/RouteAudit.h"
#include "core/delta.h"
#include "core/intent.h"
#include "hw/sai/SaiHwSwitch.h"

using namespace sd;
using namespace sd::core;
namespace fq = sd::features::qos;

namespace {

// libsaivs supports one switch per process, so all cases share it. Cases run
// in declaration order and each one leaves the switch empty.
hw::SaiHwSwitch* g_sai = nullptr;
Status g_initStatus;

hw::SaiHwSwitch& sai() { return *g_sai; }

class SaiEnv : public ::testing::Environment {
public:
    void SetUp() override {
        if (const auto* path = std::getenv("SD_TEST_DB_CONFIG")) swss::SonicDBConfig::initialize(path);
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

// Applies the difference between two states and checks every change succeeded.
void move(const SwitchState& from, const SwitchState& to) {
    auto d = computeDelta(from, to);
    expectAllOk(sai().apply(d), d);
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

Intent coppIntent() {
    Intent in;
    features::copp::GroupIntent bgp;
    bgp.trapIds = {"bgp", "bgpv6"};
    bgp.queue = 4;
    bgp.priority = 4;
    bgp.hasPolicer = true;
    bgp.cir = bgp.cbs = 6000;
    in.copp.groups["queue4_group1"] = bgp;
    features::copp::GroupIntent def;
    def.trapIds = {"ttl_error"};
    def.queue = 0;
    in.copp.groups["default"] = def;
    return in;
}

Intent qosIntent() {
    Intent in;
    std::map<uint32_t, uint32_t> dscp = {{0, 0}, {26, 3}, {48, 6}};
    std::map<uint32_t, uint32_t> ident;
    for (uint32_t t = 0; t < 8; ++t) ident[t] = t;
    in.qos.maps[fq::mapKey(fq::kDscpToTc, "AI_ROCE")] = dscp;
    in.qos.maps[fq::mapKey(fq::kTcToQueue, "AI_ROCE")] = ident;
    in.qos.maps[fq::mapKey(fq::kTcToPg, "AI_ROCE")] = ident;
    in.qos.maps[fq::mapKey(fq::kPfcToQueue, "AI_ROCE")] = ident;
    in.qos.schedulers["AI_DWRR"] = Scheduler{"DWRR", 50};
    in.qos.schedulers["AI_STRICT"] = Scheduler{"STRICT", 1};
    Wred w;
    w.ecn = "ecn_all";
    w.green = w.yellow = w.red = WredColor{true, 2605532, 41688512, 100};
    in.qos.wred["AI_ROCE_ECN"] = w;
    in.qos.queues["Ethernet0|0"] = {"AI_DWRR", ""};
    in.qos.queues["Ethernet0|3"] = {"AI_DWRR", "AI_ROCE_ECN"};
    in.qos.queues["Ethernet0|6"] = {"AI_STRICT", ""};
    fq::PortQosIntent p;
    p.maps = {{fq::kDscpToTc, "AI_ROCE"}, {fq::kTcToQueue, "AI_ROCE"}, {fq::kTcToPg, "AI_ROCE"},
              {fq::kPfcToQueue, "AI_ROCE"}};
    p.pfcPriorities = {3};
    in.qos.ports["Ethernet0"] = p;
    return in;
}

sai_object_id_t portAttrOid(sai_object_id_t port, sai_attr_id_t id) {
    auto a = hw::saiAttr(id);
    EXPECT_EQ(sai().context().api.port->get_port_attribute(port, 1, &a), SAI_STATUS_SUCCESS);
    return a.value.oid;
}

}  // namespace

TEST_F(Sai, PortsDiscovered) {
    EXPECT_EQ(sai().ports().size(), 32u);
    EXPECT_TRUE(sai().ports().count("Ethernet0"));
    EXPECT_TRUE(sai().ports().count("Ethernet124"));
    EXPECT_EQ(sai().capabilities().chip, "generic");
}

TEST_F(Sai, EcmpRouteLifecycle) {
    auto desired = resolve(ecmpIntent());
    move({}, desired);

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
    move(desired, shrunk);
    ASSERT_EQ(sai().routeNextHop("192.168.0.0/24", nh), SAI_STATUS_SUCCESS);
    EXPECT_EQ(nh, sai().oidOf(ObjectType::NextHop, neighborKey("Ethernet0", "10.0.0.1")));
    EXPECT_EQ(sai().oidOf(ObjectType::NextHopGroup, route.targetKey), SAI_NULL_OBJECT_ID);

    move(shrunk, {});
    EXPECT_EQ(sai().routeNextHop("192.168.0.0/24", nh), SAI_STATUS_ITEM_NOT_FOUND);
}

TEST_F(Sai, AuditKnownRoutesReadsSaiAttributesAndDetectsMissingEntries) {
    const auto expected = resolve(ecmpIntent());
    move({}, expected);
    auto report = auditRoutes(sai(), expected);
    EXPECT_EQ(report.checked, 4u);
    EXPECT_FALSE(report.enumerated);
    EXPECT_FALSE(report.clean());  // SAI cannot enumerate unexpected prefixes here.
    for (const auto& issue : report.issues) ADD_FAILURE() << issue.prefix << " " << issue.detail;

    // A CPU route uses FORWARD to the CPU port, so a drop expectation is
    // enough to isolate a packet action mismatch without an OID comparison.
    auto drop = expected;
    drop.put("10.0.0.0/32", Route{"10.0.0.0/32", RouteTarget::Drop, ""});
    // Also check the opposite direction. A real DROP may have no next hop.
    drop.put("2001:db8::/64", Route{"2001:db8::/64", RouteTarget::Cpu, ""});
    report = auditRoutes(sai(), drop);
    EXPECT_EQ(report.mismatched, 2u);
    EXPECT_EQ(report.unknown, 0u);

    // Change the actual next hop while leaving the NHG and original
    // programmed snapshot in place. The audit must call SAI GET.
    auto actual = expected;
    const std::string prefix = "192.168.0.0/24";
    actual.put(prefix, Route{prefix, RouteTarget::NextHop, neighborKey("Ethernet0", "10.0.0.1")});
    actual.erase(ObjectType::Route, "2001:db8::/64");
    move(expected, actual);
    report = auditRoutes(sai(), expected);
    EXPECT_EQ(report.mismatched, 1u);
    EXPECT_EQ(report.missing, 1u);
    EXPECT_EQ(report.unknown, 0u);

    move(actual, expected);
    report = auditRoutes(sai(), expected);
    EXPECT_TRUE(report.issues.empty());
    move(expected, {});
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

TEST_F(Sai, CoppLifecycle) {
    auto desired = resolve(coppIntent());
    move({}, desired);
    auto& api = sai().context().api;

    auto group = sai().oidOf(ObjectType::TrapGroup, "queue4_group1");
    auto policer = sai().oidOf(ObjectType::Policer, "queue4_group1");
    ASSERT_NE(group, SAI_NULL_OBJECT_ID);
    auto a = hw::saiAttr(SAI_HOSTIF_TRAP_GROUP_ATTR_POLICER);
    ASSERT_EQ(api.hostif->get_hostif_trap_group_attribute(group, 1, &a), SAI_STATUS_SUCCESS);
    EXPECT_EQ(a.value.oid, policer);
    a = hw::saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_GROUP);
    ASSERT_EQ(api.hostif->get_hostif_trap_attribute(sai().oidOf(ObjectType::Trap, "bgpv6"), 1, &a), SAI_STATUS_SUCCESS);
    EXPECT_EQ(a.value.oid, group);
    EXPECT_EQ(sai().oidOf(ObjectType::TrapGroup, "default"), sai().context().defaultTrapGroup);

    // Rate change from flow control: the policer is updated in place.
    auto in = coppIntent();
    in.copp.groups["queue4_group1"].cir = 3000;
    auto slower = resolve(in);
    move(desired, slower);
    a = hw::saiAttr(SAI_POLICER_ATTR_CIR);
    ASSERT_EQ(api.policer->get_policer_attribute(policer, 1, &a), SAI_STATUS_SUCCESS);
    EXPECT_EQ(a.value.u64, 3000u);

    // Changing the meter type needs a new policer.
    in.copp.groups["queue4_group1"].meterType = "bytes";
    auto d = computeDelta(slower, resolve(in));
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(sai().apply(d).results[0].code, Code::Unimplemented);

    move(slower, {});
    EXPECT_EQ(sai().oidOf(ObjectType::Trap, "bgp"), SAI_NULL_OBJECT_ID);
}

TEST_F(Sai, UnknownTrapIdIsFatal) {
    Intent in;
    features::copp::GroupIntent g;
    g.trapIds = {"no_such_trap"};
    in.copp.groups["g"] = g;
    auto desired = resolve(in);
    auto d = computeDelta({}, desired);
    auto r = sai().apply(d);
    ASSERT_EQ(r.results.size(), 2u);
    EXPECT_TRUE(r.results[0].isOk());
    EXPECT_EQ(r.results[1].code, Code::InvalidParam);
    SwitchState groupOnly;
    groupOnly.put("g", *desired.find(ObjectType::TrapGroup, "g"));
    move(groupOnly, {});
}

TEST_F(Sai, QosLifecycle) {
    auto desired = resolve(qosIntent());
    move({}, desired);
    auto& ctx = sai().context();
    sai_object_id_t port, queue3;
    ASSERT_TRUE(ctx.port("Ethernet0", port).isOk());
    ASSERT_TRUE(ctx.queue(port, 3, queue3).isOk());

    EXPECT_EQ(portAttrOid(port, SAI_PORT_ATTR_QOS_DSCP_TO_TC_MAP), sai().oidOf(ObjectType::QosMap, "dscp_to_tc|AI_ROCE"));
    EXPECT_EQ(portAttrOid(port, SAI_PORT_ATTR_QOS_PFC_PRIORITY_TO_QUEUE_MAP),
              sai().oidOf(ObjectType::QosMap, "pfc_to_queue|AI_ROCE"));
    auto pfc = hw::saiAttr(SAI_PORT_ATTR_PRIORITY_FLOW_CONTROL);
    ASSERT_EQ(ctx.api.port->get_port_attribute(port, 1, &pfc), SAI_STATUS_SUCCESS);
    EXPECT_EQ(pfc.value.u8, 1u << 3);
    auto q = hw::saiAttr(SAI_QUEUE_ATTR_WRED_PROFILE_ID);
    ASSERT_EQ(ctx.api.queue->get_queue_attribute(queue3, 1, &q), SAI_STATUS_SUCCESS);
    EXPECT_EQ(q.value.oid, sai().oidOf(ObjectType::Wred, "AI_ROCE_ECN"));
    q = hw::saiAttr(SAI_QUEUE_ATTR_SCHEDULER_PROFILE_ID);
    ASSERT_EQ(ctx.api.queue->get_queue_attribute(queue3, 1, &q), SAI_STATUS_SUCCESS);
    EXPECT_EQ(q.value.oid, sai().oidOf(ObjectType::Scheduler, "AI_DWRR"));

    // Profile and map contents change in place.
    auto in = qosIntent();
    in.qos.schedulers["AI_DWRR"].weight = 30;
    in.qos.maps[fq::mapKey(fq::kDscpToTc, "AI_ROCE")][46] = 5;
    in.qos.wred["AI_ROCE_ECN"].green.minThreshold = 1000000;
    in.qos.ports["Ethernet0"].pfcPriorities = {3, 4};
    auto changed = resolve(in);
    move(desired, changed);
    ASSERT_EQ(ctx.api.port->get_port_attribute(port, 1, &pfc), SAI_STATUS_SUCCESS);
    EXPECT_EQ(pfc.value.u8, (1u << 3) | (1u << 4));

    hw::QueueStats stats;
    auto st = sai().queueStats("Ethernet0", 3, stats);
    EXPECT_TRUE(st.isOk()) << st.message;

    move(changed, {});
    EXPECT_EQ(portAttrOid(port, SAI_PORT_ATTR_QOS_DSCP_TO_TC_MAP), SAI_NULL_OBJECT_ID);
    ASSERT_EQ(ctx.api.queue->get_queue_attribute(queue3, 1, &q), SAI_STATUS_SUCCESS);
    EXPECT_EQ(q.value.oid, SAI_NULL_OBJECT_ID);
}

TEST_F(Sai, SampleProfileAndUnsupportedDropMonitor) {
    SwitchState profiles;
    profiles.put("4096", SamplePacket{4096});
    move({}, profiles);
    auto profile = sai().oidOf(ObjectType::SamplePacket, "4096");
    ASSERT_NE(profile, SAI_NULL_OBJECT_ID);
    auto rate = hw::saiAttr(SAI_SAMPLEPACKET_ATTR_SAMPLE_RATE);
    ASSERT_EQ(sai().context().api.samplepacket->get_samplepacket_attribute(profile, 1, &rate), SAI_STATUS_SUCCESS);
    EXPECT_EQ(rate.value.u32, 4096u);
    move(profiles, {});
    EXPECT_EQ(sai().oidOf(ObjectType::SamplePacket, "4096"), SAI_NULL_OBJECT_ID);
    auto r = sai().apply({{Op::Create, "global", DropMonitor{"mod", {}, true}}});
    EXPECT_EQ(r.results.at(0).code, Code::Unimplemented);
    for (const auto* chip : {"th5", "th6"}) {
        auto sampling = hw::makeProgrammer("sampling", chip, sai().context());
        auto drops = hw::makeProgrammer("dropmon", chip, sai().context());
        ASSERT_TRUE(sampling && drops);
        EXPECT_EQ(sampling->create({Op::Create, "4096", SamplePacket{4096}}).code, Code::Unimplemented);
        EXPECT_EQ(drops->create({Op::Create, "global", DropMonitor{"mod", {"policy_drop"}, true}}).code,
                  Code::Unimplemented);
    }
}

TEST_F(Sai, TomahawkQosAddsOnlyTheFastEcnHook) {
    auto th5 = hw::makeProgrammer("qos", "th5", sai().context());
    ASSERT_NE(th5, nullptr);
    Wred w;
    w.ecn = "ecn_all";
    w.green = WredColor{true, 1000, 2000, 100};
    Change plain{Op::Create, "w", w};
    EXPECT_TRUE(th5->create(plain).isOk()) << "standard WRED still works";
    EXPECT_TRUE(th5->remove({Op::Remove, "w", w}).isOk());

    w.fastMark = true;
    auto st = th5->create({Op::Create, "w", w});
    EXPECT_EQ(st.code, Code::Unimplemented);
    EXPECT_NE(st.message.find("placeholder"), std::string::npos);
    EXPECT_EQ(hw::makeProgrammer("qos", "th7", sai().context()), nullptr);
}

TEST_F(Sai, PortsBindByLanesAndGetHostifs) {
    Intent in;
    in.ports["Ethernet4"] = Port{{5, 6, 7, 8}, true, 9100};
    in.interfaces = {"Ethernet4"};
    auto desired = resolve(in);
    move({}, desired);

    auto& ctx = sai().context();
    sai_object_id_t port;
    ASSERT_TRUE(ctx.port("Ethernet4", port).isOk());
    EXPECT_EQ(ctx.port("Ethernet0", port).code, Code::NotExecuted) << "only configured ports resolve once any is bound";
    ASSERT_TRUE(ctx.port("Ethernet4", port).isOk());
    auto admin = hw::saiAttr(SAI_PORT_ATTR_ADMIN_STATE);
    ASSERT_EQ(ctx.api.port->get_port_attribute(port, 1, &admin), SAI_STATUS_SUCCESS);
    EXPECT_TRUE(admin.value.booldata);
    auto hostif = sai().oidOf(ObjectType::Hostif, "Ethernet4");
    ASSERT_NE(hostif, SAI_NULL_OBJECT_ID);
    auto name = hw::saiAttr(SAI_HOSTIF_ATTR_NAME);
    ASSERT_EQ(ctx.api.hostif->get_hostif_attribute(hostif, 1, &name), SAI_STATUS_SUCCESS);
    EXPECT_STREQ(name.value.chardata, "Ethernet4");
    EXPECT_NE(sai().oidOf(ObjectType::Rif, "Ethernet4"), SAI_NULL_OBJECT_ID);

    // Lanes of two different ports do not bind.
    StateDelta bad{{Op::Create, "EthernetX", Port{{8, 9}, true, 9100}}};
    EXPECT_EQ(sai().apply(bad).results[0].code, Code::InvalidParam);

    in.ports["Ethernet4"].adminUp = false;
    auto down = resolve(in);
    move(desired, down);
    ASSERT_EQ(ctx.api.port->get_port_attribute(port, 1, &admin), SAI_STATUS_SUCCESS);
    EXPECT_FALSE(admin.value.booldata);

    // Lanes no hardware port owns: the port is created, and removed with its Port object.
    in.ports["Ethernet1000"] = Port{{1001, 1002, 1003, 1004}, true, 9100, 40000};
    auto extra = resolve(in);
    move(down, extra);
    sai_object_id_t created;
    ASSERT_TRUE(ctx.port("Ethernet1000", created).isOk());
    auto speed = hw::saiAttr(SAI_PORT_ATTR_SPEED);
    ASSERT_EQ(ctx.api.port->get_port_attribute(created, 1, &speed), SAI_STATUS_SUCCESS);
    EXPECT_EQ(speed.value.u32, 40000u);
    EXPECT_NE(sai().oidOf(ObjectType::Hostif, "Ethernet1000"), SAI_NULL_OBJECT_ID);

    move(extra, down);
    EXPECT_EQ(ctx.port("Ethernet1000", created).code, Code::NotExecuted);
    move(down, extra);
    sai_object_id_t again;
    ASSERT_TRUE(ctx.port("Ethernet1000", again).isOk());
    if (ctx.api.port->get_port_attribute(created, 1, &speed) == SAI_STATUS_SUCCESS) {
        EXPECT_EQ(again, created) << "a port the SAI did not let go is reused for the same lanes";
    }

    move(extra, {});
    auto ports = sai().ports();
    ports.erase("Ethernet1000");
    EXPECT_EQ(ports.size(), 32u) << "default names are back once nothing is bound";
}
