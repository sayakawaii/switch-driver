#include "exporters/Packet.h"

#include <algorithm>
#include <netinet/in.h>

namespace sd::exporters {
namespace {

using View = std::span<const uint8_t>;

uint16_t be16(View data, size_t offset) {
    return (data[offset] << 8) | data[offset + 1];
}

struct Layer {
    IpHeader ip;
    View payload;  // excludes transport header, padding and bytes beyond IP/UDP lengths
    size_t bytes = 0;
};

// Bound every read by both the capture and the on-wire lengths. In particular,
// neither Ethernet padding nor non-initial fragments can supply a five-tuple.
std::optional<Layer> parseIp(View data, int version) {
    Layer layer;
    auto& ip = layer.ip;
    if (data.empty() || data[0] >> 4 != version) return {};
    ip.version = version;
    if (version == 4) {
        if (data.size() < 20) return {};
        size_t ihl = (data[0] & 15) * 4;
        size_t total = be16(data, 2);
        if (ihl < 20 || ihl > data.size() || ihl > total) return {};
        ip.tos = data[1];
        ip.protocol = data[9];
        std::copy_n(data.begin() + 12, 4, ip.src.begin());
        std::copy_n(data.begin() + 16, 4, ip.dst.begin());
        layer.bytes = ihl;
        if (be16(data, 6) & 0x1fff) return layer;
        data = data.first(std::min(data.size(), total)).subspan(ihl);
    } else {
        if (data.size() < 40) return {};
        ip.tos = ((data[0] & 15) << 4) | (data[1] >> 4);
        ip.protocol = data[6];
        std::copy_n(data.begin() + 8, 16, ip.src.begin());
        std::copy_n(data.begin() + 24, 16, ip.dst.begin());
        layer.bytes = 40;
        size_t length = be16(data, 4);
        data = data.subspan(40, std::min(data.size() - 40, length));
        // Bound work even for malicious chains of extension headers.
        for (int depth = 0; ; ++depth) {
            auto next = ip.protocol;
            if (next != IPPROTO_HOPOPTS && next != IPPROTO_ROUTING && next != IPPROTO_DSTOPTS &&
                next != IPPROTO_AH && next != IPPROTO_FRAGMENT) break;
            if (depth == 8 || data.size() < 8) return {};
            size_t len = (data[1] + 1) * 8;
            if (next == IPPROTO_AH) len = (data[1] + 2) * 4;
            if (next == IPPROTO_FRAGMENT) len = 8;
            if (len > data.size()) return {};
            ip.protocol = data[0];
            layer.bytes += len;
            if (next == IPPROTO_FRAGMENT && (be16(data, 2) & 0xfff8)) return layer;
            data = data.subspan(len);
        }
    }

    if (ip.protocol == IPPROTO_TCP || ip.protocol == IPPROTO_UDP || ip.protocol == IPPROTO_SCTP) {
        if (data.size() < 4) return layer;
        ip.srcPort = be16(data, 0);
        ip.dstPort = be16(data, 2);
        ip.hasPorts = true;
        if (ip.protocol == IPPROTO_UDP) {
            size_t len = data.size() >= 8 ? be16(data, 4) : 0;
            if (len >= 8) layer.payload = data.subspan(8, std::min(data.size(), len) - 8);
            layer.bytes += std::min<size_t>(data.size(), 8);
        } else if (ip.protocol == IPPROTO_TCP) {
            if (data.size() >= 14) {
                ip.tcpFlags = data[13];
                ip.hasTcpFlags = true;
            }
            // Stop at the fixed header. Options are not needed for a flow key.
            layer.bytes += std::min<size_t>(data.size(), 20);
        } else {
            layer.bytes += std::min<size_t>(data.size(), 12);
        }
    } else if (ip.protocol == IPPROTO_IPIP || ip.protocol == IPPROTO_IPV6) {
        layer.payload = data;
    }
    return layer;
}

std::optional<Layer> parseEthernet(View frame) {
    if (frame.size() < 14) return {};
    size_t offset = 14;
    auto type = be16(frame, 12);
    for (int tags = 0; tags < 2 && (type == 0x8100 || type == 0x88a8); ++tags) {
        if (frame.size() < offset + 4) return {};
        type = be16(frame, offset + 2);
        offset += 4;
    }
    if (type != 0x0800 && type != 0x86dd) return {};
    auto layer = parseIp(frame.subspan(offset), type == 0x0800 ? 4 : 6);
    if (layer) layer->bytes += offset;
    return layer;
}

}  // namespace

std::optional<IpHeader> parsePacket(std::span<const uint8_t> frame) {
    auto layer = parseEthernet(frame);
    if (!layer) return {};
    return layer->ip;
}

std::optional<PacketHeaders> parseHeaders(std::span<const uint8_t> frame, bool includeInner) {
    auto layer = parseEthernet(frame);
    if (!layer) return {};
    PacketHeaders result;
    result.outer = layer->ip;
    result.headerLength = layer->bytes;
    auto data = layer->payload;
    if (data.empty()) return result;
    std::optional<Layer> inner;
    auto proto = result.outer.protocol;
    if (proto == IPPROTO_UDP && result.outer.dstPort == 4789 &&
        data.size() >= 8 && data[0] == 0x08) {
        result.vni = (be16(data, 4) << 8) | data[6];
        result.headerLength += 8;
        if (includeInner) inner = parseEthernet(data.subspan(8));
    } else if (includeInner && (proto == IPPROTO_IPIP || proto == IPPROTO_IPV6)) {
        inner = parseIp(data, proto == IPPROTO_IPIP ? 4 : 6);
    }
    if (inner) {
        result.inner = inner->ip;
        result.headerLength += inner->bytes;
    }
    return result;
}

}  // namespace sd::exporters
