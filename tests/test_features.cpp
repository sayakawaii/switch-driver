#include <gtest/gtest.h>

#include "core/FwdCore.h"
#include "core/dump.h"
#include "hw/fake/FakeHwSwitch.h"

using namespace sd;
using namespace sd::core;
namespace fq = sd::features::qos;

namespace {

features::copp::GroupIntent group(std::vector<std::string> traps, uint32_t queue, uint64_t cir) {
    features::copp::GroupIntent g;
    g.trapIds = std::move(traps);
    g.queue = queue;
    g.priority = queue;
    if (cir) {
        g.hasPolicer = true;
        g.cir = g.cbs = cir;
    }
    return g;
}

// The RoCE QoS profile from sonic-fabric-lab's lib/qos.py, for one port.
fq::Intent roceQos(const std::string& port) {
    fq::Intent q;
    std::map<uint32_t, uint32_t> dscp;
    for (uint32_t d = 0; d < 64; ++d) dscp[d] = 0;
    dscp[26] = 3;
    dscp[48] = 6;
    q.maps[fq::mapKey(fq::kDscpToTc, "AI_ROCE")] = dscp;
    std::map<uint32_t, uint32_t> ident;
    for (uint32_t t = 0; t < 8; ++t) ident[t] = t;
    q.maps[fq::mapKey(fq::kTcToQueue, "AI_ROCE")] = ident;
    q.maps[fq::mapKey(fq::kPfcToQueue, "AI_ROCE")] = ident;
    q.schedulers["AI_DWRR"] = Scheduler{"DWRR", 50};
    q.schedulers["AI_STRICT"] = Scheduler{"STRICT", 1};
    Wred w;
    w.ecn = "ecn_all";
    w.green = w.yellow = w.red = WredColor{true, 2605532, 41688512, 100};
    q.wred["AI_ROCE_ECN"] = w;
    q.queues[port + "|0"] = {"AI_DWRR", ""};
    q.queues[port + "|3"] = {"AI_DWRR", "AI_ROCE_ECN"};
    q.queues[port + "|6"] = {"AI_STRICT", ""};
    fq::PortQosIntent p;
    p.maps = {{fq::kDscpToTc, "AI_ROCE"}, {fq::kTcToQueue, "AI_ROCE"}, {fq::kPfcToQueue, "AI_ROCE"}};
    p.pfcPriorities = {3};
    q.ports[port] = p;
    return q;
}

}  // namespace

TEST(Copp, GroupsBecomePolicerGroupAndTraps) {
    features::copp::Intent in;
    in.groups["queue4_group1"] = group({"bgp", "bgpv6", "lacp"}, 4, 6000);
    in.groups["default"] = group({}, 0, 0);
    SwitchState s;
    features::copp::resolve(in, {}, s);
    EXPECT_TRUE(s.contains(ObjectType::Policer, "queue4_group1"));
    EXPECT_FALSE(s.contains(ObjectType::Policer, "default"));
    EXPECT_EQ(std::get<TrapGroup>(*s.find(ObjectType::TrapGroup, "queue4_group1")).policer, "queue4_group1");
    EXPECT_EQ(s.table(ObjectType::Trap).size(), 4u);
    EXPECT_EQ(std::get<Trap>(*s.find(ObjectType::Trap, "bgpv6")).group, "queue4_group1");
    const auto& ttl = std::get<Trap>(*s.find(ObjectType::Trap, "ttl_error"));
    EXPECT_EQ(ttl, (Trap{"default", "trap", 1})) << "default TTL error trap, as copporch installs it";
}

TEST(Copp, ChipLimitsAreApplied) {
    hw::Capabilities caps;
    caps.cpuQueues = 4;
    caps.maxPolicers = 1;
    features::copp::Intent in;
    in.groups["a"] = group({"arp_req"}, 1, 100);
    in.groups["b"] = group({"lldp"}, 2, 100);
    in.groups["c"] = group({"bgp"}, 7, 0);
    SwitchState s;
    features::copp::resolve(in, caps, s);
    EXPECT_EQ(s.table(ObjectType::Policer).size(), 1u);
    EXPECT_FALSE(s.contains(ObjectType::TrapGroup, "b")) << "over the policer limit";
    EXPECT_FALSE(s.contains(ObjectType::TrapGroup, "c")) << "queue 7 does not exist";
}

TEST(Qos, RoceProfileResolves) {
    SwitchState s;
    fq::resolve(roceQos("Ethernet0"), {}, s);
    EXPECT_EQ(s.table(ObjectType::QosMap).size(), 3u);
    EXPECT_EQ(s.table(ObjectType::QueueBinding).size(), 3u);
    const auto& pq = std::get<PortQos>(*s.find(ObjectType::PortQos, "Ethernet0"));
    EXPECT_EQ(pq.pfcMask, 1u << 3);
    EXPECT_EQ(pq.maps.at(fq::kDscpToTc), "dscp_to_tc|AI_ROCE");
    EXPECT_EQ(std::get<QosMap>(*s.find(ObjectType::QosMap, "dscp_to_tc|AI_ROCE")).entries.at(26), 3u);
}

