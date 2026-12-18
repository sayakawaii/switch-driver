#include "sysdb/parse.h"

#include <charconv>
#include <sstream>

#include "common/log.h"

namespace sd::sysdb {
namespace {

bool rate(const std::string& value, uint32_t& out) {
    const auto* end = value.data() + value.size();
    auto result = std::from_chars(value.data(), end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

bool flag(const std::string& value, bool& out) {
    if (value != "true" && value != "false") return false;
    out = value == "true";
    return true;
}

bool parseClasses(const std::string& value, features::dropmon::Intent& next) {
    using features::dropmon::DropClass;
    if (value.empty() || value.back() == ',') return false;
    std::istringstream inputs(value);
    std::string token;
    while (std::getline(inputs, token, ',')) {
        if (token == "forwarding_exception") next.classes.insert(DropClass::ForwardingException);
        else if (token == "buffer_full") next.classes.insert(DropClass::BufferFull);
        else if (token == "policy_drop") next.classes.insert(DropClass::PolicyDrop);
        else return false;
    }
    return true;
}

}  // namespace

// SubscriberStateTable SET contains the whole hash, including after HDEL.
// Parse into a temporary so a malformed update cannot partially change a port.
bool applySampling(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs) {
    if (!key.starts_with("Ethernet") || key.size() == 8 || key.find_first_not_of("0123456789", 8) != std::string::npos)
        return false;
    if (op == "DEL") return intent.sampling.ports.erase(key) != 0;
    if (op != "SET" || fvs.empty()) return false;
    features::sampling::PortSampling next;
    for (const auto& [field, value] : fvs) {
        if (field == "ingress_rate" && rate(value, next.ingressRate)) continue;
        if (field == "egress_rate" && rate(value, next.egressRate)) continue;
        SD_WARN("SD_SAMPLING %s: invalid field %s", key.c_str(), field.c_str());
        return false;
    }
    if (!next.ingressRate && !next.egressRate) intent.sampling.ports.erase(key);
    else intent.sampling.ports[key] = next;
    return true;
}

bool applyDropMonitor(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs) {
    if (key != "global") return false;
    if (op == "DEL") {
        intent.dropmon = {};
        return true;
    }
    if (op != "SET" || fvs.empty()) return false;
    features::dropmon::Intent next;
    for (const auto& [field, value] : fvs) {
        if (field == "enabled" && flag(value, next.enabled)) continue;
        if (field == "inner_headers" && flag(value, next.includeInnerHeaders)) continue;
        if (field == "classes" && parseClasses(value, next)) continue;
        SD_WARN("SD_DROP_MONITOR: invalid field %s", field.c_str());
        return false;
    }
    if (next.enabled && next.classes.empty()) {
        SD_WARN("SD_DROP_MONITOR: enabling requires explicit classes");
        return false;
    }
    intent.dropmon = std::move(next);
    return true;
}

}  // namespace sd::sysdb
