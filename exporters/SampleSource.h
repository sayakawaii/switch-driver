#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sd::exporters {

// One sampled packet as delivered by the ASIC, chip-agnostic.
struct SampledPacket {
    std::string ingressPort;
    std::string egressPort;  // empty when unknown (ingress sampling)
    uint32_t sampleRate = 0;
    uint32_t originalLength = 0;
    std::vector<uint8_t> header;  // truncated packet, starting at the Ethernet header
    bool egress = false;  // observation direction, independent of collector family
    uint32_t ingressIfindex = 0;  // 0 for unknown interfaces
    uint32_t egressIfindex = 0;
};

// Where sampled packets come from. On Linux with SONiC-style drivers this is
// the psample genetlink family (or a hostif channel); a chip only changes how
// the source is opened, not what it delivers.
class SampleSource {
public:
    virtual ~SampleSource() = default;
    // Blocks up to timeoutMs. False on timeout or when the source is closed.
    virtual bool next(SampledPacket& out, int timeoutMs) = 0;
};

// Builds export records from sampled packets.
class SampleEncoder {
public:
    virtual ~SampleEncoder() = default;
    virtual void add(const SampledPacket& p) = 0;
    // Returns finished datagrams ready to send to the collector.
    virtual std::vector<std::vector<uint8_t>> flush() = 0;
};

// Subscribe to Linux psample "packets". A numeric group selects a single
// PSAMPLE_ATTR_SAMPLE_GROUP. Raises an error if subscription is unavailable.
std::unique_ptr<SampleSource> makePsampleSource(const std::string& group);

// One self-contained NetStream V9 datagram per valid sample, including its
// IPv4 or IPv6 template. Packet and byte counts are unscaled.
std::unique_ptr<SampleEncoder> makeNetStreamV9Encoder(uint32_t sourceId);

}  // namespace sd::exporters
