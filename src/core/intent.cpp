#include "core/intent.h"

#include <algorithm>

namespace sd::core {

SwitchState resolve(const Intent& intent, const hw::Capabilities& caps) {
    SwitchState s;

    for (const auto& [name, port] : intent.ports) {
        s.put(name, port);
        s.put(name, Hostif{name});
    }

    for (const auto& port : intent.interfaces) {
        if (!intent.ports.empty() && !intent.ports.count(port)) continue;
        s.put(port, Rif{port});
    }

    for (const auto& [_, addr] : intent.addrs) {
        if (!s.contains(ObjectType::Rif, addr.ifname)) continue;
        s.put(addr.subnet, Route{addr.subnet, RouteTarget::Rif, addr.ifname});
        s.put(addr.hostPrefix, Route{addr.hostPrefix, RouteTarget::Cpu, ""});
    }
    for (const auto& [_, host] : intent.loopbackAddrs) s.put(host, Route{host, RouteTarget::Cpu, ""});

    for (const auto& [key, nb] : intent.neighbors) {
        if (!s.contains(ObjectType::Rif, nb.ifname)) continue;
        s.put(key, nb);
        s.put(key, NextHop{nb.ifname, nb.ip});
    }

    for (const auto& [prefix, ri] : intent.routes) {
        if (s.contains(ObjectType::Route, prefix)) continue;
        if (ri.blackhole) {
            s.put(prefix, Route{prefix, RouteTarget::Drop, ""});
            continue;
        }
        std::vector<std::string> members, down;
        for (const auto& nh : ri.nexthops) {
            auto k = neighborKey(nh.ifname, nh.ip);
            if (!s.contains(ObjectType::NextHop, k)) continue;
            auto port = intent.ports.find(nh.ifname);
            const bool disabled = port != intent.ports.end() && !port->second.adminUp;
            (disabled || intent.operDown.count(nh.ifname) ? down : members).push_back(k);
        }
        if (members.empty()) members = std::move(down);
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        if (members.size() > caps.maxEcmpMembers) members.resize(caps.maxEcmpMembers);

        if (members.empty()) continue;
        if (members.size() == 1) {
            s.put(prefix, Route{prefix, RouteTarget::NextHop, members[0]});
            continue;
        }
        auto gk = groupKey(members);
        s.put(gk, NextHopGroup{members});
        s.put(prefix, Route{prefix, RouteTarget::NextHopGroup, gk});
    }

    features::copp::resolve(intent.copp, caps, s);
    features::qos::resolve(intent.qos, caps, s);
    // CONFIG_DB can arrive before PORT_TABLE or COPP_TABLE. Keep the intent
    // pending until we have both a port and a CPU delivery policy. Never
    // install an implicit unpoliced trap over the operator's CoPP policy.
    const auto* sampleTrap = s.find(ObjectType::Trap, "sample_packet");
    if (sampleTrap && (std::get<Trap>(*sampleTrap).action == "copy" ||
                       std::get<Trap>(*sampleTrap).action == "trap")) {
        features::sampling::Intent active;
        for (const auto& [port, rates] : intent.sampling.ports) {
            if (intent.ports.count(port)) active.ports.emplace(port, rates);
        }
        features::sampling::resolve(active, caps, s);
    }
    features::dropmon::resolve(intent.dropmon, caps, s);
    return s;
}

}  // namespace sd::core
