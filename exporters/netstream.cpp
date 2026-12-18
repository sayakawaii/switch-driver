#include "exporters/SampleSource.h"

#include <net/if.h>

#include <ctime>
#include <iterator>
#include <utility>

#include "exporters/Packet.h"

namespace sd::exporters {

namespace {

using Datagram = std::vector<uint8_t>;

void put16(Datagram& d, uint16_t value) {
    d.push_back(value >> 8);
    d.push_back(value);
}

void put32(Datagram& d, uint32_t value) {
    put16(d, value >> 16);
    put16(d, value);
}

uint32_t ifIndex(uint32_t id, const std::string& name) {
    return id || name.empty() ? id : if_nametoindex(name.c_str());
}

// RFC 3954 sections 5 and 8. Keep the template and data record together
// so an exporter or collector restart never requires a template warm-up.
class NetStream final : public SampleEncoder {
public:
    explicit NetStream(uint32_t sourceId) : sourceId_(sourceId) {}

    void add(const SampledPacket& p) override {
        if (!p.sampleRate || p.originalLength < p.header.size()) return;
        auto ip = parsePacket(p.header);
        if (!ip) return;

        timespec ts{};
        clock_gettime(CLOCK_BOOTTIME, &ts);
        uint32_t uptime = ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000;
        bool v6 = ip->version == 6;
        uint16_t id = v6 ? 257 : 256;
        uint16_t addrSize = v6 ? 16 : 4;
        struct Field {
            uint16_t type;
            uint16_t size;
        };
        const Field fields[] = {
            {60, 1}, {61, 1}, {4, 1}, {5, 1},  // IP version, direction, protocol, ToS
            {uint16_t(v6 ? 27 : 8), addrSize}, {uint16_t(v6 ? 28 : 12), addrSize},
            {7, 2}, {11, 2}, {10, 4}, {14, 4},  // L4 ports, input/output ifIndex
            {34, 4}, {2, 4}, {1, 4},            // sampling interval, packets, bytes
            {22, 4}, {21, 4}, {6, 1},          // first/last switched, TCP flags
        };

        auto& d = pending_.emplace_back();
        d.reserve(172);
        put16(d, 9);
        put16(d, 2);  // one template record and one sampled flow
        put32(d, uptime);
        put32(d, std::time(nullptr));
        put32(d, sequence_++);
        put32(d, sourceId_);

        put16(d, 0);  // Template FlowSet
        put16(d, 8 + 4 * std::size(fields));
        put16(d, id);
        put16(d, std::size(fields));
        uint16_t dataLength = 4;  // includes Data FlowSet ID and length
        for (auto f : fields) {
            put16(d, f.type);
            put16(d, f.size);
            dataLength += f.size;
        }
        uint16_t padding = (4 - dataLength % 4) % 4;
        put16(d, id);
        put16(d, dataLength + padding);
        d.push_back(ip->version);
        d.push_back(p.egress);
        d.push_back(ip->protocol);
        d.push_back(ip->tos);
        d.insert(d.end(), ip->src.begin(), ip->src.begin() + addrSize);
        d.insert(d.end(), ip->dst.begin(), ip->dst.begin() + addrSize);
        put16(d, ip->srcPort);
        put16(d, ip->dstPort);
        put32(d, ifIndex(p.ingressIfindex, p.ingressPort));
        put32(d, ifIndex(p.egressIfindex, p.egressPort));
        put32(d, p.sampleRate);
        put32(d, 1);
        put32(d, p.originalLength);
        put32(d, uptime);
        put32(d, uptime);
        d.push_back(ip->tcpFlags);
        d.insert(d.end(), padding, 0);
    }

    std::vector<Datagram> flush() override { return std::exchange(pending_, {}); }

private:
    uint32_t sourceId_;
    uint32_t sequence_ = 0;
    std::vector<Datagram> pending_;
};

}  // namespace

std::unique_ptr<SampleEncoder> makeNetStreamV9Encoder(uint32_t sourceId) {
    return std::make_unique<NetStream>(sourceId);
}

}  // namespace sd::exporters
