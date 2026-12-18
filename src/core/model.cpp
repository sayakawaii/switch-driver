#include "core/model.h"

namespace sd::core {

const char* toString(ObjectType t) {
    switch (t) {
        case ObjectType::Port: return "port";
        case ObjectType::Hostif: return "hostif";
        case ObjectType::Rif: return "rif";
        case ObjectType::Neighbor: return "neighbor";
        case ObjectType::NextHop: return "nexthop";
        case ObjectType::NextHopGroup: return "nhg";
        case ObjectType::Route: return "route";
        case ObjectType::Policer: return "policer";
        case ObjectType::TrapGroup: return "trap_group";
        case ObjectType::Trap: return "trap";
        case ObjectType::QosMap: return "qos_map";
        case ObjectType::Scheduler: return "scheduler";
        case ObjectType::Wred: return "wred";
        case ObjectType::QueueBinding: return "queue";
        case ObjectType::PortQos: return "port_qos";
        case ObjectType::SamplePacket: return "samplepacket";
        case ObjectType::PortSample: return "port_sample";
        case ObjectType::DropMonitor: return "drop_monitor";
    }
    return "?";
}

std::vector<ObjectRef> refsOf(const Object& o) {
    std::vector<ObjectRef> refs;
    auto add = [&](ObjectType t, const std::string& key) {
        if (!key.empty()) refs.emplace_back(t, key);
    };
    std::visit(
        [&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, Hostif>) {
                add(ObjectType::Port, v.port);
            } else if constexpr (std::is_same_v<T, Neighbor> || std::is_same_v<T, NextHop>) {
                add(ObjectType::Rif, v.ifname);
            } else if constexpr (std::is_same_v<T, NextHopGroup>) {
                for (const auto& m : v.members) add(ObjectType::NextHop, m);
            } else if constexpr (std::is_same_v<T, Route>) {
                switch (v.target) {
                    case RouteTarget::NextHop: add(ObjectType::NextHop, v.targetKey); break;
                    case RouteTarget::NextHopGroup: add(ObjectType::NextHopGroup, v.targetKey); break;
                    case RouteTarget::Rif: add(ObjectType::Rif, v.targetKey); break;
                    case RouteTarget::Cpu:
                    case RouteTarget::Drop: break;
                }
            } else if constexpr (std::is_same_v<T, TrapGroup>) {
                add(ObjectType::Policer, v.policer);
            } else if constexpr (std::is_same_v<T, Trap>) {
                add(ObjectType::TrapGroup, v.group);
            } else if constexpr (std::is_same_v<T, QueueBinding>) {
                add(ObjectType::Scheduler, v.scheduler);
                add(ObjectType::Wred, v.wred);
            } else if constexpr (std::is_same_v<T, PortQos>) {
                for (const auto& [_, key] : v.maps) add(ObjectType::QosMap, key);
            } else if constexpr (std::is_same_v<T, PortSample>) {
                add(ObjectType::Port, v.port);
                add(ObjectType::Trap, "sample_packet");
                add(ObjectType::SamplePacket, v.ingress);
                add(ObjectType::SamplePacket, v.egress);
            }
        },
        o);
    return refs;
}

std::string neighborKey(const std::string& ifname, const std::string& ip) { return ifname + "|" + ip; }

std::string groupKey(const std::vector<std::string>& sortedMembers) {
    std::string key;
    for (const auto& m : sortedMembers) {
        if (!key.empty()) key += ",";
        key += m;
    }
    return key;
}

const Object* SwitchState::find(ObjectType t, const std::string& key) const {
    const auto& tbl = table(t);
    auto it = tbl.find(key);
    return it == tbl.end() ? nullptr : &it->second;
}

void SwitchState::put(const std::string& key, Object obj) {
    tables_[obj.index()].insert_or_assign(key, std::move(obj));
}

void SwitchState::erase(ObjectType t, const std::string& key) { tables_[static_cast<size_t>(t)].erase(key); }

size_t SwitchState::size() const {
    size_t n = 0;
    for (const auto& t : tables_) n += t.size();
    return n;
}

}  // namespace sd::core
