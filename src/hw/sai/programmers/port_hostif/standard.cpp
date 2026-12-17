#include "hw/sai/programmers/port_hostif/standard.h"

#include <cstring>

#include "common/log.h"
#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

namespace {

// Ethernet header, FCS and one VLAN tag on top of the IP MTU, as orchagent does.
constexpr uint32_t kMtuOverhead = 14 + 4 + 4;

}  // namespace

Status StandardPortProgrammer::init() {
    // Punted packets go to the netdev of their ingress port.
    sai_attribute_t attrs[2] = {saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_TYPE),
                                saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_CHANNEL_TYPE)};
    attrs[0].value.s32 = SAI_HOSTIF_TABLE_ENTRY_TYPE_WILDCARD;
    attrs[1].value.s32 = SAI_HOSTIF_TABLE_ENTRY_CHANNEL_TYPE_NETDEV_PHYSICAL_PORT;
    sai_object_id_t entry;
    auto st = fromSai(ctx_.api.hostif->create_hostif_table_entry(&entry, ctx_.switchId, 2, attrs),
                      "create default hostif table entry");
    if (!st.isOk()) SD_WARN("%s", st.message.c_str());
    return Status::ok();
}

Status StandardPortProgrammer::setPortAttrs(sai_object_id_t port, const Port& p, const Port* old) {
    if (!old || old->mtu != p.mtu) {
        auto a = saiAttr(SAI_PORT_ATTR_MTU);
        a.value.u32 = p.mtu + kMtuOverhead;
        if (auto st = fromSai(ctx_.api.port->set_port_attribute(port, &a), "set port mtu"); !st.isOk()) return st;
    }
    if (!old || old->adminUp != p.adminUp) {
        auto a = saiAttr(SAI_PORT_ATTR_ADMIN_STATE);
        a.value.booldata = p.adminUp;
        if (auto st = fromSai(ctx_.api.port->set_port_attribute(port, &a), "set port admin"); !st.isOk()) return st;
    }
    return Status::ok();
}

Status StandardPortProgrammer::setHostifOper(sai_object_id_t hostif, bool up) {
    auto a = saiAttr(SAI_HOSTIF_ATTR_OPER_STATUS);
    a.value.booldata = up;
    return fromSai(ctx_.api.hostif->set_hostif_attribute(hostif, &a), "set hostif oper status");
}

Status StandardPortProgrammer::createHwPort(const std::string& name, const Port& p) {
    std::vector<uint32_t> lanes = p.lanes;
    sai_attribute_t attrs[2] = {saiAttr(SAI_PORT_ATTR_HW_LANE_LIST), saiAttr(SAI_PORT_ATTR_SPEED)};
    attrs[0].value.u32list.count = static_cast<uint32_t>(lanes.size());
    attrs[0].value.u32list.list = lanes.data();
    attrs[1].value.u32 = p.speed;
    sai_object_id_t port;
    auto st = fromSai(ctx_.api.port->create_port(&port, ctx_.switchId, 2, attrs), "create port " + name);
    if (!st.isOk()) return st;
    ctx_.addHwPort(port, p.lanes);
    created_.insert(port);
    return Status::ok();
}

