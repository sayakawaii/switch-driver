#include "features/sampling/sampling.h"

#include "common/log.h"

namespace sd::features::sampling {

using namespace sd::core;

void resolve(const Intent& intent, const hw::Capabilities& caps, SwitchState& out) {
    auto sample = [&](uint32_t rate) -> std::string {
        if (rate == 0) return "";
        auto key = std::to_string(rate);
        out.put(key, SamplePacket{rate});
        return key;
    };
    for (const auto& [port, p] : intent.ports) {
        uint32_t egress = p.egressRate;
        if (egress && !caps.egressSampling) {
            SD_WARN("port %s: egress sampling not supported on %s", port.c_str(), caps.chip.c_str());
            egress = 0;
        }
        if (!p.ingressRate && !egress) continue;
        out.put(port, PortSample{port, sample(p.ingressRate), sample(egress)});
    }
}

}  // namespace sd::features::sampling
