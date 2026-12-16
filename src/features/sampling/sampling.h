#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace sd::features::sampling {

struct PortSampling {
    uint32_t ingressRate = 0;  // 1 in N, 0 = off
    uint32_t egressRate = 0;
};

// Collector settings belong to the exporter process; the driver only needs to
// know where to deliver sampled packets.
struct Intent {
    std::map<std::string, PortSampling> ports;  // key: port name
};

// Object types to add to core::ObjectType, in creation order:
//   SamplePacket, PortSampleBinding
// Sampled packets reach the exporter through a hostif channel; the exporter
// builds NetStream V9 (IPv4/IPv6 collectors) and sends it from the management port.

}  // namespace sd::features::sampling
