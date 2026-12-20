#include <gtest/gtest.h>
#include <swss/dbconnector.h>

#include <cstdlib>
#include <string>

#include "core/FwdCore.h"
#include "hw/fake/FakeHwSwitch.h"
#include "sysdb/ResultWriter.h"

using namespace sd;
using namespace sd::core;

namespace {
std::string field(swss::DBConnector& db, const std::string& name, const std::string& key) {
    auto value = db.hget(name, key);
    return value ? *value : "";
}

TEST(FeedbackBatch, MiddleFailureIsVisibleWithoutBlockingFollowingBatchesAndOldWriterCannotPublish) {
    const char* path = std::getenv("SD_TEST_DB_CONFIG");
    ASSERT_NE(path, nullptr) << "use the isolated CTest Redis fixture";
    swss::SonicDBConfig::initialize(path);
    swss::DBConnector db("APPL_STATE_DB", 0);
    hw::FakeHwSwitch hw;
    sysdb::ResultWriter writer(db);
    FwdCore core(hw, &writer);
    auto& intent = core.intent();
    intent.interfaces = {"Ethernet0"};
    const std::string ip = "10.0.0.1";
    intent.neighbors[neighborKey("Ethernet0", ip)] = {"Ethernet0", ip, "00:00:00:00:00:01"};
    // All suffixes have three digits so the deterministic map order is also
    // the numeric order. Route 142 is the 42nd of 105.
    for (int i = 101; i <= 205; ++i) {
        const std::string p = "192.0.2." + std::to_string(i) + "/32";
        auto& r = intent.routes[p];
        r.prefix = r.respKey = p;
        r.nexthops = {{ip, "Ethernet0"}};
        r.fields = {{"nexthop", ip}, {"ifname", "Ethernet0"}};
    }
    const std::string prefix = "192.0.2.142/32";
    const std::string name = "SD_ROUTE_FEEDBACK:" + prefix;
    const std::string progress = "SD_ROUTE_PROGRESS";
    hw.failOnce(ObjectType::Route, prefix, Status::error(Code::Full, "injected table full"));
    core.reconcile();
    EXPECT_EQ(field(db, progress, "sequence"), "105");
    EXPECT_EQ(field(db, progress, "batches"), "2");
    EXPECT_EQ(field(db, name, "phase"), "failed");
    EXPECT_EQ(field(db, name, "sequence"), "42");
    EXPECT_EQ(field(db, name, "code"), "SWSS_RC_FULL");
    EXPECT_EQ(field(db, "SD_ROUTE_FEEDBACK:192.0.2.143/32", "phase"), "ready");
    EXPECT_EQ(field(db, "SD_ROUTE_FEEDBACK:192.0.2.205/32", "phase"), "ready");
    EXPECT_EQ(hw.state().table(ObjectType::Route).size(), 104u);
    const auto generation = field(db, name, "generation");
    core.reconcile();
    EXPECT_EQ(field(db, name, "phase"), "ready");
    EXPECT_EQ(field(db, name, "generation"), generation);
    EXPECT_EQ(field(db, progress, "sequence"), "106");
    EXPECT_EQ(field(db, progress, "batches"), "3");
    core.reconcile();
    EXPECT_EQ(field(db, progress, "sequence"), "106");  // identical state is silent
    const auto firstEpoch = field(db, progress, "epoch");
    sysdb::ResultWriter successor(db);
    EXPECT_NE(field(db, progress, "epoch"), firstEpoch);
    EXPECT_THROW(writer.heartbeat(), std::runtime_error);
    intent.routes.erase(prefix);
    EXPECT_THROW(core.reconcile(), std::runtime_error);
    EXPECT_EQ(field(db, progress, "sequence"), "0");
    EXPECT_EQ(field(db, name, "epoch"), firstEpoch);
    EXPECT_NO_THROW(successor.heartbeat());
}
}  // namespace