TEST(Qos, BindingWaitsForItsProfile) {
    auto q = roceQos("Ethernet0");
    q.wred.clear();
    q.maps.erase(fq::mapKey(fq::kPfcToQueue, "AI_ROCE"));
    SwitchState s;
    fq::resolve(q, {}, s);
    EXPECT_FALSE(s.contains(ObjectType::QueueBinding, "Ethernet0|3"));
    EXPECT_TRUE(s.contains(ObjectType::QueueBinding, "Ethernet0|0"));
    EXPECT_FALSE(s.contains(ObjectType::PortQos, "Ethernet0"));
}

TEST(Qos, QueuesAndFastEcnFollowCapabilities) {
    auto q = roceQos("Ethernet0");
    q.wred["AI_ROCE_ECN"].fastMark = true;
    hw::Capabilities caps;
    caps.queuesPerPort = 4;
    SwitchState s;
    fq::resolve(q, caps, s);
    EXPECT_FALSE(s.contains(ObjectType::QueueBinding, "Ethernet0|6"));
    EXPECT_FALSE(std::get<Wred>(*s.find(ObjectType::Wred, "AI_ROCE_ECN")).fastMark);

    caps.ecnMark = hw::EcnMark::Fast;
    SwitchState fast;
    fq::resolve(q, caps, fast);
    EXPECT_TRUE(std::get<Wred>(*fast.find(ObjectType::Wred, "AI_ROCE_ECN")).fastMark);
}

TEST(Sampling, EgressNeedsCapability) {
    features::sampling::Intent in;
    in.ports["Ethernet0"] = {4096, 8192};
    SwitchState plain;
    features::sampling::resolve(in, {}, plain);
    EXPECT_EQ(std::get<PortSample>(*plain.find(ObjectType::PortSample, "Ethernet0")).egress, "");
    EXPECT_EQ(plain.table(ObjectType::SamplePacket).size(), 1u);

    hw::Capabilities caps;
    caps.egressSampling = true;
    SwitchState full;
    features::sampling::resolve(in, caps, full);
    EXPECT_EQ(std::get<PortSample>(*full.find(ObjectType::PortSample, "Ethernet0")).egress, "8192");
}

TEST(DropMonitor, OnlyOnChipsThatHaveIt) {
    features::dropmon::Intent in;
    in.enabled = true;
    in.classes = {features::dropmon::DropClass::BufferFull, features::dropmon::DropClass::ForwardingException};
    SwitchState none;
    features::dropmon::resolve(in, {}, none);
    EXPECT_TRUE(none.table(ObjectType::DropMonitor).empty());

    hw::Capabilities caps;
    caps.dropMonitor = hw::DropMonitorMethod::Mod;
    SwitchState mod;
    features::dropmon::resolve(in, caps, mod);
    const auto& dm = std::get<DropMonitor>(*mod.find(ObjectType::DropMonitor, "global"));
    EXPECT_EQ(dm.method, "mod");
    EXPECT_EQ(dm.classes, (std::vector<std::string>{"forwarding_exception", "buffer_full"}));
}

TEST(Features, CoppAndQosLifecycleOnFake) {
    hw::FakeHwSwitch fake;
    FwdCore core(fake, nullptr);
    auto& in = core.intent();
    in.copp.groups["queue4_group1"] = group({"bgp", "bgpv6"}, 4, 6000);
    in.qos = roceQos("Ethernet0");
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_EQ(core.programmed(), fake.state());
    EXPECT_EQ(fake.state().table(ObjectType::Trap).size(), 2u);
    EXPECT_EQ(fake.state().table(ObjectType::QueueBinding).size(), 3u);

    // Flow control rewrites the rate: an in-place policer update.
    in.copp.groups["queue4_group1"].cir = 3000;
    core.reconcile();
    EXPECT_EQ(std::get<Policer>(*fake.state().find(ObjectType::Policer, "queue4_group1")).cir, 3000u);

    // Dropping the policer updates the group before removing the policer.
    in.copp.groups["queue4_group1"].hasPolicer = false;
    in.qos.queues.erase("Ethernet0|3");
    in.qos.wred.clear();
    core.reconcile();
    EXPECT_FALSE(core.hasPending());
    EXPECT_TRUE(fake.state().table(ObjectType::Policer).empty());
    EXPECT_TRUE(fake.state().table(ObjectType::Wred).empty());

    in.copp.groups.clear();
    in.qos = {};
    core.reconcile();
    EXPECT_EQ(fake.state().size(), 0u);
}

TEST(Features, JsonDumpHasEveryType) {
    Intent in;
    in.qos = roceQos("Ethernet0");
    auto json = toJson(resolve(in));
    EXPECT_NE(json.find("\"queue\""), std::string::npos);
    EXPECT_NE(json.find("\"Ethernet0|3\""), std::string::npos);
    EXPECT_NE(json.find("\"drop_monitor\""), std::string::npos);
}
