#include <gtest/gtest.h>
#include <linux/netlink.h>
#include <linux/psample.h>

#include "exporters/netstream_psample.h"

using namespace sd::exporters;

namespace {

using Packet = std::vector<uint8_t>;

const Packet v4 = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0,
    0x45, 0xb8, 0, 28, 0, 0, 0, 0, 64, 17, 0, 0,
    192, 0, 2, 1, 198, 51, 100, 7, 0x04, 0xd2, 0, 53, 0, 8, 0, 0,
};

const Packet v6 = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x81, 0, 0, 30, 0x86, 0xdd,
    0x60, 0, 0, 0, 0, 28, 60, 64,  // Destination Options, then TCP
    0x20, 1, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
    0x20, 1, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
    6, 0, 0, 0, 0, 0, 0, 0,
    0x01, 0xbb, 0x04, 0xd2, 0, 0, 0, 0, 0, 0, 0, 0, 0x50, 0x12, 0, 0, 0, 0, 0, 0,
};

uint32_t number(const Packet& bytes, size_t pos = 0, size_t length = 0) {
    if (!length) length = bytes.size();
    uint32_t value = 0;
    for (size_t i = 0; i < length; ++i) value = (value << 8) | bytes.at(pos + i);
    return value;
}

// Decode via the transmitted template, independent of field order.
void checkRecord(const Packet& wire, bool ipv6, bool egress, uint32_t sequence) {
    ASSERT_GE(wire.size(), 28u);
    EXPECT_EQ(number(wire, 0, 2), 9u);
    EXPECT_EQ(number(wire, 2, 2), 2u);
    EXPECT_EQ(number(wire, 12, 4), sequence);
    EXPECT_EQ(number(wire, 16, 4), 0x12345678u);
    EXPECT_EQ(number(wire, 20, 2), 0u);
    auto data = 20 + number(wire, 22, 2);
    EXPECT_EQ(data, 28 + 4 * number(wire, 26, 2));
    ASSERT_GE(wire.size(), data + 4);
    EXPECT_EQ(number(wire, 24, 2), ipv6 ? 257u : 256u);
    EXPECT_EQ(number(wire, data, 2), number(wire, 24, 2));
    EXPECT_EQ(data + number(wire, data + 2, 2), wire.size());
    EXPECT_EQ(wire.size() % 4, 0u);
    std::map<uint16_t, Packet> fields;
    auto pos = data + 4;
    for (size_t at = 28; at < data; at += 4) {
        auto type = number(wire, at, 2);
        auto len = number(wire, at + 2, 2);
        ASSERT_LE(pos + len, wire.size());
        fields[type] = Packet(wire.begin() + pos, wire.begin() + pos + len);
        pos += len;
    }
    ASSERT_LT(wire.size() - pos, 4u);
    for (; pos < wire.size(); ++pos) EXPECT_EQ(wire[pos], 0);
    EXPECT_EQ(number(fields[60]), ipv6 ? 6u : 4u);
    EXPECT_EQ(number(fields[61]), unsigned(egress));
    EXPECT_EQ(number(fields[4]), ipv6 ? 6u : 17u);
    EXPECT_EQ(number(fields[5]), ipv6 ? 0u : 0xb8u);
    EXPECT_EQ(number(fields[7]), ipv6 ? 443u : 1234u);
    EXPECT_EQ(number(fields[11]), ipv6 ? 1234u : 53u);
    EXPECT_EQ(number(fields[6]), ipv6 ? 0x12u : 0u);
    EXPECT_EQ(number(fields[34]), 4096u);
    EXPECT_EQ(number(fields[2]), 1u);
    EXPECT_EQ(number(fields[1]), 1500u);
    EXPECT_EQ(number(fields[10]), 70000u);
    EXPECT_EQ(number(fields[14]), 9u);
    EXPECT_EQ(number(fields[22]), number(wire, 4, 4));
    EXPECT_EQ(number(fields[21]), number(wire, 4, 4));
    if (ipv6) {
        EXPECT_EQ(fields[27], Packet(v6.begin() + 26, v6.begin() + 42));
        EXPECT_EQ(fields[28], Packet(v6.begin() + 42, v6.begin() + 58));
    } else {
        EXPECT_EQ(fields[8], (Packet{192, 0, 2, 1}));
        EXPECT_EQ(fields[12], (Packet{198, 51, 100, 7}));
    }
}

