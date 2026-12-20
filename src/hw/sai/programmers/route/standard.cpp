#include "hw/sai/programmers/route/standard.h"

#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

sai_route_entry_t StandardRouteProgrammer::routeEntry(const std::string& prefix) const {
    sai_route_entry_t e{};
    e.switch_id = ctx_.switchId;
    e.vr_id = ctx_.vr;
    e.destination = toSaiPrefix(prefix);
    return e;
}

Status StandardRouteProgrammer::neighborEntry(const Neighbor& n, sai_neighbor_entry_t& e) const {
    e = {};
    e.switch_id = ctx_.switchId;
    if (auto st = ctx_.lookup(ObjectType::Rif, n.ifname, e.rif_id); !st.isOk()) return st;
    e.ip_address = toSaiIp(n.ip);
    return Status::ok();
}

Status StandardRouteProgrammer::routeAttrs(const Route& r, sai_object_id_t& nextHop, sai_packet_action_t& action) const {
    action = SAI_PACKET_ACTION_FORWARD;
    nextHop = SAI_NULL_OBJECT_ID;
    switch (r.target) {
        case RouteTarget::NextHop: return ctx_.lookup(ObjectType::NextHop, r.targetKey, nextHop);
        case RouteTarget::NextHopGroup: return ctx_.lookup(ObjectType::NextHopGroup, r.targetKey, nextHop);
        case RouteTarget::Rif: return ctx_.lookup(ObjectType::Rif, r.targetKey, nextHop);
        case RouteTarget::Cpu: nextHop = ctx_.cpuPort; return Status::ok();
        case RouteTarget::Drop: action = SAI_PACKET_ACTION_DROP; return Status::ok();
    }
    return Status::error(Code::Internal, "bad route target");
}

Status StandardRouteProgrammer::create(const Change& c) {
    return std::visit(
        [&](const auto& o) -> Status {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, Rif>) {
                sai_object_id_t port;
                if (auto st = ctx_.port(o.port, port); !st.isOk()) return st;
                sai_attribute_t attrs[3] = {saiAttr(SAI_ROUTER_INTERFACE_ATTR_VIRTUAL_ROUTER_ID),
                                            saiAttr(SAI_ROUTER_INTERFACE_ATTR_TYPE),
                                            saiAttr(SAI_ROUTER_INTERFACE_ATTR_PORT_ID)};
                attrs[0].value.oid = ctx_.vr;
                attrs[1].value.s32 = SAI_ROUTER_INTERFACE_TYPE_PORT;
                attrs[2].value.oid = port;
                sai_object_id_t oid;
                auto st = fromSai(ctx_.api.rif->create_router_interface(&oid, ctx_.switchId, 3, attrs),
                                  "create rif " + c.key);
                if (st.isOk()) ctx_.setOid(ObjectType::Rif, c.key, oid);
                return st;
            } else if constexpr (std::is_same_v<T, Neighbor>) {
                sai_neighbor_entry_t e;
                if (auto st = neighborEntry(o, e); !st.isOk()) return st;
                auto attr = saiAttr(SAI_NEIGHBOR_ENTRY_ATTR_DST_MAC_ADDRESS);
                toSaiMac(o.mac, attr.value.mac);
                return fromSai(ctx_.api.neighbor->create_neighbor_entry(&e, 1, &attr), "create neighbor " + c.key);
            } else if constexpr (std::is_same_v<T, NextHop>) {
                sai_object_id_t rif;
                if (auto st = ctx_.lookup(ObjectType::Rif, o.ifname, rif); !st.isOk()) return st;
                sai_attribute_t attrs[3] = {saiAttr(SAI_NEXT_HOP_ATTR_TYPE), saiAttr(SAI_NEXT_HOP_ATTR_IP),
                                            saiAttr(SAI_NEXT_HOP_ATTR_ROUTER_INTERFACE_ID)};
                attrs[0].value.s32 = SAI_NEXT_HOP_TYPE_IP;
                attrs[1].value.ipaddr = toSaiIp(o.ip);
                attrs[2].value.oid = rif;
                sai_object_id_t oid;
                auto st = fromSai(ctx_.api.nextHop->create_next_hop(&oid, ctx_.switchId, 3, attrs),
                                  "create nexthop " + c.key);
                if (st.isOk()) ctx_.setOid(ObjectType::NextHop, c.key, oid);
                return st;
            } else if constexpr (std::is_same_v<T, NextHopGroup>) {
                std::vector<sai_object_id_t> nhs;
                for (const auto& m : o.members) {
                    sai_object_id_t nh;
                    if (auto st = ctx_.lookup(ObjectType::NextHop, m, nh); !st.isOk()) return st;
                    nhs.push_back(nh);
                }
                auto attr = saiAttr(SAI_NEXT_HOP_GROUP_ATTR_TYPE);
                attr.value.s32 = SAI_NEXT_HOP_GROUP_TYPE_DYNAMIC_UNORDERED_ECMP;
                sai_object_id_t group;
                if (auto st = fromSai(ctx_.api.nhg->create_next_hop_group(&group, ctx_.switchId, 1, &attr), "create nhg");
                    !st.isOk()) {
                    return st;
                }
                std::vector<sai_object_id_t> members;
                for (auto nh : nhs) {
                    sai_attribute_t ma[2] = {saiAttr(SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_GROUP_ID),
                                             saiAttr(SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_ID)};
                    ma[0].value.oid = group;
                    ma[1].value.oid = nh;
                    sai_object_id_t member;
                    auto st = fromSai(ctx_.api.nhg->create_next_hop_group_member(&member, ctx_.switchId, 2, ma),
                                      "create nhg member");
                    if (!st.isOk()) {
                        for (auto m : members) ctx_.api.nhg->remove_next_hop_group_member(m);
                        ctx_.api.nhg->remove_next_hop_group(group);
                        return st;
                    }
                    members.push_back(member);
                }
                ctx_.setOid(ObjectType::NextHopGroup, c.key, group);
                groupMembers_[c.key] = std::move(members);
                return Status::ok();
            } else if constexpr (std::is_same_v<T, Route>) {
                sai_object_id_t nh;
                sai_packet_action_t action;
                if (auto st = routeAttrs(o, nh, action); !st.isOk()) return st;
                auto e = routeEntry(o.prefix);
                sai_attribute_t attrs[2] = {saiAttr(SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION),
                                            saiAttr(SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID)};
                attrs[0].value.s32 = action;
                attrs[1].value.oid = nh;
                uint32_t n = nh == SAI_NULL_OBJECT_ID ? 1 : 2;
                return fromSai(ctx_.api.route->create_route_entry(&e, n, attrs), "create route " + c.key);
            } else {
                return Status::error(Code::Internal, "route programmer: unexpected type");
            }
        },
        c.obj);
}

