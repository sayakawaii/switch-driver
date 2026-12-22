#include <gtest/gtest.h>

#include <algorithm>

#include "hw/sai/programmers/dropmon/standard.h"
#include "hw/sai/programmers/sampling/standard.h"

using namespace sd;
using namespace sd::core;
using namespace sd::hw;

namespace {

// Substitute only SAI's C method tables. This exercises the production
// programmers, including failures a VS cannot inject on demand.
struct Calls {
    sai_object_id_t next = 100;
    std::map<sai_object_id_t, sai_object_type_t> objects;
    std::map<sai_object_id_t, std::pair<sai_object_id_t, sai_object_id_t>> ports;
    std::vector<sai_object_id_t> sessions{42};
    std::map<sai_object_id_t, std::vector<int32_t>> reasons;
    std::vector<sai_object_id_t> active;
    std::string family, group;
    sai_object_id_t trap = 0;
    sai_object_type_t failCreate = SAI_OBJECT_TYPE_NULL;
    bool failEgress = false;
    bool failUpdate = false;
    bool failBind = false;
} calls;

template <sai_object_type_t T>
sai_status_t create(sai_object_id_t* out, sai_object_id_t, uint32_t n, const sai_attribute_t* a) {
    if (calls.failCreate == T) return SAI_STATUS_NOT_SUPPORTED;
    *out = ++calls.next;
    calls.objects.emplace(*out, T);
    if constexpr (T == SAI_OBJECT_TYPE_HOSTIF) {
        EXPECT_EQ(n, 3u);
        EXPECT_EQ(a[0].value.s32, SAI_HOSTIF_TYPE_GENETLINK);
        calls.family = a[1].value.chardata;
        calls.group = a[2].value.chardata;
    } else if constexpr (T == SAI_OBJECT_TYPE_HOSTIF_TABLE_ENTRY) {
        EXPECT_EQ(n, 4u);
        EXPECT_EQ(a[0].value.s32, SAI_HOSTIF_TABLE_ENTRY_TYPE_TRAP_ID);
        calls.trap = a[1].value.oid;
        EXPECT_EQ(a[2].value.s32, SAI_HOSTIF_TABLE_ENTRY_CHANNEL_TYPE_GENETLINK);
        EXPECT_EQ(calls.objects.at(a[3].value.oid), SAI_OBJECT_TYPE_HOSTIF);
    } else if constexpr (T == SAI_OBJECT_TYPE_TAM_COLLECTOR) {
        EXPECT_TRUE(a[2].value.booldata);
        EXPECT_EQ(a[4].value.oid, calls.trap);
        EXPECT_EQ(a[5].value.u16, 256u);
    } else if constexpr (T == SAI_OBJECT_TYPE_TAM_REPORT) {
        EXPECT_EQ(a[0].value.s32, SAI_TAM_REPORT_TYPE_GENETLINK);
        EXPECT_EQ(a[2].value.u64, 1000u);
        EXPECT_EQ(a[3].value.u64, 100u);
    } else if constexpr (T == SAI_OBJECT_TYPE_TAM_EVENT) {
#if SD_TAM_FILTERS
        EXPECT_EQ(a[0].value.s32, SAI_TAM_EVENT_TYPE_PACKET_DROP);
        auto list = a[4].value.s32list;
        calls.reasons[*out].assign(list.list, list.list + list.count);
        if (a[3].value.s32 == SAI_PACKET_DROP_TYPE_BUFFER) {
            EXPECT_EQ(a[4].id, SAI_TAM_EVENT_ATTR_BUFFER_DROP_REASON);
            EXPECT_EQ(*list.list, SAI_BUFFER_DROP_REASON_ANY);
        } else {
            EXPECT_EQ(a[4].id, SAI_TAM_EVENT_ATTR_IN_DROP_REASON);
        }
#else
        ADD_FAILURE() << "must not install unfiltered TAM events";
#endif
    } else if constexpr (T == SAI_OBJECT_TYPE_TAM) {
        auto list = a[0].value.objlist;
        calls.active.assign(list.list, list.list + list.count);
        EXPECT_EQ(*a[1].value.s32list.list, SAI_TAM_BIND_POINT_TYPE_SWITCH);
    }
    return SAI_STATUS_SUCCESS;
}

sai_status_t release(sai_object_id_t oid) {
    EXPECT_EQ(calls.objects.erase(oid), 1u);
    calls.reasons.erase(oid);
    return SAI_STATUS_SUCCESS;
}

class SaiTelemetry : public ::testing::Test {
protected:
    Capabilities caps;
    SaiContext ctx{caps};
    sai_hostif_api_t host{};
    sai_samplepacket_api_t sample{};
    sai_port_api_t port{};
    sai_switch_api_t sw{};
    sai_tam_api_t tam{};

