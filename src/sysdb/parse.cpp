#include "sysdb/parse.h"

#include <sstream>

#include <swss/ipaddress.h>
#include <swss/ipprefix.h>
#include <swss/macaddress.h>

#include "common/log.h"

namespace sd::sysdb {

using namespace sd::core;

namespace {

constexpr const char* kSet = "SET";

bool isPort(const std::string& ifname) { return ifname.rfind("Ethernet", 0) == 0; }

std::string field(const FieldValues& fvs, const std::string& name) {
    for (const auto& [f, v] : fvs) {
        if (f == name) return v;
    }
    return "";
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, sep)) out.push_back(item);
    return out;
}

// APPL_DB keys use ':' as separator, and IPv6 addresses contain ':', so only
// the first one splits.
bool splitIfKey(const std::string& key, std::string& ifname, std::string& rest) {
    auto pos = key.find(':');
    if (pos == std::string::npos) return false;
    ifname = key.substr(0, pos);
    rest = key.substr(pos + 1);
    return true;
}

}  // namespace

bool applyIntf(Intent& intent, const std::string& key, const std::string& op, const FieldValues&) {
    std::string ifname, addr;
    if (!splitIfKey(key, ifname, addr)) {
        if (!isPort(key)) return false;
        if (op == kSet) {
            intent.interfaces.insert(key);
        } else {
            intent.interfaces.erase(key);
        }
        return true;
    }
    if (!isPort(ifname)) return false;
    auto mapKey = ifname + "|" + addr;
    if (op != kSet) return intent.addrs.erase(mapKey) > 0;
    try {
        swss::IpPrefix p(addr);
        auto host = p.getIp().to_string() + (p.isV4() ? "/32" : "/128");
        intent.addrs[mapKey] = IntfAddr{ifname, p.getSubnet().to_string(), host};
    } catch (const std::exception& e) {
        SD_WARN("bad interface address %s: %s", key.c_str(), e.what());
        return false;
    }
    return true;
}

bool applyNeigh(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    std::string ifname, ip;
    if (!splitIfKey(key, ifname, ip) || !isPort(ifname)) return false;
    try {
        ip = swss::IpAddress(ip).to_string();
        auto nk = neighborKey(ifname, ip);
        if (op != kSet) return intent.neighbors.erase(nk) > 0;
        auto mac = swss::MacAddress(field(fvs, "neigh")).to_string();
        intent.neighbors[nk] = Neighbor{ifname, ip, mac};
    } catch (const std::exception& e) {
        SD_WARN("bad neighbor %s: %s", key.c_str(), e.what());
        return false;
    }
    return true;
}

bool applyRoute(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (key.find(':') != std::string::npos && key.rfind("Vrf", 0) == 0) {
        SD_WARN("non-default VRF route %s ignored", key.c_str());
        return false;
    }
    std::string prefix;
    try {
        prefix = swss::IpPrefix(key).to_string();
    } catch (const std::exception& e) {
        SD_WARN("bad route key %s: %s", key.c_str(), e.what());
        return false;
    }
    if (op != kSet) return intent.routes.erase(prefix) > 0;

    RouteIntent ri;
    ri.respKey = key;
    ri.prefix = prefix;
    ri.fields = fvs;
    ri.blackhole = field(fvs, "blackhole") == "true";

    auto ips = split(field(fvs, "nexthop"), ',');
    auto ifnames = split(field(fvs, "ifname"), ',');
    for (size_t i = 0; i < ips.size() && i < ifnames.size(); ++i) {
        try {
            swss::IpAddress ip(ips[i]);
            if (ip.isZero() || !isPort(ifnames[i])) continue;
            ri.nexthops.push_back({ip.to_string(), ifnames[i]});
        } catch (const std::exception&) {
            SD_WARN("bad nexthop %s in route %s", ips[i].c_str(), key.c_str());
        }
    }
    if (!ri.blackhole && ri.nexthops.empty()) {
        intent.routes.erase(prefix);
        return false;
    }
    intent.routes[prefix] = std::move(ri);
    return true;
}

}  // namespace sd::sysdb