template <typename T>
Bytes native(const T& value) {
    return {reinterpret_cast<const uint8_t*>(&value), sizeof(value)};
}

}  // namespace

TEST(NetStream, BothFamiliesAndDirectionsWithFreshTemplates) {
    auto enc = makeNetStreamV9Encoder(0x12345678);
    for (unsigned direction = 0; direction < 2; ++direction) {
        for (const Packet* p : {&v4, &v6})
            enc->add({"", "", 4096, 1500, *p, bool(direction), 70000, 9});
        auto packets = enc->flush();
        ASSERT_EQ(packets.size(), 2u);
        checkRecord(packets[0], false, direction, direction * 2);
        checkRecord(packets[1], true, direction, direction * 2 + 1);
        EXPECT_TRUE(enc->flush().empty());
    }
}

TEST(NetStream, InvalidSamplesDoNotCreateRecordsOrAdvanceSequence) {
    auto enc = makeNetStreamV9Encoder(0x12345678);
    enc->add({"", "", 0, 1500, v4});
    enc->add({"", "", 4096, 16, v6});
    enc->add({"", "", 4096, 1500, {0, 1, 2}});
    enc->add({"", "", 4096, 1500, v4, false, 70000, 9});
    auto packets = enc->flush();
    ASSERT_EQ(packets.size(), 1u);
    checkRecord(packets.front(), false, false, 0);
}

TEST(Psample, GroupFilterAndDirectionWhenBothInterfacesPresent) {
    uint16_t iif = 1, oif = 2;
    uint32_t group = 1, length = 1500, rate = 512;
    Attrs attrs{{PSAMPLE_ATTR_IIFINDEX, native(iif)}, {PSAMPLE_ATTR_OIFINDEX, native(oif)},
                {PSAMPLE_ATTR_SAMPLE_GROUP, native(group)}, {PSAMPLE_ATTR_DATA, v4},
                {PSAMPLE_ATTR_SAMPLE_RATE, native(rate)}, {PSAMPLE_ATTR_ORIGSIZE, native(length)}};
    SampledPacket out;
    ASSERT_TRUE(decodePsample(attrs, {}, out));
    EXPECT_FALSE(out.egress);
    EXPECT_EQ(out.ingressIfindex, 1u);
    EXPECT_EQ(out.egressIfindex, 2u);
    EXPECT_EQ(out.sampleRate, rate);
    EXPECT_EQ(out.originalLength, length);
    EXPECT_EQ(out.header, v4);
    group = 2;
    EXPECT_FALSE(decodePsample(attrs, 1, out));
    ASSERT_TRUE(decodePsample(attrs, 2, out));
    EXPECT_TRUE(out.egress);
    group = 99;
    EXPECT_FALSE(decodePsample(attrs, {}, out));
    attrs.erase(PSAMPLE_ATTR_IIFINDEX);
    ASSERT_TRUE(decodePsample(attrs, 99, out));
    EXPECT_TRUE(out.egress);
    attrs.erase(PSAMPLE_ATTR_SAMPLE_RATE);
    EXPECT_FALSE(decodePsample(attrs, {}, out));
    EXPECT_THROW(makePsampleSource("42oops"), std::invalid_argument);
}

TEST(GenericNetlink, ChecksLengthsAndMasksAttributeFlags) {
    nlattr header{6, NLA_F_NESTED | 17};
    Packet bytes(native(header).begin(), native(header).end());
    bytes.insert(bytes.end(), {8, 9, 0, 0});
    Attrs attrs;
    ASSERT_TRUE(parseAttrs(bytes, attrs));
    ASSERT_EQ(attrs.at(17).size(), 2u);
    EXPECT_EQ(attrs.at(17)[0], 8);
    EXPECT_FALSE(parseAttrs(Bytes(bytes).first(7), attrs));  // missing alignment
    EXPECT_FALSE(parseAttrs(Bytes(bytes).first(2), attrs));
    bytes[0] = bytes[1] = 0;
    EXPECT_FALSE(parseAttrs(bytes, attrs));
}
