#include "core/dump.h"

#include <nlohmann/json.hpp>

namespace sd::core {

namespace {

const char* targetStr(RouteTarget t) {
    switch (t) {
        case RouteTarget::NextHop: return "nexthop";
        case RouteTarget::NextHopGroup: return "nhg";
        case RouteTarget::Rif: return "rif";
        case RouteTarget::Cpu: return "cpu";
        case RouteTarget::Drop: return "drop";
    }
    return "?";
}

nlohmann::json color(const WredColor& c) {
    return {{"enable", c.enable}, {"min", c.minThreshold}, {"max", c.maxThreshold}, {"prob", c.dropProbability}};
}

nlohmann::json entries(const std::map<uint32_t, uint32_t>& m) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [k, v] : m) j[std::to_string(k)] = v;
    return j;
}

nlohmann::json toJson(const Object& o) {
    return std::visit(
        [](const auto& v) -> nlohmann::json {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, Port>) {
                return {{"lanes", v.lanes}, {"admin_up", v.adminUp}, {"mtu", v.mtu}, {"speed", v.speed}};
            } else if constexpr (std::is_same_v<T, Hostif> || std::is_same_v<T, Rif>) {
                return {{"port", v.port}};
            } else if constexpr (std::is_same_v<T, Neighbor>) {
                return {{"ifname", v.ifname}, {"ip", v.ip}, {"mac", v.mac}};
            } else if constexpr (std::is_same_v<T, NextHop>) {
                return {{"ifname", v.ifname}, {"ip", v.ip}};
            } else if constexpr (std::is_same_v<T, NextHopGroup>) {
                return {{"members", v.members}};
            } else if constexpr (std::is_same_v<T, Route>) {
                return {{"target", targetStr(v.target)}, {"key", v.targetKey}};
            } else if constexpr (std::is_same_v<T, Policer>) {
                return {{"meter_type", v.meterType}, {"mode", v.mode}, {"cir", v.cir}, {"cbs", v.cbs},
                        {"pir", v.pir},              {"pbs", v.pbs},   {"red_action", v.redAction}};
            } else if constexpr (std::is_same_v<T, TrapGroup>) {
                return {{"queue", v.queue}, {"policer", v.policer}};
            } else if constexpr (std::is_same_v<T, Trap>) {
                return {{"group", v.group}, {"action", v.action}, {"priority", v.priority}};
            } else if constexpr (std::is_same_v<T, QosMap>) {
                return {{"type", v.type}, {"entries", entries(v.entries)}};
            } else if constexpr (std::is_same_v<T, Scheduler>) {
                return {{"type", v.type}, {"weight", v.weight}};
            } else if constexpr (std::is_same_v<T, Wred>) {
                return {{"ecn", v.ecn}, {"green", color(v.green)}, {"yellow", color(v.yellow)},
                        {"red", color(v.red)}, {"fast_mark", v.fastMark}};
            } else if constexpr (std::is_same_v<T, QueueBinding>) {
                return {{"port", v.port}, {"index", v.index}, {"scheduler", v.scheduler}, {"wred", v.wred}};
            } else if constexpr (std::is_same_v<T, PortQos>) {
                return {{"port", v.port}, {"maps", v.maps}, {"pfc_mask", v.pfcMask}};
            } else if constexpr (std::is_same_v<T, SamplePacket>) {
                return {{"rate", v.rate}};
            } else if constexpr (std::is_same_v<T, PortSample>) {
                return {{"port", v.port}, {"ingress", v.ingress}, {"egress", v.egress}};
            } else {
                return {{"method", v.method}, {"classes", v.classes}, {"inner_headers", v.innerHeaders}};
            }
        },
        o);
}

}  // namespace

std::string toJson(const SwitchState& state) {
    nlohmann::json j = nlohmann::json::object();
    for (size_t i = 0; i < kObjectTypeCount; ++i) {
        auto t = static_cast<ObjectType>(i);
        auto& tbl = j[toString(t)] = nlohmann::json::object();
        for (const auto& [key, obj] : state.table(t)) tbl[key] = toJson(obj);
    }
    return j.dump(1);
}

}  // namespace sd::core
