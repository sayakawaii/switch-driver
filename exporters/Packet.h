#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace sd::exporters {

// Addresses are in wire order (first four bytes for IPv4). Scalars are in
// host order. Non-initial fragments have no transport fields.
struct IpHeader {
    uint8_t version = 0, protocol = 0, tos = 0, tcpFlags = 0;
    std::array<uint8_t, 16> src{}, dst{};
    uint16_t srcPort = 0, dstPort = 0;
    bool hasPorts = false, hasTcpFlags = false;
};

struct PacketHeaders {
    IpHeader outer;
    std::optional<IpHeader> inner;
    std::optional<uint32_t> vni;
    size_t headerLength = 0;  // captured prefix through the last decoded header
};

// Both functions take a possibly truncated Ethernet frame, including VLANs.
std::optional<IpHeader> parsePacket(std::span<const uint8_t> frame);
std::optional<PacketHeaders> parseHeaders(std::span<const uint8_t> frame, bool includeInner);

}  // namespace sd::exporters
