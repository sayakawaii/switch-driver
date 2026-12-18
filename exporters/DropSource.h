#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sd::exporters {

// One dropped packet report, chip-agnostic. The reason is mapped from the
// chip's drop code by the source.
struct DropRecord {
    std::string ingressPort;
    std::string reason;  // forwarding_exception | buffer_full | policy_drop
    std::optional<uint32_t> queue;  // unknown is distinct from queue zero
    std::vector<uint8_t> header;   // Ethernet frame, possibly truncated
    std::string detail{};          // original trap name if available
    std::optional<uint64_t> timestampNs{};
    std::optional<uint32_t> originalLength{};
};

// A platform can supply records via Linux NET_DM or another adapter.
class DropSource {
public:
    virtual ~DropSource() = default;
    virtual bool next(DropRecord& out, int timeoutMs) = 0;
};

class DropEncoder {
public:
    virtual ~DropEncoder() = default;
    virtual void add(const DropRecord& r) = 0;
    virtual std::vector<std::vector<uint8_t>> flush() = 0;
};

// Subscribe to hardware packet alerts. An empty netdev accepts all interfaces.
// The platform owns trap setup and packet-mode activation.
std::unique_ptr<DropSource> makeNetDmSource(const std::string& netdev = {});
std::unique_ptr<DropEncoder> makeDropReportEncoder(bool includeInnerHeaders = true);

}  // namespace sd::exporters
