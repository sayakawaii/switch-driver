#include <gtest/gtest.h>

#include "core/FwdCore.h"
#include "core/dump.h"
#include "hw/fake/FakeHwSwitch.h"
#include "sysdb/parse.h"

using namespace sd;
using namespace sd::core;

TEST(Telemetry, SamplingReadsFullRowsAndRejectsInvalidUpdatesAtomically) {
    Intent in;
    EXPECT_TRUE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "32"}, {"egress_rate", "128"}}));
    for (auto bad : {"-1", "4294967296", "12x", "", " 3", "0.5"}) {
        EXPECT_FALSE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "8"}, {"egress_rate", bad}}));
    }
    EXPECT_EQ(in.sampling.ports.at("Ethernet0").ingressRate, 32u);
    EXPECT_EQ(in.sampling.ports.at("Ethernet0").egressRate, 128u);
    EXPECT_FALSE(sysdb::applySampling(in, "eth0", "SET", {{"ingress_rate", "2"}}));
    EXPECT_TRUE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "1"}}));
    EXPECT_EQ(in.sampling.ports.at("Ethernet0").egressRate, 0u);
    EXPECT_TRUE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "0"}}));
    EXPECT_TRUE(in.sampling.ports.empty());
}

TEST(Telemetry, SamplingWaitsForPortAndCoppAndReleasesSharedProfiles) {
    hw::Capabilities caps;
    caps.egressSampling = true;
    hw::FakeHwSwitch fake(caps);
    FwdCore driver(fake, nullptr);
    auto& in = driver.intent();
    ASSERT_TRUE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "64"}, {"egress_rate", "256"}}));
    ASSERT_TRUE(sysdb::applySampling(in, "Ethernet4", "SET", {{"ingress_rate", "64"}}));
    driver.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::PortSample).empty());
    in.ports["Ethernet0"] = Port{{1}};
    driver.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::PortSample).empty());
    auto& copp = in.copp.groups["samples"];
    copp.trapIds = {"sample_packet"};
    copp.action = "copy";
    driver.reconcile();
    EXPECT_EQ(fake.state().table(ObjectType::PortSample).size(), 1u);
    in.ports["Ethernet4"] = Port{{2}};
    driver.reconcile();
    EXPECT_EQ(fake.state().table(ObjectType::PortSample).size(), 2u);
    EXPECT_EQ(fake.state().table(ObjectType::SamplePacket).size(), 2u);
    EXPECT_TRUE(sysdb::applySampling(in, "Ethernet0", "SET", {{"ingress_rate", "128"}}));
    driver.reconcile();
    EXPECT_TRUE(fake.state().contains(ObjectType::SamplePacket, "64"));
    EXPECT_TRUE(fake.state().contains(ObjectType::SamplePacket, "128"));
    EXPECT_FALSE(fake.state().contains(ObjectType::SamplePacket, "256"));
    in.ports.erase("Ethernet4");
    driver.reconcile();
    EXPECT_FALSE(fake.state().contains(ObjectType::SamplePacket, "64"));
    copp.action = "drop";
    driver.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::SamplePacket).empty());
    copp.action = "copy";
    driver.reconcile();
    EXPECT_TRUE(fake.state().contains(ObjectType::PortSample, "Ethernet0"));
    ASSERT_TRUE(sysdb::applySampling(in, "Ethernet0", "DEL", {}));
    driver.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::PortSample).empty());
    EXPECT_FALSE(driver.hasPending());
    EXPECT_EQ(fake.state(), driver.programmed());
}

TEST(Telemetry, DropPolicyValidatesAndUpdatesOnFake) {
    hw::Capabilities caps;
    caps.dropMonitor = hw::DropMonitorMethod::Tam;
    hw::FakeHwSwitch fake(caps);
    FwdCore driver(fake, nullptr);
    auto& in = driver.intent();
    ASSERT_TRUE(sysdb::applyDropMonitor(in, "global", "SET",
        {{"enabled", "true"}, {"classes", "forwarding_exception,buffer_full,policy_drop"}}));
    driver.reconcile();
    ASSERT_TRUE(fake.state().contains(ObjectType::DropMonitor, "global"));
    const auto& dm = std::get<DropMonitor>(*fake.state().find(ObjectType::DropMonitor, "global"));
    EXPECT_EQ(dm.method, "tam");
    EXPECT_EQ(dm.classes.size(), 3u);
    EXPECT_TRUE(dm.innerHeaders);
    for (auto bad : {"", "acl", "policy_drop,", "policy_drop,,buffer_full"}) {
        EXPECT_FALSE(sysdb::applyDropMonitor(in, "global", "SET", {{"enabled", "true"}, {"classes", bad}}));
    }
    EXPECT_FALSE(sysdb::applyDropMonitor(in, "global", "SET", {{"enabled", "true"}}));
    EXPECT_FALSE(sysdb::applyDropMonitor(in, "global", "SET", {{"enabled", "yes"}}));
    EXPECT_EQ(in.dropmon.classes.size(), 3u);
    EXPECT_TRUE(sysdb::applyDropMonitor(in, "global", "SET",
        {{"enabled", "true"}, {"inner_headers", "false"}, {"classes", "buffer_full"}}));
    driver.reconcile();
    EXPECT_FALSE(std::get<DropMonitor>(*fake.state().find(ObjectType::DropMonitor, "global")).innerHeaders);
    EXPECT_TRUE(sysdb::applyDropMonitor(in, "global", "DEL", {}));
    driver.reconcile();
    EXPECT_TRUE(fake.state().table(ObjectType::DropMonitor).empty());
    EXPECT_FALSE(driver.hasPending());
}
