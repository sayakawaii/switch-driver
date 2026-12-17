#include "hw/sai/programmers/qos/standard.h"

#include <map>
#include <vector>

#include "features/qos/qos.h"
#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;
namespace fq = sd::features::qos;

namespace {

bool mapType(const std::string& t, int32_t& out) {
    static const std::map<std::string, sai_qos_map_type_t> m = {
        {fq::kDscpToTc, SAI_QOS_MAP_TYPE_DSCP_TO_TC},
        {fq::kTcToQueue, SAI_QOS_MAP_TYPE_TC_TO_QUEUE},
        {fq::kTcToPg, SAI_QOS_MAP_TYPE_TC_TO_PRIORITY_GROUP},
        {fq::kPfcToQueue, SAI_QOS_MAP_TYPE_PFC_PRIORITY_TO_QUEUE},
    };
    auto it = m.find(t);
    if (it == m.end()) return false;
    out = it->second;
    return true;
}

std::vector<sai_qos_map_t> mapList(const QosMap& m) {
    std::vector<sai_qos_map_t> list;
    for (const auto& [k, v] : m.entries) {
        sai_qos_map_t e{};
        auto key = static_cast<uint8_t>(k);
        auto val = static_cast<uint8_t>(v);
        if (m.type == fq::kDscpToTc) {
            e.key.dscp = key;
            e.value.tc = val;
        } else if (m.type == fq::kTcToQueue) {
            e.key.tc = key;
            e.value.queue_index = val;
        } else if (m.type == fq::kTcToPg) {
            e.key.tc = key;
            e.value.pg = val;
        } else if (m.type == fq::kPfcToQueue) {
            e.key.prio = key;
            e.value.queue_index = val;
        }
        list.push_back(e);
    }
    return list;
}

bool ecnMode(const std::string& s, int32_t& out) {
    static const std::map<std::string, sai_ecn_mark_mode_t> m = {
        {"ecn_none", SAI_ECN_MARK_MODE_NONE},
        {"ecn_green", SAI_ECN_MARK_MODE_GREEN},
        {"ecn_yellow", SAI_ECN_MARK_MODE_YELLOW},
        {"ecn_red", SAI_ECN_MARK_MODE_RED},
        {"ecn_green_yellow", SAI_ECN_MARK_MODE_GREEN_YELLOW},
        {"ecn_green_red", SAI_ECN_MARK_MODE_GREEN_RED},
        {"ecn_yellow_red", SAI_ECN_MARK_MODE_YELLOW_RED},
        {"ecn_all", SAI_ECN_MARK_MODE_ALL},
    };
    auto it = m.find(s);
    if (it == m.end()) return false;
    out = it->second;
    return true;
}

Status schedulerAttrs(const Scheduler& s, std::vector<sai_attribute_t>& attrs) {
    auto a = saiAttr(SAI_SCHEDULER_ATTR_SCHEDULING_TYPE);
    if (s.type == "STRICT") {
        a.value.s32 = SAI_SCHEDULING_TYPE_STRICT;
    } else if (s.type == "DWRR") {
        a.value.s32 = SAI_SCHEDULING_TYPE_DWRR;
    } else if (s.type == "WRR") {
        a.value.s32 = SAI_SCHEDULING_TYPE_WRR;
    } else {
        return Status::error(Code::InvalidParam, "scheduler type " + s.type);
    }
    attrs.push_back(a);
    if (s.type != "STRICT") {
        if (s.weight == 0 || s.weight > 100) return Status::error(Code::InvalidParam, "scheduler weight out of range");
        a = saiAttr(SAI_SCHEDULER_ATTR_SCHEDULING_WEIGHT);
        a.value.u8 = static_cast<uint8_t>(s.weight);
        attrs.push_back(a);
    }
    return Status::ok();
}

void wredAttrs(const Wred& w, std::vector<sai_attribute_t>& attrs) {
    struct ColorIds {
        const WredColor& c;
        sai_attr_id_t enable, min, max, prob;
    } colors[] = {
        {w.green, SAI_WRED_ATTR_GREEN_ENABLE, SAI_WRED_ATTR_GREEN_MIN_THRESHOLD, SAI_WRED_ATTR_GREEN_MAX_THRESHOLD,
         SAI_WRED_ATTR_GREEN_DROP_PROBABILITY},
        {w.yellow, SAI_WRED_ATTR_YELLOW_ENABLE, SAI_WRED_ATTR_YELLOW_MIN_THRESHOLD, SAI_WRED_ATTR_YELLOW_MAX_THRESHOLD,
         SAI_WRED_ATTR_YELLOW_DROP_PROBABILITY},
        {w.red, SAI_WRED_ATTR_RED_ENABLE, SAI_WRED_ATTR_RED_MIN_THRESHOLD, SAI_WRED_ATTR_RED_MAX_THRESHOLD,
         SAI_WRED_ATTR_RED_DROP_PROBABILITY},
    };
    for (const auto& c : colors) {
        auto a = saiAttr(c.enable);
        a.value.booldata = c.c.enable;
        attrs.push_back(a);
        // Max before min, so lowering both never leaves min above max.
        a = saiAttr(c.max);
        a.value.u32 = static_cast<uint32_t>(c.c.maxThreshold);
        attrs.push_back(a);
        a = saiAttr(c.min);
        a.value.u32 = static_cast<uint32_t>(c.c.minThreshold);
        attrs.push_back(a);
        a = saiAttr(c.prob);
        a.value.u32 = c.c.dropProbability;
        attrs.push_back(a);
    }
}

}  // namespace

