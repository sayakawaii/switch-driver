#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sd::exporters {

// One dropped packet report, chip-agnostic. The reason is mapped from the
// chip's drop code by the source.
struct DropRecord {
    std::string ingressPort;
    std::string reason;  // forwarding_exception | buffer_full | policy_drop
    uint32_t queue = 0;
    std::vector<uint8_t> header;  // outer and inner headers as captured
};

// Where drop records come from: a Mirror-on-Drop session or SAI TAM reports,
// depending on Capabilities::dropMonitor.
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

// Stubs, to be written with the drop monitoring feature.
std::unique_ptr<DropSource> makeMirrorOnDropSource(const std::string& netdev);
std::unique_ptr<DropEncoder> makeDropReportEncoder();

}  // namespace sd::exporters
