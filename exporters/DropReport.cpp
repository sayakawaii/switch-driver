#include "exporters/DropSource.h"

#include <arpa/inet.h>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

#include "exporters/Packet.h"

namespace sd::exporters {
namespace {

using Json = nlohmann::json;

Json flow(const IpHeader& ip) {
    auto address = [&](const auto& bytes) {
        char buf[INET6_ADDRSTRLEN]{};
        inet_ntop(ip.version == 4 ? AF_INET : AF_INET6, bytes.data(), buf, sizeof(buf));
        return std::string(buf);
    };
    Json result = {{"version", ip.version}, {"src", address(ip.src)}, {"dst", address(ip.dst)},
                   {"protocol", ip.protocol}, {"tos", ip.tos}};
    if (ip.hasPorts) {
        result["src_port"] = ip.srcPort;
        result["dst_port"] = ip.dstPort;
        if (ip.hasTcpFlags) result["tcp_flags"] = ip.tcpFlags;
    }
    return result;
}

std::string hex(std::span<const uint8_t> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (auto b : bytes) {
        result += digits[b >> 4];
        result += digits[b & 15];
    }
    return result;
}

class DropReport : public DropEncoder {
public:
    explicit DropReport(bool includeInner) : includeInner_(includeInner) {}

    void add(const DropRecord& r) override {
        if (r.reason != "forwarding_exception" && r.reason != "buffer_full" && r.reason != "policy_drop")
            return;
        auto parsed = parseHeaders(r.header, includeInner_);
        if (!parsed) return;
        Json report = {{"version", 1}, {"reason", r.reason}, {"ingress_port", r.ingressPort},
                       {"outer", flow(parsed->outer)}};
        if (r.queue) report["queue"] = *r.queue;
        if (!r.detail.empty()) report["detail"] = r.detail;
        if (r.timestampNs) report["timestamp_ns"] = *r.timestampNs;
        if (r.originalLength) report["original_length"] = *r.originalLength;
        if (parsed->vni) report["vni"] = *parsed->vni;
        if (parsed->inner) report["inner"] = flow(*parsed->inner);

        // Never copy the full capture: it can include payload and, when
        // includeInner_ is false, headers the operator chose to suppress.
        constexpr size_t maxHeader = 256;
        size_t bytes = std::min(maxHeader, parsed->headerLength);
        report["header_hex"] = hex(std::span(r.header).first(bytes));
        if (bytes < parsed->headerLength) report["header_truncated"] = true;
        auto text = report.dump(-1, ' ', false, Json::error_handler_t::replace);
        pending_.emplace_back(text.begin(), text.end());
    }

    std::vector<std::vector<uint8_t>> flush() override {
        return std::exchange(pending_, {});
    }

private:
    bool includeInner_;
    std::vector<std::vector<uint8_t>> pending_;
};

}  // namespace

std::unique_ptr<DropEncoder> makeDropReportEncoder(bool includeInnerHeaders) {
    return std::make_unique<DropReport>(includeInnerHeaders);
}

}  // namespace sd::exporters
