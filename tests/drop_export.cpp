#include <gtest/gtest.h>
#include <linux/net_dropmon.h>
#include <nlohmann/json.hpp>
#include <cstring>
#include <map>

#include "exporters/DropNetlink.h"
#include "exporters/Packet.h"

using namespace sd::exporters;

namespace {

using Frame = std::vector<uint8_t>;
using Json = nlohmann::json;

Frame append(Frame prefix, const Frame& payload) {
    prefix.insert(prefix.end(), payload.begin(), payload.end());
    return prefix;
}

Frame ethernet(const Frame& ip) {
    Frame h(12);
    if (ip.front() >> 4 == 4) return append(append(h, {8, 0}), ip);
    return append(append(h, {0x86, 0xdd}), ip);
}

Frame ipv4(uint8_t protocol, const Frame& payload) {
    return append({0x45, 0, 0, uint8_t(payload.size() + 20), 0, 0, 0, 0, 64, protocol, 0, 0,
                   192, 0, 2, 1, 192, 0, 2, 2}, payload);
}

Frame ipv6(uint8_t protocol, const Frame& payload) {
    return append({0x6a, 0x50, 0, 0, 0, uint8_t(payload.size()), protocol, 64,
                   0x20, 1, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
                   0x20, 1, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2}, payload);
}

Frame tcp() {
    return {0x04, 0xd2, 0, 80, 0, 0, 0, 0, 0, 0, 0, 0, 0x50, 0x12, 0, 0, 0, 0, 0, 0};
}

Frame vxlan() {
    auto inner = ethernet(ipv6(6, append(tcp(), {0xde, 0xad, 0xbe, 0xef})));
    return ethernet(ipv4(17, append({0x80, 1, 0x12, 0xb5, 0, uint8_t(16 + inner.size()), 0, 0,
                                     8, 0, 0, 0, 1, 2, 3, 0}, inner)));
}

TEST(DropExport, VxlanIncludesFlowKeysAndOnlyHeaderBytes) {
    auto d = makeDropReportEncoder();
    d->add({"Ethernet4", "policy_drop", 0, vxlan(), "ingress_flow_action_drop"});
    auto dg = d->flush();
    ASSERT_EQ(dg.size(), 1u);
    EXPECT_TRUE(d->flush().empty());
    auto j = Json::parse(dg.front());
    EXPECT_EQ(j["version"], 1);
    EXPECT_EQ(j["reason"], "policy_drop");
    EXPECT_EQ(j["ingress_port"], "Ethernet4");
    EXPECT_EQ(j["queue"], 0);
    EXPECT_EQ(j["detail"], "ingress_flow_action_drop");
    EXPECT_EQ(j["vni"], 0x010203);
    EXPECT_EQ(j["outer"]["src"], "192.0.2.1");
    EXPECT_EQ(j["outer"]["dst_port"], 4789);
    EXPECT_EQ(j["inner"]["src"], "2001:db8::1");
    EXPECT_EQ(j["inner"]["dst"], "2001:db8::2");
    EXPECT_EQ(j["inner"]["protocol"], 6);
    EXPECT_EQ(j["inner"]["tos"], 0xa5);
    EXPECT_EQ(j["inner"]["src_port"], 1234);
    EXPECT_EQ(j["inner"]["dst_port"], 80);
    EXPECT_EQ(j["inner"]["tcp_flags"], 0x12);
    EXPECT_EQ(j["header_hex"].get<std::string>().size(), 2 * (vxlan().size() - 4));
    EXPECT_EQ(j.dump().find("deadbeef"), std::string::npos);
}

TEST(DropExport, InnerDisabledRedactsBothFlowKeyAndRawHeader) {
    auto d = makeDropReportEncoder(false);
    d->add({"Ethernet0", "buffer_full", 3, vxlan()});
    auto j = Json::parse(d->flush().at(0));
    EXPECT_EQ(j["queue"], 3);
    EXPECT_FALSE(j.contains("inner"));
    EXPECT_EQ(j["header_hex"].get<std::string>().size(), 2u * (14 + 20 + 8 + 8));
    EXPECT_EQ(j.dump().find("20010db8"), std::string::npos);
}

TEST(DropExport, IpInIpAndUnknownOrMalformedRecords) {
    auto d = makeDropReportEncoder();
    auto frame = ethernet(ipv6(4, ipv4(6, tcp())));
    d->add({"Ethernet0", "forwarding_exception", {}, frame, "ipv6_lpm_miss"});
    d->add({"Ethernet0", "unrecognized", {}, frame});
    d->add({"Ethernet0", "policy_drop", {}, {2, 3}});
    auto dg = d->flush();
    ASSERT_EQ(dg.size(), 1u);
    auto j = Json::parse(dg.front());
    EXPECT_EQ(j["outer"]["dst"], "2001:db8::2");
    EXPECT_EQ(j["inner"]["dst"], "192.0.2.2");
    EXPECT_FALSE(j.contains("vni"));
    EXPECT_FALSE(j.contains("queue"));
}

TEST(Packet, VlanExtensionsFragmentsAndPadding) {
    auto frame = ethernet(ipv6(0, append({6, 0, 0, 0, 0, 0, 0, 0}, tcp())));
    frame.insert(frame.begin() + 12, {0x88, 0xa8, 0, 1, 0x81, 0, 0, 2});
    auto v6 = parsePacket(frame);
    ASSERT_TRUE(v6);
    EXPECT_EQ(v6->protocol, 6);
    EXPECT_EQ(v6->dstPort, 80);
    auto frag6 = parsePacket(ethernet(ipv6(44, append({6, 0, 0, 8, 0, 0, 0, 0}, tcp()))));
    ASSERT_TRUE(frag6);
    EXPECT_FALSE(frag6->hasPorts);
    auto frag4 = ipv4(6, tcp());
    frag4[7] = 1;
    ASSERT_FALSE(parsePacket(ethernet(frag4)).value().hasPorts);
    ASSERT_FALSE(parsePacket(ethernet(append(ipv4(6, {}), tcp()))).value().hasPorts);
    EXPECT_FALSE(parsePacket(ethernet(ipv6(0, {6, 0}))));
    auto tunnel = vxlan();
    tunnel[14 + 20 + 5] = 8;  // no bytes after UDP header, remaining bytes are padding
    EXPECT_FALSE(parseHeaders(tunnel, true).value().inner);
}

TEST(Packet, EveryVxlanTruncationIsBounded) {
    auto frame = vxlan();
    for (size_t n = 0; n <= frame.size(); ++n) {
        auto h = parseHeaders(Bytes(frame).first(n), true);
        if (n < 34) {
            EXPECT_FALSE(h);
            continue;
        }
        ASSERT_TRUE(h);
        EXPECT_LE(h->headerLength, n);
        EXPECT_EQ(bool(h->inner), n >= 50 + 14 + 40);
    }
}

TEST(DropExport, NetDmHardwareTrapMappingAndFilters) {
    uint16_t origin = NET_DM_ORIGIN_HW;
    uint32_t length = 1500;
    uint64_t timestamp = 1234567891234567890;
    auto frame = vxlan();
    nlattr portName{NLA_HDRLEN + 10, NET_DM_ATTR_PORT_NETDEV_NAME};
    Frame port(NLA_ALIGN(portName.nla_len));
    std::memcpy(port.data(), &portName, NLA_HDRLEN);
    std::memcpy(port.data() + NLA_HDRLEN, "Ethernet8", 10);
    Attrs attrs = {{NET_DM_ATTR_ORIGIN, Bytes(reinterpret_cast<const uint8_t*>(&origin), sizeof(origin))},
                   {NET_DM_ATTR_ORIG_LEN, Bytes(reinterpret_cast<const uint8_t*>(&length), sizeof(length))},
                   {NET_DM_ATTR_TIMESTAMP, Bytes(reinterpret_cast<const uint8_t*>(&timestamp), sizeof(timestamp))},
                   {NET_DM_ATTR_PAYLOAD, frame}, {NET_DM_ATTR_IN_PORT, port}};
    DropRecord r;
    for (auto [trap, reason] : std::map<std::string, std::string>{
             {"ipv4_lpm_miss", "forwarding_exception"}, {"ipv6_lpm_miss", "forwarding_exception"},
             {"tail_drop", "buffer_full"}, {"ingress_flow_action_drop", "policy_drop"},
             {"egress_flow_action_drop", "policy_drop"}}) {
        attrs[NET_DM_ATTR_HW_TRAP_NAME] = Bytes(reinterpret_cast<const uint8_t*>(trap.c_str()), trap.size() + 1);
        EXPECT_FALSE(decodeDropAlert(attrs, "Ethernet0", r));
        ASSERT_TRUE(decodeDropAlert(attrs, "Ethernet8", r));
        EXPECT_EQ(r.ingressPort, "Ethernet8");
        EXPECT_EQ(r.reason, reason);
        EXPECT_EQ(r.detail, trap);
        EXPECT_FALSE(r.queue);
        EXPECT_EQ(r.originalLength, length);
        EXPECT_EQ(r.timestampNs, timestamp);
        EXPECT_EQ(r.header, frame);
        length = 20;
        EXPECT_FALSE(decodeDropAlert(attrs, "", r));
        length = 1500;
        origin = NET_DM_ORIGIN_SW;
        EXPECT_FALSE(decodeDropAlert(attrs, "", r));
        origin = NET_DM_ORIGIN_HW;
    }
    attrs[NET_DM_ATTR_HW_TRAP_NAME] = {};
    EXPECT_FALSE(decodeDropAlert(attrs, "", r));
}

TEST(DropExport, NoAttributionFromMissingOrUnrelatedMetadata) {
    auto frame = ethernet(ipv4(6, tcp()));
    uint16_t hw = NET_DM_ORIGIN_HW;
    const char unrelated[] = "blackhole_route";
    const char known[] = "tail_drop";
    Attrs attrs{{NET_DM_ATTR_HW_TRAP_NAME, Bytes(reinterpret_cast<const uint8_t*>(unrelated), sizeof(unrelated))},
                {NET_DM_ATTR_ORIGIN, Bytes(reinterpret_cast<const uint8_t*>(&hw), sizeof(hw))},
                {NET_DM_ATTR_PAYLOAD, frame}};
    DropRecord out;
    EXPECT_FALSE(decodeDropAlert(attrs, "", out));
    attrs[NET_DM_ATTR_HW_TRAP_NAME] = Bytes(reinterpret_cast<const uint8_t*>(known), sizeof(known));
    // NET_DM may omit the input interface. An explicit filter must fail closed.
    EXPECT_FALSE(decodeDropAlert(attrs, "Ethernet0", out));
    ASSERT_TRUE(decodeDropAlert(attrs, "", out));
    EXPECT_TRUE(out.ingressPort.empty());
    EXPECT_FALSE(out.queue);
    EXPECT_FALSE(out.originalLength);
    EXPECT_FALSE(out.timestampNs);
    for (auto attr : {NET_DM_ATTR_HW_TRAP_NAME, NET_DM_ATTR_ORIGIN, NET_DM_ATTR_PAYLOAD}) {
        auto partial = attrs;
        partial.erase(attr);
        EXPECT_FALSE(decodeDropAlert(partial, "", out));
    }
    attrs[NET_DM_ATTR_IN_PORT] = Bytes(frame).first(2);
    EXPECT_FALSE(decodeDropAlert(attrs, "", out));
}

}  // namespace