Status StandardQosProgrammer::checkWredExtensions(const Wred& w) {
    if (w.fastMark) return Status::error(Code::Unimplemented, "fast ECN marking is not in standard SAI");
    return Status::ok();
}

Status StandardQosProgrammer::setWred(sai_object_id_t oid, const Wred& w) {
    std::vector<sai_attribute_t> attrs;
    wredAttrs(w, attrs);
    auto a = saiAttr(SAI_WRED_ATTR_ECN_MARK_MODE);
    if (!ecnMode(w.ecn, a.value.s32)) return Status::error(Code::InvalidParam, "ecn " + w.ecn);
    attrs.push_back(a);
    for (auto& attr : attrs) {
        if (auto st = fromSai(ctx_.api.wred->set_wred_attribute(oid, &attr), "set wred"); !st.isOk()) return st;
    }
    return Status::ok();
}

Status StandardQosProgrammer::bindQueue(const QueueBinding& b, bool clear) {
    sai_object_id_t port, queue;
    if (auto st = ctx_.port(b.port, port); !st.isOk()) return st;
    if (auto st = ctx_.queue(port, b.index, queue); !st.isOk()) return st;
    sai_object_id_t sched = SAI_NULL_OBJECT_ID, wred = SAI_NULL_OBJECT_ID;
    if (!clear && !b.scheduler.empty()) {
        if (auto st = ctx_.lookup(ObjectType::Scheduler, b.scheduler, sched); !st.isOk()) return st;
    }
    if (!clear && !b.wred.empty()) {
        if (auto st = ctx_.lookup(ObjectType::Wred, b.wred, wred); !st.isOk()) return st;
    }
    auto a = saiAttr(SAI_QUEUE_ATTR_SCHEDULER_PROFILE_ID);
    a.value.oid = sched;
    if (auto st = fromSai(ctx_.api.queue->set_queue_attribute(queue, &a), "set queue scheduler"); !st.isOk()) return st;
    a = saiAttr(SAI_QUEUE_ATTR_WRED_PROFILE_ID);
    a.value.oid = wred;
    return fromSai(ctx_.api.queue->set_queue_attribute(queue, &a), "set queue wred");
}

Status StandardQosProgrammer::bindPort(const PortQos& p, bool clear) {
    sai_object_id_t port;
    if (auto st = ctx_.port(p.port, port); !st.isOk()) return st;
    static const std::pair<const char*, sai_attr_id_t> kAttrs[] = {
        {fq::kDscpToTc, SAI_PORT_ATTR_QOS_DSCP_TO_TC_MAP},
        {fq::kTcToQueue, SAI_PORT_ATTR_QOS_TC_TO_QUEUE_MAP},
        {fq::kTcToPg, SAI_PORT_ATTR_QOS_TC_TO_PRIORITY_GROUP_MAP},
        {fq::kPfcToQueue, SAI_PORT_ATTR_QOS_PFC_PRIORITY_TO_QUEUE_MAP},
    };
    for (const auto& [type, id] : kAttrs) {
        auto a = saiAttr(id);
        a.value.oid = SAI_NULL_OBJECT_ID;
        auto m = p.maps.find(type);
        if (!clear && m != p.maps.end()) {
            if (auto st = ctx_.lookup(ObjectType::QosMap, m->second, a.value.oid); !st.isOk()) return st;
        }
        if (auto st = fromSai(ctx_.api.port->set_port_attribute(port, &a), std::string("set port ") + type); !st.isOk()) {
            return st;
        }
    }
    auto a = saiAttr(SAI_PORT_ATTR_PRIORITY_FLOW_CONTROL);
    a.value.u8 = clear ? 0 : p.pfcMask;
    return fromSai(ctx_.api.port->set_port_attribute(port, &a), "set port pfc");
}