    void SetUp() override {
        calls = {};
        caps.egressSampling = true;
        caps.dropMonitor = DropMonitorMethod::Tam;
        ctx.api.hostif = &host;
        ctx.api.samplepacket = &sample;
        ctx.api.port = &port;
        ctx.api.sw = &sw;
        ctx.api.tam = &tam;
        host.create_hostif = create<SAI_OBJECT_TYPE_HOSTIF>;
        host.create_hostif_table_entry = create<SAI_OBJECT_TYPE_HOSTIF_TABLE_ENTRY>;
        host.create_hostif_user_defined_trap = create<SAI_OBJECT_TYPE_HOSTIF_USER_DEFINED_TRAP>;
        host.remove_hostif = host.remove_hostif_table_entry = host.remove_hostif_user_defined_trap = release;
        sample.create_samplepacket = create<SAI_OBJECT_TYPE_SAMPLEPACKET>;
        sample.remove_samplepacket = release;
        port.set_port_attribute = [](sai_object_id_t id, const sai_attribute_t* a) -> sai_status_t {
            if (a->id == SAI_PORT_ATTR_INGRESS_SAMPLEPACKET_ENABLE) {
                calls.ports[id].first = a->value.oid;
            } else {
                EXPECT_EQ(a->id, SAI_PORT_ATTR_EGRESS_SAMPLEPACKET_ENABLE);
                if (calls.failEgress) return SAI_STATUS_NOT_SUPPORTED;
                calls.ports[id].second = a->value.oid;
            }
            return SAI_STATUS_SUCCESS;
        };
        tam.create_tam = create<SAI_OBJECT_TYPE_TAM>;
        tam.create_tam_report = create<SAI_OBJECT_TYPE_TAM_REPORT>;
        tam.create_tam_transport = create<SAI_OBJECT_TYPE_TAM_TRANSPORT>;
        tam.create_tam_collector = create<SAI_OBJECT_TYPE_TAM_COLLECTOR>;
        tam.create_tam_event_action = create<SAI_OBJECT_TYPE_TAM_EVENT_ACTION>;
        tam.create_tam_event = create<SAI_OBJECT_TYPE_TAM_EVENT>;
        tam.remove_tam = tam.remove_tam_report = tam.remove_tam_transport = tam.remove_tam_collector =
            tam.remove_tam_event_action = tam.remove_tam_event = release;
        tam.set_tam_attribute = [](sai_object_id_t, const sai_attribute_t* a) -> sai_status_t {
            if (calls.failUpdate) return SAI_STATUS_INSUFFICIENT_RESOURCES;
            auto list = a->value.objlist;
            calls.active.assign(list.list, list.list + list.count);
            return SAI_STATUS_SUCCESS;
        };
        sw.get_switch_attribute = [](sai_object_id_t, uint32_t, sai_attribute_t* a) -> sai_status_t {
            EXPECT_EQ(a->id, SAI_SWITCH_ATTR_TAM_OBJECT_ID);
            auto& list = a->value.objlist;
            auto capacity = list.count;
            list.count = calls.sessions.size();
            if (capacity < list.count) return SAI_STATUS_BUFFER_OVERFLOW;
            std::copy(calls.sessions.begin(), calls.sessions.end(), list.list);
            return SAI_STATUS_SUCCESS;
        };
        sw.set_switch_attribute = [](sai_object_id_t, const sai_attribute_t* a) -> sai_status_t {
            if (calls.failBind) return SAI_STATUS_NOT_SUPPORTED;
            auto list = a->value.objlist;
            calls.sessions.assign(list.list, list.list + list.count);
            return SAI_STATUS_SUCCESS;
        };
    }

