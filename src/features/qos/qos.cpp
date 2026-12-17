#include "features/qos/qos.h"

#include "common/log.h"

namespace sd::features::qos {

using namespace sd::core;

std::string mapKey(const std::string& type, const std::string& name) { return type + "|" + name; }

void resolve(const Intent& intent, const hw::Capabilities& caps, SwitchState& out) {
    for (const auto& [key, entries] : intent.maps) {
        out.put(key, QosMap{key.substr(0, key.find('|')), entries});
    }
    for (const auto& [name, s] : intent.schedulers) out.put(name, s);
    for (const auto& [name, w] : intent.wred) {
        Wred obj = w;
        if (obj.fastMark && caps.ecnMark != hw::EcnMark::Fast) obj.fastMark = false;
        out.put(name, obj);
    }

    for (const auto& [key, q] : intent.queues) {
        auto sep = key.rfind('|');
        if (sep == std::string::npos) continue;
        QueueBinding b;
        b.port = key.substr(0, sep);
        try {
            b.index = static_cast<uint32_t>(std::stoul(key.substr(sep + 1)));
        } catch (const std::exception&) {
            continue;
        }
        if (b.index >= caps.queuesPerPort) {
            SD_WARN("queue %s: chip has %u queues per port", key.c_str(), caps.queuesPerPort);
            continue;
        }
        b.scheduler = q.scheduler;
        b.wred = q.wred;
        if ((!b.scheduler.empty() && !out.contains(ObjectType::Scheduler, b.scheduler)) ||
            (!b.wred.empty() && !out.contains(ObjectType::Wred, b.wred))) {
            continue;
        }
        out.put(key, b);
    }

    for (const auto& [port, p] : intent.ports) {
        PortQos pq;
        pq.port = port;
        bool ready = true;
        for (const auto& [type, name] : p.maps) {
            auto k = mapKey(type, name);
            if (!out.contains(ObjectType::QosMap, k)) ready = false;
            pq.maps[type] = k;
        }
        for (auto prio : p.pfcPriorities) {
            if (prio < 8) pq.pfcMask |= static_cast<uint8_t>(1u << prio);
        }
        if (ready) out.put(port, pq);
    }
}

}  // namespace sd::features::qos