Status StandardPortProgrammer::create(const Change& c) {
    if (const auto* p = std::get_if<Port>(&c.obj)) {
        sai_object_id_t port;
        auto st = ctx_.bindPort(c.key, p->lanes, port);
        if (st.code == Code::NotFound) {
            // Lanes no hardware port owns yet, as orchagent's portsorch handles them.
            if (st = createHwPort(c.key, *p); !st.isOk()) return st;
            st = ctx_.bindPort(c.key, p->lanes, port);
        }
        if (!st.isOk()) return st;
        if (auto st = setPortAttrs(port, *p, nullptr); !st.isOk()) {
            ctx_.unbindPort(c.key);
            return st;
        }
        ctx_.setOid(ObjectType::Port, c.key, port);
        ports_[c.key] = *p;
        return Status::ok();
    }
    const auto& h = std::get<Hostif>(c.obj);
    sai_object_id_t port;
    if (auto st = ctx_.lookup(ObjectType::Port, h.port, port); !st.isOk()) return st;
    sai_attribute_t attrs[3] = {saiAttr(SAI_HOSTIF_ATTR_TYPE), saiAttr(SAI_HOSTIF_ATTR_OBJ_ID),
                                saiAttr(SAI_HOSTIF_ATTR_NAME)};
    attrs[0].value.s32 = SAI_HOSTIF_TYPE_NETDEV;
    attrs[1].value.oid = port;
    if (h.port.size() >= SAI_HOSTIF_NAME_SIZE) return Status::error(Code::InvalidParam, "netdev name too long: " + h.port);
    std::strncpy(attrs[2].value.chardata, h.port.c_str(), SAI_HOSTIF_NAME_SIZE - 1);
    sai_object_id_t hostif;
    auto st = fromSai(ctx_.api.hostif->create_hostif(&hostif, ctx_.switchId, 3, attrs), "create hostif " + c.key);
    if (!st.isOk()) return st;
    ctx_.setOid(ObjectType::Hostif, c.key, hostif);

    // A state change notification may have come before the host interface existed.
    auto oper = saiAttr(SAI_PORT_ATTR_OPER_STATUS);
    if (ctx_.api.port->get_port_attribute(port, 1, &oper) == SAI_STATUS_SUCCESS) {
        setHostifOper(hostif, oper.value.s32 == SAI_PORT_OPER_STATUS_UP);
    }
    return Status::ok();
}

Status StandardPortProgrammer::update(const Change& c) {
    if (const auto* p = std::get_if<Port>(&c.obj)) {
        auto old = ports_.find(c.key);
        if (old == ports_.end()) return Status::error(Code::NotFound, c.key);
        if (old->second.lanes != p->lanes) {
            return Status::error(Code::Unimplemented, "port " + c.key + ": changing lanes needs port breakout support");
        }
        sai_object_id_t port;
        if (auto st = ctx_.lookup(ObjectType::Port, c.key, port); !st.isOk()) return st;
        if (auto st = setPortAttrs(port, *p, &old->second); !st.isOk()) return st;
        old->second = *p;
        return Status::ok();
    }
    return Status::ok();  // host interfaces have no mutable fields
}

Status StandardPortProgrammer::remove(const Change& c) {
    sai_object_id_t oid;
    if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);
    if (c.type() == ObjectType::Hostif) {
        auto st = fromSai(ctx_.api.hostif->remove_hostif(oid), "remove hostif " + c.key);
        if (st.isOk()) ctx_.eraseOid(ObjectType::Hostif, c.key);
        return st;
    }
    auto a = saiAttr(SAI_PORT_ATTR_ADMIN_STATE);
    a.value.booldata = false;
    if (auto st = fromSai(ctx_.api.port->set_port_attribute(oid, &a), "set port admin down"); !st.isOk()) return st;
    if (created_.count(oid)) {
        // The SAI may refuse while the port's own queues and scheduler groups exist;
        // the port then stays, unbound and down, and is reused for the same lanes.
        if (auto st = fromSai(ctx_.api.port->remove_port(oid), "remove port " + c.key); st.isOk()) {
            created_.erase(oid);
            ctx_.removeHwPort(oid);
        } else {
            SD_WARN("%s; keeping it down", st.message.c_str());
        }
    }
    ctx_.unbindPort(c.key);
    ctx_.eraseOid(ObjectType::Port, c.key);
    ports_.erase(c.key);
    return Status::ok();
}

std::string StandardPortProgrammer::operStatusChanged(sai_object_id_t port, bool up) {
    for (const auto& [name, oid] : ctx_.oids(ObjectType::Port)) {
        if (oid != port) continue;
        sai_object_id_t hostif;
        if (ctx_.lookup(ObjectType::Hostif, name, hostif).isOk()) {
            auto st = setHostifOper(hostif, up);
            if (!st.isOk()) SD_WARN("%s: %s", name.c_str(), st.message.c_str());
        }
        return name;
    }
    return "";
}

void StandardPortProgrammer::dump(std::ostream& os) const {
    for (const auto& [k, v] : ctx_.oids(ObjectType::Port)) os << "port " << k << " " << oidStr(v) << "\n";
    for (const auto& [k, v] : ctx_.oids(ObjectType::Hostif)) os << "hostif " << k << " " << oidStr(v) << "\n";
}

}  // namespace sd::hw