Status StandardQosProgrammer::create(const Change& c) {
    return std::visit(
        [&](const auto& o) -> Status {
            using T = std::decay_t<decltype(o)>;
            sai_object_id_t oid = SAI_NULL_OBJECT_ID;
            Status st;
            if constexpr (std::is_same_v<T, QosMap>) {
                sai_attribute_t a[2] = {saiAttr(SAI_QOS_MAP_ATTR_TYPE), saiAttr(SAI_QOS_MAP_ATTR_MAP_TO_VALUE_LIST)};
                if (!mapType(o.type, a[0].value.s32)) return Status::error(Code::InvalidParam, "qos map type " + o.type);
                auto list = mapList(o);
                a[1].value.qosmap.count = static_cast<uint32_t>(list.size());
                a[1].value.qosmap.list = list.data();
                st = fromSai(ctx_.api.qosMap->create_qos_map(&oid, ctx_.switchId, 2, a), "create qos map " + c.key);
            } else if constexpr (std::is_same_v<T, Scheduler>) {
                std::vector<sai_attribute_t> attrs;
                if (st = schedulerAttrs(o, attrs); !st.isOk()) return st;
                st = fromSai(ctx_.api.scheduler->create_scheduler(&oid, ctx_.switchId,
                                                                  static_cast<uint32_t>(attrs.size()), attrs.data()),
                             "create scheduler " + c.key);
            } else if constexpr (std::is_same_v<T, Wred>) {
                if (st = checkWredExtensions(o); !st.isOk()) return st;
                std::vector<sai_attribute_t> attrs;
                wredAttrs(o, attrs);
                auto a = saiAttr(SAI_WRED_ATTR_ECN_MARK_MODE);
                if (!ecnMode(o.ecn, a.value.s32)) return Status::error(Code::InvalidParam, "ecn " + o.ecn);
                attrs.push_back(a);
                st = fromSai(ctx_.api.wred->create_wred(&oid, ctx_.switchId, static_cast<uint32_t>(attrs.size()),
                                                        attrs.data()),
                             "create wred " + c.key);
            } else if constexpr (std::is_same_v<T, QueueBinding>) {
                return bindQueue(o, false);
            } else if constexpr (std::is_same_v<T, PortQos>) {
                return bindPort(o, false);
            } else {
                return Status::error(Code::Internal, "qos programmer: unexpected type");
            }
            if (st.isOk()) ctx_.setOid(c.type(), c.key, oid);
            return st;
        },
        c.obj);
}

Status StandardQosProgrammer::update(const Change& c) {
    return std::visit(
        [&](const auto& o) -> Status {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, QueueBinding>) {
                return bindQueue(o, false);
            } else if constexpr (std::is_same_v<T, PortQos>) {
                return bindPort(o, false);
            } else {
                sai_object_id_t oid;
                if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);
                if constexpr (std::is_same_v<T, QosMap>) {
                    auto list = mapList(o);
                    auto a = saiAttr(SAI_QOS_MAP_ATTR_MAP_TO_VALUE_LIST);
                    a.value.qosmap.count = static_cast<uint32_t>(list.size());
                    a.value.qosmap.list = list.data();
                    return fromSai(ctx_.api.qosMap->set_qos_map_attribute(oid, &a), "set qos map " + c.key);
                } else if constexpr (std::is_same_v<T, Scheduler>) {
                    std::vector<sai_attribute_t> attrs;
                    if (auto st = schedulerAttrs(o, attrs); !st.isOk()) return st;
                    for (auto& a : attrs) {
                        auto st = fromSai(ctx_.api.scheduler->set_scheduler_attribute(oid, &a), "set scheduler " + c.key);
                        if (!st.isOk()) return st;
                    }
                    return Status::ok();
                } else if constexpr (std::is_same_v<T, Wred>) {
                    if (auto st = checkWredExtensions(o); !st.isOk()) return st;
                    return setWred(oid, o);
                } else {
                    return Status::error(Code::Internal, "qos programmer: unexpected type");
                }
            }
        },
        c.obj);
}

Status StandardQosProgrammer::remove(const Change& c) {
    if (const auto* b = std::get_if<QueueBinding>(&c.obj)) return bindQueue(*b, true);
    if (const auto* p = std::get_if<PortQos>(&c.obj)) return bindPort(*p, true);

    sai_object_id_t oid;
    if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);
    sai_status_t s;
    switch (c.type()) {
        case ObjectType::QosMap: s = ctx_.api.qosMap->remove_qos_map(oid); break;
        case ObjectType::Scheduler: s = ctx_.api.scheduler->remove_scheduler(oid); break;
        case ObjectType::Wred: s = ctx_.api.wred->remove_wred(oid); break;
        default: return Status::error(Code::Internal, "qos programmer: unexpected type");
    }
    auto st = fromSai(s, std::string("remove ") + toString(c.type()) + " " + c.key);
    if (st.isOk()) ctx_.eraseOid(c.type(), c.key);
    return st;
}

void StandardQosProgrammer::dump(std::ostream& os) const {
    for (auto t : {ObjectType::QosMap, ObjectType::Scheduler, ObjectType::Wred}) {
        for (const auto& [k, v] : ctx_.oids(t)) os << toString(t) << " " << k << " " << oidStr(v) << "\n";
    }
}

}  // namespace sd::hw