    void TearDown() override { EXPECT_TRUE(calls.objects.empty()); }
};

TEST_F(SaiTelemetry, PortRatesSharedChannelAndRollback) {
    StandardSamplingProgrammer p(ctx);
    Change a{Op::Create, "100", SamplePacket{100}}, b{Op::Create, "200", SamplePacket{200}};
    ASSERT_TRUE(p.create(a).isOk());
    ASSERT_TRUE(p.create(b).isOk());
    auto in = ctx.oidOf(ObjectType::SamplePacket, "100");
    auto out = ctx.oidOf(ObjectType::SamplePacket, "200");
    ctx.setOid(ObjectType::Port, "Ethernet0", 1);
    ctx.setOid(ObjectType::Port, "Ethernet4", 2);
    Change first{Op::Create, "Ethernet0", PortSample{"Ethernet0", "100", "200"}};
    Change second{Op::Create, "Ethernet4", PortSample{"Ethernet4", "100", ""}};
    EXPECT_EQ(p.create(first).code, Code::NotExecuted);
    ctx.setOid(ObjectType::Trap, "sample_packet", 7);
    caps.egressSampling = false;
    EXPECT_EQ(p.create(first).code, Code::Unimplemented);
    caps.egressSampling = true;
    calls.failCreate = SAI_OBJECT_TYPE_HOSTIF_TABLE_ENTRY;
    EXPECT_EQ(p.create(first).code, Code::Unimplemented);
    EXPECT_EQ(calls.objects.size(), 2u);
    EXPECT_TRUE(calls.ports.empty());
    calls.failCreate = SAI_OBJECT_TYPE_NULL;
    ASSERT_TRUE(p.create(first).isOk());
    ASSERT_TRUE(p.create(second).isOk());
    EXPECT_EQ(calls.objects.size(), 4u);
    EXPECT_EQ(calls.family, "psample");
    EXPECT_EQ(calls.group, "packets");
    EXPECT_EQ(calls.trap, 7u);
    EXPECT_EQ(calls.ports[1], std::make_pair(in, out));
    EXPECT_EQ(calls.ports[2].first, in);
    calls.failEgress = true;
    Change swap{Op::Update, "Ethernet0", PortSample{"Ethernet0", "200", "100"}};
    EXPECT_EQ(p.update(swap).code, Code::Unimplemented);
    EXPECT_EQ(calls.ports[1], std::make_pair(in, out));
    calls.failEgress = false;
    ASSERT_TRUE(p.update(swap).isOk());
    EXPECT_EQ(calls.ports[1], std::make_pair(out, in));
    ASSERT_TRUE(p.remove(first).isOk());
    EXPECT_EQ(calls.ports[1].first | calls.ports[1].second, 0u);
    EXPECT_EQ(calls.objects.size(), 4u);
    ASSERT_TRUE(p.remove(second).isOk());
    EXPECT_EQ(calls.objects.size(), 2u);
    ASSERT_TRUE(p.remove(a).isOk());
    ASSERT_TRUE(p.remove(b).isOk());
    ctx.api.samplepacket = nullptr;
    EXPECT_EQ(p.create(a).code, Code::Unimplemented);
    EXPECT_EQ(p.create(first).code, Code::Unimplemented);
}

#if SD_TAM_FILTERS
TEST_F(SaiTelemetry, TamFiltersReplaceAndPreserveOtherSessions) {
    StandardDropProgrammer p(ctx);
    Change c{Op::Create, "global", DropMonitor{"tam", {"forwarding_exception", "buffer_full", "policy_drop"}, true}};
    calls.sessions.resize(10, 43);  // force the binding query's overflow path
    auto other = calls.sessions;
    ASSERT_TRUE(p.create(c).isOk());
    EXPECT_EQ(calls.family, "NET_DM");
    EXPECT_EQ(calls.group, "events");
    EXPECT_EQ(calls.objects.at(calls.trap), SAI_OBJECT_TYPE_HOSTIF_USER_DEFINED_TRAP);
    EXPECT_EQ(calls.sessions.back(), ctx.oidOf(ObjectType::DropMonitor, "global"));
    ASSERT_EQ(calls.active.size(), 3u);
    EXPECT_EQ(calls.reasons.at(calls.active[0]),
              (std::vector<int32_t>{SAI_IN_DROP_REASON_LPM4_MISS, SAI_IN_DROP_REASON_LPM6_MISS}));
    EXPECT_EQ(calls.reasons.at(calls.active[1]), std::vector<int32_t>{SAI_BUFFER_DROP_REASON_ANY});
    EXPECT_EQ(calls.reasons.at(calls.active[2]), std::vector<int32_t>{SAI_IN_DROP_REASON_ACL_ANY});
    Change one{Op::Update, "global", DropMonitor{"tam", {"buffer_full"}, false}};
    ASSERT_TRUE(p.update(one).isOk());
    EXPECT_EQ(calls.reasons.size(), 1u);
    auto active = calls.active;
    calls.failUpdate = true;
    EXPECT_EQ(p.update(c).code, Code::Full);
    EXPECT_EQ(calls.active, active);
    EXPECT_EQ(calls.reasons.size(), 1u);
    calls.failBind = true;
    EXPECT_EQ(p.remove(one).code, Code::Unimplemented);
    EXPECT_NE(ctx.oidOf(ObjectType::DropMonitor, "global"), SAI_NULL_OBJECT_ID);
    calls.failBind = false;
    ASSERT_TRUE(p.remove(one).isOk());
    EXPECT_EQ(calls.sessions, other);
    EXPECT_EQ(ctx.oidOf(ObjectType::DropMonitor, "global"), SAI_NULL_OBJECT_ID);
}

TEST_F(SaiTelemetry, TamFailureUnwindsEveryStage) {
    StandardDropProgrammer p(ctx);
    Change c{Op::Create, "global", DropMonitor{"tam", {"policy_drop"}, true}};
    for (auto type : {SAI_OBJECT_TYPE_HOSTIF_USER_DEFINED_TRAP, SAI_OBJECT_TYPE_HOSTIF,
                      SAI_OBJECT_TYPE_HOSTIF_TABLE_ENTRY, SAI_OBJECT_TYPE_TAM_TRANSPORT, SAI_OBJECT_TYPE_TAM_COLLECTOR,
                      SAI_OBJECT_TYPE_TAM_REPORT, SAI_OBJECT_TYPE_TAM_EVENT_ACTION, SAI_OBJECT_TYPE_TAM_EVENT,
                      SAI_OBJECT_TYPE_TAM, SAI_OBJECT_TYPE_NULL}) {
        calls.failCreate = type;
        calls.failBind = type == SAI_OBJECT_TYPE_NULL;
        EXPECT_EQ(p.create(c).code, Code::Unimplemented);
        EXPECT_TRUE(calls.objects.empty());
        EXPECT_EQ(calls.sessions, std::vector<sai_object_id_t>{42});
    }
    ctx.api.tam = nullptr;
    EXPECT_EQ(p.create(c).code, Code::Unimplemented);
    ctx.api.tam = &tam;
    caps.dropMonitor = DropMonitorMethod::Mod;
    EXPECT_EQ(p.create(c).code, Code::Unimplemented);
}
#else
TEST_F(SaiTelemetry, MissingReasonFiltersRejectWithoutCreatingObjects) {
    StandardDropProgrammer p(ctx);
    Change c{Op::Create, "global", DropMonitor{"tam", {"buffer_full"}, true}};
    EXPECT_EQ(p.create(c).code, Code::Unimplemented);
    EXPECT_TRUE(calls.objects.empty());
    EXPECT_EQ(calls.sessions, std::vector<sai_object_id_t>{42});
}
#endif

}  // namespace