Status StandardRouteProgrammer::update(const Change& c) {
    if (const auto* n = std::get_if<Neighbor>(&c.obj)) {
        sai_neighbor_entry_t e;
        if (auto st = neighborEntry(*n, e); !st.isOk()) return st;
        auto attr = saiAttr(SAI_NEIGHBOR_ENTRY_ATTR_DST_MAC_ADDRESS);
        toSaiMac(n->mac, attr.value.mac);
        return fromSai(ctx_.api.neighbor->set_neighbor_entry_attribute(&e, &attr), "set neighbor " + c.key);
    }
    if (const auto* r = std::get_if<Route>(&c.obj)) {
        sai_object_id_t nh;
        sai_packet_action_t action;
        if (auto st = routeAttrs(*r, nh, action); !st.isOk()) return st;
        auto e = routeEntry(r->prefix);
        auto attr = saiAttr(SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID);
        attr.value.oid = nh;
        if (auto st = fromSai(ctx_.api.route->set_route_entry_attribute(&e, &attr), "set route nexthop " + c.key);
            !st.isOk()) {
            return st;
        }
        attr = saiAttr(SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION);
        attr.value.s32 = action;
        return fromSai(ctx_.api.route->set_route_entry_attribute(&e, &attr), "set route action " + c.key);
    }
    return Status::error(Code::Unimplemented, std::string("update ") + toString(c.type()));
}

Status StandardRouteProgrammer::remove(const Change& c) {
    switch (c.type()) {
        case ObjectType::Route: {
            auto e = routeEntry(std::get<Route>(c.obj).prefix);
            return fromSai(ctx_.api.route->remove_route_entry(&e), "remove route " + c.key);
        }
        case ObjectType::NextHopGroup: {
            sai_object_id_t group;
            if (auto st = ctx_.lookup(ObjectType::NextHopGroup, c.key, group); !st.isOk()) {
                return Status::error(Code::NotFound, c.key);
            }
            auto& members = groupMembers_[c.key];
            while (!members.empty()) {
                auto st = fromSai(ctx_.api.nhg->remove_next_hop_group_member(members.back()), "remove nhg member");
                if (!st.isOk()) return st;
                members.pop_back();
            }
            auto st = fromSai(ctx_.api.nhg->remove_next_hop_group(group), "remove nhg " + c.key);
            if (st.isOk()) {
                ctx_.eraseOid(ObjectType::NextHopGroup, c.key);
                groupMembers_.erase(c.key);
            }
            return st;
        }
        case ObjectType::NextHop:
        case ObjectType::Rif: {
            sai_object_id_t oid;
            if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);
            auto s = c.type() == ObjectType::NextHop ? ctx_.api.nextHop->remove_next_hop(oid)
                                                      : ctx_.api.rif->remove_router_interface(oid);
            auto st = fromSai(s, std::string("remove ") + toString(c.type()) + " " + c.key);
            if (st.isOk()) ctx_.eraseOid(c.type(), c.key);
            return st;
        }
        case ObjectType::Neighbor: {
            sai_neighbor_entry_t e;
            if (!neighborEntry(std::get<Neighbor>(c.obj), e).isOk()) return Status::error(Code::NotFound, c.key);
            return fromSai(ctx_.api.neighbor->remove_neighbor_entry(&e), "remove neighbor " + c.key);
        }
        default:
            return Status::error(Code::Internal, "route programmer: unexpected type");
    }
}

