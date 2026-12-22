#include "hw/sai/programmers/dropmon/standard.h"

#include <algorithm>

#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

Status StandardDropProgrammer::setup() {
    auto* h = ctx_.api.hostif;
    auto* t = ctx_.api.tam;
    if (!ctx_.api.sw || !ctx_.api.sw->get_switch_attribute || !ctx_.api.sw->set_switch_attribute ||
        !h || !t || !t->create_tam || !t->remove_tam || !t->set_tam_attribute ||
        !t->create_tam_event || !t->remove_tam_event)
        return Status::error(Code::Unimplemented, "missing SAI TAM packet drop API");

    auto type = saiAttr(SAI_HOSTIF_USER_DEFINED_TRAP_ATTR_TYPE);
    type.value.s32 = SAI_HOSTIF_USER_DEFINED_TRAP_TYPE_TAM;
    sai_object_id_t trap;
    auto st = objects_.add(ctx_, "TAM trap", h->create_hostif_user_defined_trap, h->remove_hostif_user_defined_trap,
                           {type}, trap);
    if (!st.isOk()) return st;
    if (st = objects_.channel(ctx_, trap, "NET_DM", "events"); !st.isOk()) return st;

    auto transport = saiAttr(SAI_TAM_COLLECTOR_ATTR_TRANSPORT);
    type = saiAttr(SAI_TAM_TRANSPORT_ATTR_TRANSPORT_TYPE);
    type.value.s32 = SAI_TAM_TRANSPORT_TYPE_NONE;
    st = objects_.add(ctx_, "TAM transport", t->create_tam_transport, t->remove_tam_transport, {type},
                      transport.value.oid);
    if (!st.isOk()) return st;

    // SRC_IP and DST_IP are mandatory in SAI metadata, ignored for NONE.
    auto src = saiAttr(SAI_TAM_COLLECTOR_ATTR_SRC_IP);
    auto dst = saiAttr(SAI_TAM_COLLECTOR_ATTR_DST_IP);
    src.value.ipaddr.addr_family = dst.value.ipaddr.addr_family = SAI_IP_ADDR_FAMILY_IPV4;
    auto local = saiAttr(SAI_TAM_COLLECTOR_ATTR_LOCALHOST);
    auto host = saiAttr(SAI_TAM_COLLECTOR_ATTR_HOSTIF_TRAP);
    auto size = saiAttr(SAI_TAM_COLLECTOR_ATTR_TRUNCATE_SIZE);
    local.value.booldata = true;
    host.value.oid = trap;
    size.value.u16 = 256;  // permit outer + inner headers, subject to hardware truncation
    st = objects_.add(ctx_, "TAM collector", t->create_tam_collector, t->remove_tam_collector,
                      {src, dst, local, transport, host, size}, collector_);
    if (!st.isOk()) return st;

    // Limit reports in hardware before they can fill the CPU queue.
    auto report = saiAttr(SAI_TAM_EVENT_ACTION_ATTR_REPORT_TYPE);
    type = saiAttr(SAI_TAM_REPORT_ATTR_TYPE);
    type.value.s32 = SAI_TAM_REPORT_TYPE_GENETLINK;
    auto mode = saiAttr(SAI_TAM_REPORT_ATTR_REPORT_MODE);
    mode.value.s32 = SAI_TAM_REPORT_MODE_ALL;
    auto rate = saiAttr(SAI_TAM_REPORT_ATTR_MAX_REPORT_RATE);
    auto burst = saiAttr(SAI_TAM_REPORT_ATTR_MAX_REPORT_BURST);
    rate.value.u64 = 1000;
    burst.value.u64 = 100;
    st = objects_.add(ctx_, "TAM report", t->create_tam_report, t->remove_tam_report,
                      {type, mode, rate, burst}, report.value.oid);
    if (!st.isOk()) return st;
    return objects_.add(ctx_, "TAM action", t->create_tam_event_action, t->remove_tam_event_action, {report}, action_);
}

