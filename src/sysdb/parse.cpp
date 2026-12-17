#include "sysdb/parse.h"

#include <sstream>

#include <swss/ipaddress.h>
#include <swss/ipprefix.h>
#include <swss/macaddress.h>

#include "common/log.h"

namespace sd::sysdb {

using namespace sd::core;
namespace fq = sd::features::qos;

namespace {

constexpr const char* kSet = "SET";

bool isPort(const std::string& ifname) { return ifname.rfind("Ethernet", 0) == 0; }
bool isLoopback(const std::string& ifname) { return ifname.rfind("Loopback", 0) == 0; }

std::string field(const FieldValues& fvs, const std::string& name) {
    for (const auto& [f, v] : fvs) {
        if (f == name) return v;
    }
    return "";
}

bool hasField(const FieldValues& fvs, const std::string& name) {
    for (const auto& [f, _] : fvs) {
        if (f == name) return true;
    }
    return false;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, sep)) {
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

template <typename T>
bool toNum(const std::string& s, T& out) {
    try {
        size_t pos = 0;
        auto v = std::stoull(s, &pos);
        if (pos != s.size()) return false;
        out = static_cast<T>(v);
        return true;
    } catch (const std::exception&) {
        return false;
    }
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

// QoS references are plain names in current SONiC and "[TABLE|name]" in older
// releases.
std::string refName(const std::string& v) {
    if (v.size() > 2 && v.front() == '[' && v.back() == ']') {
        auto inner = v.substr(1, v.size() - 2);
        auto pos = inner.find('|');
        return pos == std::string::npos ? inner : inner.substr(pos + 1);
    }
    return v;
}

bool applyQosMap(Intent& intent, const char* type, const std::string& name, const std::string& op,
                 const FieldValues& fvs) {
    auto key = fq::mapKey(type, name);
    if (op != kSet) return intent.qos.maps.erase(key) > 0;
    std::map<uint32_t, uint32_t> entries;
    for (const auto& [k, v] : fvs) {
        uint32_t from, to;
        if (!toNum(k, from) || !toNum(v, to)) {
            SD_WARN("%s %s: bad entry %s=%s", type, name.c_str(), k.c_str(), v.c_str());
            return false;
        }
        entries[from] = to;
    }
    intent.qos.maps[key] = std::move(entries);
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
    if (!isPort(ifname) && !isLoopback(ifname)) return false;
    auto mapKey = ifname + "|" + addr;
    if (op != kSet) return intent.addrs.erase(mapKey) + intent.loopbackAddrs.erase(mapKey) > 0;
    try {
        swss::IpPrefix p(addr);
        auto host = p.getIp().to_string() + (p.isV4() ? "/32" : "/128");
        if (isLoopback(ifname)) {
            intent.loopbackAddrs[mapKey] = host;
        } else {
            intent.addrs[mapKey] = IntfAddr{ifname, p.getSubnet().to_string(), host};
        }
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

bool applyCopp(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (op != kSet) return intent.copp.groups.erase(key) > 0;
    // A popped batch may carry only the fields that changed.
    auto g = intent.copp.groups.count(key) ? intent.copp.groups[key] : features::copp::GroupIntent{};
    bool ok = true;
    for (const auto& [f, v] : fvs) {
        if (f == "trap_ids") {
            g.trapIds = split(v, ',');
        } else if (f == "trap_action") {
            g.action = v;
        } else if (f == "trap_priority") {
            ok &= toNum(v, g.priority);
        } else if (f == "queue") {
            ok &= toNum(v, g.queue);
        } else if (f == "meter_type") {
            g.meterType = v;
            g.hasPolicer = true;
        } else if (f == "mode") {
            g.mode = v;
            g.hasPolicer = true;
        } else if (f == "cir") {
            ok &= toNum(v, g.cir);
            g.hasPolicer = true;
        } else if (f == "cbs") {
            ok &= toNum(v, g.cbs);
        } else if (f == "pir") {
            ok &= toNum(v, g.pir);
        } else if (f == "pbs") {
            ok &= toNum(v, g.pbs);
        } else if (f == "red_action") {
            g.redAction = v;
        }
    }
    if (!ok) {
        SD_WARN("copp group %s: bad numeric field", key.c_str());
        return false;
    }
    intent.copp.groups[key] = std::move(g);
    return true;
}

bool applyPort(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (!isPort(key)) return false;
    if (op != kSet) {
        intent.operDown.erase(key);
        return intent.ports.erase(key) > 0;
    }
    // Producers send partial updates (portmgrd: admin_status, mtu), so merge.
    auto existing = intent.ports.find(key);
    Port p = existing != intent.ports.end() ? existing->second : Port{};
    if (hasField(fvs, "lanes")) {
        p.lanes.clear();
        for (const auto& l : split(field(fvs, "lanes"), ',')) {
            uint32_t lane;
            if (!toNum(l, lane)) {
                SD_WARN("port %s: bad lanes", key.c_str());
                return false;
            }
            p.lanes.push_back(lane);
        }
    }
    if (p.lanes.empty()) {
        SD_WARN("port %s: no lanes", key.c_str());
        return false;
    }
    if (hasField(fvs, "admin_status")) p.adminUp = field(fvs, "admin_status") == "up";
    if (hasField(fvs, "mtu") && !toNum(field(fvs, "mtu"), p.mtu)) return false;
    if (hasField(fvs, "speed") && !toNum(field(fvs, "speed"), p.speed)) return false;
    // Written by orchagent; seen here in shadow mode.
    if (hasField(fvs, "oper_status")) {
        if (field(fvs, "oper_status") == "down") {
            intent.operDown.insert(key);
        } else {
            intent.operDown.erase(key);
        }
    }
    intent.ports[key] = std::move(p);
    return true;
}

bool applyDscpToTc(Intent& in, const std::string& k, const std::string& op, const FieldValues& f) {
    return applyQosMap(in, fq::kDscpToTc, k, op, f);
}
bool applyTcToQueue(Intent& in, const std::string& k, const std::string& op, const FieldValues& f) {
    return applyQosMap(in, fq::kTcToQueue, k, op, f);
}
bool applyTcToPg(Intent& in, const std::string& k, const std::string& op, const FieldValues& f) {
    return applyQosMap(in, fq::kTcToPg, k, op, f);
}
bool applyPfcToQueue(Intent& in, const std::string& k, const std::string& op, const FieldValues& f) {
    return applyQosMap(in, fq::kPfcToQueue, k, op, f);
}

bool applyScheduler(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (op != kSet) return intent.qos.schedulers.erase(key) > 0;
    Scheduler s;
    s.type = field(fvs, "type");
    if (s.type.empty()) s.type = "DWRR";
    if (hasField(fvs, "weight") && !toNum(field(fvs, "weight"), s.weight)) return false;
    intent.qos.schedulers[key] = s;
    return true;
}

bool applyWred(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (op != kSet) return intent.qos.wred.erase(key) > 0;
    Wred w;
    if (hasField(fvs, "ecn")) w.ecn = field(fvs, "ecn");
    w.fastMark = field(fvs, "fast_ecn") == "true";
    bool ok = true;
    for (auto [name, c] : {std::pair<const char*, WredColor*>{"green", &w.green}, {"yellow", &w.yellow}, {"red", &w.red}}) {
        std::string n = name;
        c->enable = field(fvs, "wred_" + n + "_enable") == "true";
        if (hasField(fvs, n + "_min_threshold")) ok &= toNum(field(fvs, n + "_min_threshold"), c->minThreshold);
        if (hasField(fvs, n + "_max_threshold")) ok &= toNum(field(fvs, n + "_max_threshold"), c->maxThreshold);
        if (hasField(fvs, n + "_drop_probability")) ok &= toNum(field(fvs, n + "_drop_probability"), c->dropProbability);
    }
    if (!ok) {
        SD_WARN("wred profile %s: bad numeric field", key.c_str());
        return false;
    }
    intent.qos.wred[key] = w;
    return true;
}

bool applyQueue(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    // "Ethernet0|3", "Ethernet0,Ethernet4|0-2"
    auto sep = key.rfind('|');
    if (sep == std::string::npos) return false;
    auto ports = split(key.substr(0, sep), ',');
    auto range = key.substr(sep + 1);
    uint32_t lo, hi;
    auto dash = range.find('-');
    if (dash == std::string::npos) {
        if (!toNum(range, lo)) return false;
        hi = lo;
    } else if (!toNum(range.substr(0, dash), lo) || !toNum(range.substr(dash + 1), hi) || hi < lo) {
        return false;
    }
    features::qos::QueueIntent q{refName(field(fvs, "scheduler")), refName(field(fvs, "wred_profile"))};
    bool changed = false;
    for (const auto& p : ports) {
        for (auto i = lo; i <= hi; ++i) {
            auto k = p + "|" + std::to_string(i);
            if (op != kSet) {
                changed |= intent.qos.queues.erase(k) > 0;
            } else {
                intent.qos.queues[k] = q;
                changed = true;
            }
        }
    }
    return changed;
}

bool applyPortQos(Intent& intent, const std::string& key, const std::string& op, const FieldValues& fvs) {
    if (key == "global") {
        SD_WARN("PORT_QOS_MAP|global not supported");
        return false;
    }
    features::qos::PortQosIntent p;
    static const std::pair<const char*, const char*> kFields[] = {
        {"dscp_to_tc_map", fq::kDscpToTc},
        {"tc_to_queue_map", fq::kTcToQueue},
        {"tc_to_pg_map", fq::kTcToPg},
        {"pfc_to_queue_map", fq::kPfcToQueue},
    };
    for (const auto& [f, type] : kFields) {
        if (hasField(fvs, f)) p.maps[type] = refName(field(fvs, f));
    }
    for (const auto& s : split(field(fvs, "pfc_enable"), ',')) {
        uint32_t prio;
        if (toNum(s, prio)) p.pfcPriorities.insert(prio);
    }
    bool changed = false;
    for (const auto& port : split(key, ',')) {
        if (op != kSet) {
            changed |= intent.qos.ports.erase(port) > 0;
        } else {
            intent.qos.ports[port] = p;
            changed = true;
        }
    }
    return changed;
}

}  // namespace sd::sysdb
