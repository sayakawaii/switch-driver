#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "core/model.h"
#include "hw/Capabilities.h"

namespace sd::features::sampling {

struct PortSampling {
    uint32_t ingressRate = 0;  // 1 in N, 0 = off
    uint32_t egressRate = 0;
};

// Collector settings belong to the exporter process; the driver only needs to
// know which ports to sample and at what rate. Not read from sysDB yet.
struct Intent {
    std::map<std::string, PortSampling> ports;  // key: port name
};

// Adds one SamplePacket per distinct rate and a PortSample per port. Egress
// sampling is dropped on chips without it.
void resolve(const Intent& intent, const hw::Capabilities& caps, core::SwitchState& out);

// Sampled packets reach the exporter through a hostif channel (see
// exporters/SampleSource.h); the exporter builds NetStream V9 and sends it from
// the management port.

}  // namespace sd::features::sampling
