#include "core/intent.h"

#include <algorithm>

namespace sd::core {

SwitchState resolve(const Intent& intent) {
    SwitchState s;

    for (const auto& port : intent.interfaces) s.put(port, Rif{port});

    for (const auto& [_, addr] : intent.addrs) {
        if (!s.contains(ObjectType::Rif, addr.ifname)) continue;
        s.put(addr.subnet, Route{addr.subnet, RouteTarget::Rif, addr.ifname});
        s.put(addr.hostPrefix, Route{addr.hostPrefix, RouteTarget::Cpu, ""});
    }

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
        std::vector<std::string> members;
        for (const auto& nh : ri.nexthops) {
            auto k = neighborKey(nh.ifname, nh.ip);
            if (s.contains(ObjectType::NextHop, k)) members.push_back(k);
        }
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());

        if (members.empty()) continue;
        if (members.size() == 1) {
            s.put(prefix, Route{prefix, RouteTarget::NextHop, members[0]});
            continue;
        }
        auto gk = groupKey(members);
        s.put(gk, NextHopGroup{members});
        s.put(prefix, Route{prefix, RouteTarget::NextHopGroup, gk});
    }
    return s;
}

}  // namespace sd::core
