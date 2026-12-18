#include "exporters/DropNetlink.h"

#include <linux/net_dropmon.h>
#include <utility>

namespace sd::exporters {
namespace {

class NetDmSource : public DropSource {
public:
    explicit NetDmSource(const std::string& netdev) : netdev_(netdev) {}

    bool next(DropRecord& out, int timeoutMs) override {
        Attrs attrs;
        return socket_.receive(NET_DM_CMD_PACKET_ALERT, timeoutMs, attrs) &&
               decodeDropAlert(std::move(attrs), netdev_, out);
    }

private:
    Genl socket_{"NET_DM", "events"};
    std::string netdev_;
};

}  // namespace

bool decodeDropAlert(Attrs attrs, const std::string& netdev, DropRecord& out) {
    if (scalar<uint16_t>(attrs[NET_DM_ATTR_ORIGIN]) != NET_DM_ORIGIN_HW) return false;
    auto frame = attrs[NET_DM_ATTR_PAYLOAD];
    if (frame.empty()) return false;

    // Linux devlink generic trap names. An LPM miss is a forwarding
    // exception, not evidence of the packet's eventual fate in the CPU.
    DropRecord record;
    auto& trap = record.detail;
    trap = attrString(attrs[NET_DM_ATTR_HW_TRAP_NAME]);
    if (trap == "ipv4_lpm_miss" || trap == "ipv6_lpm_miss")
        record.reason = "forwarding_exception";
    else if (trap == "tail_drop")
        record.reason = "buffer_full";
    else if (trap == "ingress_flow_action_drop" || trap == "egress_flow_action_drop")
        record.reason = "policy_drop";
    else
        return false;

    Attrs port;
    if (!parseAttrs(attrs[NET_DM_ATTR_IN_PORT], port)) return false;
    record.ingressPort = attrString(port[NET_DM_ATTR_PORT_NETDEV_NAME]);
    if (!netdev.empty() && netdev != record.ingressPort) return false;
    if (attrs[NET_DM_ATTR_TIMESTAMP].size() == sizeof(uint64_t))
        record.timestampNs = scalar<uint64_t>(attrs[NET_DM_ATTR_TIMESTAMP]);
    if (attrs[NET_DM_ATTR_ORIG_LEN].size() == sizeof(uint32_t)) {
        record.originalLength = scalar<uint32_t>(attrs[NET_DM_ATTR_ORIG_LEN]);
        if (*record.originalLength < frame.size()) return false;
    }
    record.header.assign(frame.begin(), frame.end());
    out = std::move(record);
    return true;
}

std::unique_ptr<DropSource> makeNetDmSource(const std::string& netdev) {
    return std::make_unique<NetDmSource>(netdev);
}

}  // namespace sd::exporters