Status StandardDropProgrammer::addEvent(const std::string& cls) {
#if SD_TAM_FILTERS
    sai_attribute_t a[] = {saiAttr(SAI_TAM_EVENT_ATTR_TYPE), saiAttr(SAI_TAM_EVENT_ATTR_ACTION_LIST),
                           saiAttr(SAI_TAM_EVENT_ATTR_COLLECTOR_LIST), saiAttr(SAI_TAM_EVENT_ATTR_PACKET_DROP_TYPE),
                           saiAttr(SAI_TAM_EVENT_ATTR_IN_DROP_REASON)};
    a[0].value.s32 = SAI_TAM_EVENT_TYPE_PACKET_DROP;
    a[1].value.objlist = {1, &action_};
    a[2].value.objlist = {1, &collector_};
    a[3].value.s32 = SAI_PACKET_DROP_TYPE_INGRESS;
    std::vector<int32_t> reasons;
    if (cls == "forwarding_exception") {
        reasons = {SAI_IN_DROP_REASON_LPM4_MISS, SAI_IN_DROP_REASON_LPM6_MISS};
    } else if (cls == "policy_drop") {
        reasons = {SAI_IN_DROP_REASON_ACL_ANY};
    } else if (cls == "buffer_full") {
        a[3].value.s32 = SAI_PACKET_DROP_TYPE_BUFFER;
        a[4].id = SAI_TAM_EVENT_ATTR_BUFFER_DROP_REASON;
        reasons = {SAI_BUFFER_DROP_REASON_ANY};
    } else {
        return Status::error(Code::InvalidParam, "unknown drop class " + cls);
    }
    a[4].value.s32list = {static_cast<uint32_t>(reasons.size()), reasons.data()};
    sai_object_id_t id;
    auto st = fromSai(ctx_.api.tam->create_tam_event(&id, ctx_.switchId, 5, a), "create TAM event " + cls);
    if (st.isOk()) events_[cls] = id;
    return st;
#else
    return Status::error(Code::Unimplemented, "SAI headers have no TAM filters for " + cls);
#endif
}

Status StandardDropProgrammer::pruneEvents() {
    for (auto it = events_.begin(); it != events_.end();) {
        if (std::find(active_.begin(), active_.end(), it->first) != active_.end()) {
            ++it;
            continue;
        }
        auto s = ctx_.api.tam->remove_tam_event(it->second);
        if (s != SAI_STATUS_SUCCESS && s != SAI_STATUS_ITEM_NOT_FOUND)
            return fromSai(s, "remove TAM event " + it->first);
        it = events_.erase(it);
    }
    return Status::ok();
}

Status StandardDropProgrammer::setClasses(const std::vector<std::string>& classes) {
    if (classes.empty()) return Status::error(Code::InvalidParam, "empty drop class list");
    // Add missing filters before switching the event list. A failed change
    // leaves the previous set active and releases the unused new filters.
    std::vector<sai_object_id_t> ids;
    Status st;
    for (const auto& cls : classes) {
        if (!events_.count(cls) && !(st = addEvent(cls)).isOk()) break;
        ids.push_back(events_.at(cls));
    }
    if (st.isOk()) {
        auto list = saiAttr(SAI_TAM_ATTR_EVENT_OBJECTS_LIST);
        list.value.objlist = {static_cast<uint32_t>(ids.size()), ids.data()};
        if (tam_) {
            st = fromSai(ctx_.api.tam->set_tam_attribute(tam_, &list), "replace TAM events");
        } else {
            int32_t point = SAI_TAM_BIND_POINT_TYPE_SWITCH;
            sai_attribute_t attrs[] = {list, saiAttr(SAI_TAM_ATTR_TAM_BIND_POINT_TYPE_LIST)};
            attrs[1].value.s32list = {1, &point};
            sai_object_id_t id;
            st = fromSai(ctx_.api.tam->create_tam(&id, ctx_.switchId, 2, attrs), "create TAM");
            if (st.isOk()) tam_ = id;
        }
    }
    if (st.isOk()) active_ = classes;
    if (auto cleanup = pruneEvents(); !cleanup.isOk()) SD_WARN("%s", cleanup.message.c_str());
    return st;
}