Status StandardRouteProgrammer::verifyRoute(const Route& expected, std::string& difference) const {
    if (!ctx_.api.route || !ctx_.api.route->get_route_entry_attribute) {
        return Status::error(Code::Unimplemented, "SAI route readback");
    }
    // Compare SAI attributes against the expected OID and action. The OID
    // registry maps the expected target only. It is never used as readback.
    auto e = routeEntry(expected.prefix);
    sai_attribute_t attrs[] = {saiAttr(SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION),
                               saiAttr(SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID)};
    sai_object_id_t nh;
    sai_packet_action_t action;
    if (auto st = routeAttrs(expected, nh, action); !st.isOk()) return st;
    // Drop routes are created without a next-hop attribute. Some SAIs
    // (including libsaivs) cannot return an attribute that was never set.
    const bool forward = action == SAI_PACKET_ACTION_FORWARD;
    auto s = ctx_.api.route->get_route_entry_attribute(&e, forward ? 2 : 1, attrs);
    if (forward && s != SAI_STATUS_SUCCESS && s != SAI_STATUS_ITEM_NOT_FOUND) {
        // A route that drifted to DROP may have no next-hop attribute.
        // A successful action-only read can prove that mismatch, but cannot
        // prove a forwarding route is correct when its OID was unreadable.
        auto retry = ctx_.api.route->get_route_entry_attribute(&e, 1, attrs);
        if (retry == SAI_STATUS_SUCCESS && attrs[0].value.s32 != action) s = SAI_STATUS_SUCCESS;
    }
    if (s != SAI_STATUS_SUCCESS) return fromSai(s, "get route " + expected.prefix);
    difference.clear();
    if (attrs[0].value.s32 != action) {
        difference = "expected action=" + std::to_string(action) + ", read action=" + std::to_string(attrs[0].value.s32);
    } else if (forward && attrs[1].value.oid != nh) {
        difference = "expected next_hop=" + oidStr(nh) + ", read next_hop=" + oidStr(attrs[1].value.oid);
    }
    return Status::ok();
}

sai_status_t StandardRouteProgrammer::routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const {
    auto e = routeEntry(prefix);
    auto attr = saiAttr(SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID);
    auto s = ctx_.api.route->get_route_entry_attribute(&e, 1, &attr);
    if (s == SAI_STATUS_SUCCESS) nextHop = attr.value.oid;
    return s;
}

sai_status_t StandardRouteProgrammer::groupMemberCount(const std::string& groupKey, uint32_t& count) const {
    sai_object_id_t group;
    auto members = groupMembers_.find(groupKey);
    if (!ctx_.lookup(ObjectType::NextHopGroup, groupKey, group).isOk() || members == groupMembers_.end()) {
        return SAI_STATUS_ITEM_NOT_FOUND;
    }
    // Read-only group attributes are not implemented by every SAI (libsaivs
    // included), so count members whose stored group id points back here.
    count = 0;
    for (auto member : members->second) {
        auto attr = saiAttr(SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_GROUP_ID);
        auto s = ctx_.api.nhg->get_next_hop_group_member_attribute(member, 1, &attr);
        if (s != SAI_STATUS_SUCCESS) return s;
        if (attr.value.oid == group) ++count;
    }
    return SAI_STATUS_SUCCESS;
}

void StandardRouteProgrammer::dump(std::ostream& os) const {
    for (auto t : {ObjectType::Rif, ObjectType::NextHop}) {
        for (const auto& [k, v] : ctx_.oids(t)) os << toString(t) << " " << k << " " << oidStr(v) << "\n";
    }
    for (const auto& [k, v] : ctx_.oids(ObjectType::NextHopGroup)) {
        auto m = groupMembers_.find(k);
        os << "nhg " << k << " " << oidStr(v) << " members " << (m == groupMembers_.end() ? 0 : m->second.size())
           << "\n";
    }
}

}  // namespace sd::hw