Status StandardDropProgrammer::bind(bool enable) {
    // Preserve unrelated telemetry sessions on the same switch.
    auto* sw = ctx_.api.sw;
    auto attr = saiAttr(SAI_SWITCH_ATTR_TAM_OBJECT_ID);
    std::vector<sai_object_id_t> ids(8);
    auto get = [&]() {
        attr.value.objlist = {static_cast<uint32_t>(ids.size()), ids.data()};
        return sw->get_switch_attribute(ctx_.switchId, 1, &attr);
    };
    auto s = get();
    if (s == SAI_STATUS_BUFFER_OVERFLOW) {
        ids.resize(attr.value.objlist.count);
        s = get();
    }
    if (s != SAI_STATUS_SUCCESS) return fromSai(s, "get switch TAM bindings");
    ids.resize(attr.value.objlist.count);
    std::erase(ids, tam_);
    if (enable) ids.push_back(tam_);
    attr.value.objlist = {static_cast<uint32_t>(ids.size()), ids.data()};
    auto st = fromSai(sw->set_switch_attribute(ctx_.switchId, &attr), "set switch TAM bindings");
    if (st.isOk()) bound_ = enable;
    return st;
}

Status StandardDropProgrammer::teardown() {
    if (bound_) {
        if (auto st = bind(false); !st.isOk()) return st;
    }
    if (tam_) {
        auto s = ctx_.api.tam->remove_tam(tam_);
        if (s != SAI_STATUS_SUCCESS && s != SAI_STATUS_ITEM_NOT_FOUND) return fromSai(s, "remove TAM");
        tam_ = SAI_NULL_OBJECT_ID;
    }
    active_.clear();
    if (auto st = pruneEvents(); !st.isOk()) return st;
    return objects_.clear();
}

Status StandardDropProgrammer::create(const Change& c) {
#if !SD_TAM_FILTERS
    // Refuse before creating any traps/transports. A generic PACKET_DROP
    // event would collect more traffic than the requested policy permits.
    return Status::error(Code::Unimplemented, "TAM reason filters unavailable in this SAI build");
#endif
    auto& dm = std::get<DropMonitor>(c.obj);
    if (ctx_.caps.dropMonitor != DropMonitorMethod::Tam || dm.method != "tam")
        return Status::error(Code::Unimplemented, "standard drop monitoring requires SAI TAM");
    if (bound_) return Status::error(Code::Exists, "drop monitor already active");
    if (auto st = teardown(); !st.isOk()) return st;  // retry any incomplete cleanup
    auto st = setup();
    if (st.isOk()) st = setClasses(dm.classes);
    if (st.isOk()) st = bind(true);
    if (st.isOk()) {
        ctx_.setOid(c.type(), c.key, tam_);
    } else if (auto cleanup = teardown(); !cleanup.isOk()) {
        SD_ERR("%s", cleanup.message.c_str());
    }
    return st;
}

Status StandardDropProgrammer::update(const Change& c) {
    auto& dm = std::get<DropMonitor>(c.obj);
    if (dm.method != "tam") return Status::error(Code::Unimplemented, "cannot change TAM method");
    if (!bound_) return Status::error(Code::NotFound, c.key);
    return dm.classes == active_ ? Status::ok() : setClasses(dm.classes);
}

Status StandardDropProgrammer::remove(const Change& c) {
    if (auto st = teardown(); !st.isOk()) return st;
    ctx_.eraseOid(c.type(), c.key);
    return Status::ok();
}

void StandardDropProgrammer::dump(std::ostream& os) const {
    if (!bound_) return;
    os << "drop_monitor global " << oidStr(tam_) << " tam NET_DM/events";
    for (const auto& cls : active_) os << " " << cls;
    os << "\n";
}

}  // namespace sd::hw
