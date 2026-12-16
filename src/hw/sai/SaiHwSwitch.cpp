#include "hw/sai/SaiHwSwitch.h"

#include <sstream>

#include "common/log.h"
#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

namespace {

// sai_api_initialize() keeps the service table pointer, so the profile must
// outlive the switch. One SAI instance per process.
const std::map<std::string, std::string>* g_profile = nullptr;
std::map<std::string, std::string>::const_iterator g_profileIt;

const char* profileGetValue(sai_switch_profile_id_t, const char* var) {
    if (!g_profile || !var) return nullptr;
    auto it = g_profile->find(var);
    return it == g_profile->end() ? nullptr : it->second.c_str();
}

int profileGetNextValue(sai_switch_profile_id_t, const char** var, const char** value) {
    if (!g_profile) return -1;
    if (!value) {
        g_profileIt = g_profile->begin();
        return 0;
    }
    if (g_profileIt == g_profile->end()) return -1;
    *var = g_profileIt->first.c_str();
    *value = g_profileIt->second.c_str();
    ++g_profileIt;
    return 0;
}

sai_service_method_table_t g_services = {profileGetValue, profileGetNextValue};

}  // namespace

Status fromSai(sai_status_t s, const std::string& what) {
    if (s == SAI_STATUS_SUCCESS) return Status::ok();
    std::string msg = "[SAI] " + what + " status " + std::to_string(s);
    switch (s) {
        case SAI_STATUS_TABLE_FULL:
        case SAI_STATUS_INSUFFICIENT_RESOURCES:
        case SAI_STATUS_NO_MEMORY:
            return Status::error(Code::Full, msg);
        case SAI_STATUS_ITEM_ALREADY_EXISTS:
            return Status::error(Code::Exists, msg);
        case SAI_STATUS_ITEM_NOT_FOUND:
            return Status::error(Code::NotFound, msg);
        case SAI_STATUS_OBJECT_IN_USE:
            return Status::error(Code::InUse, msg);
        case SAI_STATUS_NOT_SUPPORTED:
        case SAI_STATUS_NOT_IMPLEMENTED:
            return Status::error(Code::Unimplemented, msg);
        case SAI_STATUS_INVALID_PARAMETER:
            return Status::error(Code::InvalidParam, msg);
        default:
            break;
    }
    if (SAI_STATUS_IS_INVALID_ATTRIBUTE(s) || SAI_STATUS_IS_INVALID_ATTR_VALUE(s) ||
        SAI_STATUS_IS_UNKNOWN_ATTRIBUTE(s)) {
        return Status::error(Code::InvalidParam, msg);
    }
    if (SAI_STATUS_IS_ATTR_NOT_IMPLEMENTED(s) || SAI_STATUS_IS_ATTR_NOT_SUPPORTED(s)) {
        return Status::error(Code::Unimplemented, msg);
    }
    return Status::error(Code::Internal, msg);
}

SaiHwSwitch::SaiHwSwitch(SaiConfig cfg) : cfg_(std::move(cfg)) {}

SaiHwSwitch::~SaiHwSwitch() {
    if (!initialized_) return;
    if (switch_ != SAI_NULL_OBJECT_ID) switchApi_->remove_switch(switch_);
    sai_api_uninitialize();
    g_profile = nullptr;
}

Status SaiHwSwitch::init() {
    try {
        return initSwitch();
    } catch (const std::exception& e) {
        return Status::error(Code::Internal, std::string("sai init: ") + e.what());
    }
}

Status SaiHwSwitch::initSwitch() {
    g_profile = &cfg_.profile;
    g_profileIt = cfg_.profile.begin();
    if (auto s = sai_api_initialize(0, &g_services); s != SAI_STATUS_SUCCESS) return fromSai(s, "api initialize");
    initialized_ = true;

    struct ApiSlot {
        sai_api_t api;
        void** table;
    } apis[] = {
        {SAI_API_SWITCH, reinterpret_cast<void**>(&switchApi_)},
        {SAI_API_PORT, reinterpret_cast<void**>(&portApi_)},
        {SAI_API_ROUTER_INTERFACE, reinterpret_cast<void**>(&rifApi_)},
        {SAI_API_NEIGHBOR, reinterpret_cast<void**>(&neighborApi_)},
        {SAI_API_NEXT_HOP, reinterpret_cast<void**>(&nextHopApi_)},
        {SAI_API_NEXT_HOP_GROUP, reinterpret_cast<void**>(&nhgApi_)},
        {SAI_API_ROUTE, reinterpret_cast<void**>(&routeApi_)},
    };
    for (auto& a : apis) {
        if (auto s = sai_api_query(a.api, a.table); s != SAI_STATUS_SUCCESS) return fromSai(s, "api query");
    }

    sai_attribute_t attrs[2];
    attrs[0].id = SAI_SWITCH_ATTR_INIT_SWITCH;
    attrs[0].value.booldata = true;
    attrs[1].id = SAI_SWITCH_ATTR_SRC_MAC_ADDRESS;
    toSaiMac(cfg_.srcMac, attrs[1].value.mac);
    if (auto s = switchApi_->create_switch(&switch_, 2, attrs); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "create switch");
    }

    sai_attribute_t a;
    a.id = SAI_SWITCH_ATTR_DEFAULT_VIRTUAL_ROUTER_ID;
    if (auto s = switchApi_->get_switch_attribute(switch_, 1, &a); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "get default vr");
    }
    vr_ = a.value.oid;
    a.id = SAI_SWITCH_ATTR_CPU_PORT;
    if (auto s = switchApi_->get_switch_attribute(switch_, 1, &a); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "get cpu port");
    }
    cpuPort_ = a.value.oid;

    std::vector<sai_object_id_t> portList(1024);
    a.id = SAI_SWITCH_ATTR_PORT_LIST;
    a.value.objlist.count = static_cast<uint32_t>(portList.size());
    a.value.objlist.list = portList.data();
    if (auto s = switchApi_->get_switch_attribute(switch_, 1, &a); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "get port list");
    }
    portList.resize(a.value.objlist.count);

    for (auto port : portList) {
        uint32_t lanes[16];
        sai_attribute_t la;
        la.id = SAI_PORT_ATTR_HW_LANE_LIST;
        la.value.u32list.count = 16;
        la.value.u32list.list = lanes;
        if (auto s = portApi_->get_port_attribute(port, 1, &la); s != SAI_STATUS_SUCCESS) {
            return fromSai(s, "get port lanes");
        }
        if (la.value.u32list.count == 0) continue;
        ports_["Ethernet" + std::to_string(lanes[0] - 1)] = port;
    }
    SD_INFO("sai switch %s ready, %zu ports", oidStr(switch_).c_str(), ports_.size());
    return Status::ok();
}

ApplyResult SaiHwSwitch::apply(const StateDelta& delta) {
    ApplyResult result;
    result.results.reserve(delta.size());
    for (const auto& c : delta) {
        switch (c.op) {
            case Op::Create: result.results.push_back(create(c)); break;
            case Op::Update: result.results.push_back(update(c)); break;
            case Op::Remove: result.results.push_back(remove(c)); break;
        }
    }
    return result;
}

Status SaiHwSwitch::lookup(ObjectType t, const std::string& key, sai_object_id_t& oid) const {
    const std::map<std::string, sai_object_id_t>* m = nullptr;
    switch (t) {
        case ObjectType::Rif: m = &rifs_; break;
        case ObjectType::NextHop: m = &nextHops_; break;
        case ObjectType::NextHopGroup: m = &groups_; break;
        default: return Status::error(Code::Internal, "no oid for type");
    }
    auto it = m->find(key);
    if (it == m->end()) {
        return Status::error(Code::NotExecuted, std::string(toString(t)) + " " + key + " not programmed");
    }
    oid = it->second;
    return Status::ok();
}

sai_object_id_t SaiHwSwitch::oidOf(ObjectType t, const std::string& key) const {
    sai_object_id_t oid = SAI_NULL_OBJECT_ID;
    lookup(t, key, oid);
    return oid;
}

sai_route_entry_t SaiHwSwitch::routeEntry(const std::string& prefix) const {
    sai_route_entry_t e{};
    e.switch_id = switch_;
    e.vr_id = vr_;
    e.destination = toSaiPrefix(prefix);
    return e;
}

sai_neighbor_entry_t SaiHwSwitch::neighborEntry(const Neighbor& n) const {
    sai_neighbor_entry_t e{};
    e.switch_id = switch_;
    e.rif_id = rifs_.at(n.ifname);
    e.ip_address = toSaiIp(n.ip);
    return e;
}

Status SaiHwSwitch::routeAttrs(const Route& r, sai_object_id_t& nextHop, sai_packet_action_t& action) const {
    action = SAI_PACKET_ACTION_FORWARD;
    nextHop = SAI_NULL_OBJECT_ID;
    switch (r.target) {
        case RouteTarget::NextHop: return lookup(ObjectType::NextHop, r.targetKey, nextHop);
        case RouteTarget::NextHopGroup: return lookup(ObjectType::NextHopGroup, r.targetKey, nextHop);
        case RouteTarget::Rif: return lookup(ObjectType::Rif, r.targetKey, nextHop);
        case RouteTarget::Cpu: nextHop = cpuPort_; return Status::ok();
        case RouteTarget::Drop: action = SAI_PACKET_ACTION_DROP; return Status::ok();
    }
    return Status::error(Code::Internal, "bad route target");
}

Status SaiHwSwitch::create(const Change& c) {
    return std::visit(
        [&](const auto& o) -> Status {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, Rif>) {
                auto port = ports_.find(o.port);
                if (port == ports_.end()) return Status::error(Code::InvalidParam, "unknown port " + o.port);
                sai_attribute_t attrs[3];
                attrs[0].id = SAI_ROUTER_INTERFACE_ATTR_VIRTUAL_ROUTER_ID;
                attrs[0].value.oid = vr_;
                attrs[1].id = SAI_ROUTER_INTERFACE_ATTR_TYPE;
                attrs[1].value.s32 = SAI_ROUTER_INTERFACE_TYPE_PORT;
                attrs[2].id = SAI_ROUTER_INTERFACE_ATTR_PORT_ID;
                attrs[2].value.oid = port->second;
                sai_object_id_t oid;
                auto st = fromSai(rifApi_->create_router_interface(&oid, switch_, 3, attrs), "create rif " + c.key);
                if (st.isOk()) rifs_[c.key] = oid;
                return st;
            } else if constexpr (std::is_same_v<T, Neighbor>) {
                if (!rifs_.count(o.ifname)) return Status::error(Code::NotExecuted, "rif " + o.ifname);
                auto e = neighborEntry(o);
                sai_attribute_t attr;
                attr.id = SAI_NEIGHBOR_ENTRY_ATTR_DST_MAC_ADDRESS;
                toSaiMac(o.mac, attr.value.mac);
                return fromSai(neighborApi_->create_neighbor_entry(&e, 1, &attr), "create neighbor " + c.key);
            } else if constexpr (std::is_same_v<T, NextHop>) {
                sai_object_id_t rif;
                if (auto st = lookup(ObjectType::Rif, o.ifname, rif); !st.isOk()) return st;
                sai_attribute_t attrs[3];
                attrs[0].id = SAI_NEXT_HOP_ATTR_TYPE;
                attrs[0].value.s32 = SAI_NEXT_HOP_TYPE_IP;
                attrs[1].id = SAI_NEXT_HOP_ATTR_IP;
                attrs[1].value.ipaddr = toSaiIp(o.ip);
                attrs[2].id = SAI_NEXT_HOP_ATTR_ROUTER_INTERFACE_ID;
                attrs[2].value.oid = rif;
                sai_object_id_t oid;
                auto st = fromSai(nextHopApi_->create_next_hop(&oid, switch_, 3, attrs), "create nexthop " + c.key);
                if (st.isOk()) nextHops_[c.key] = oid;
                return st;
            } else if constexpr (std::is_same_v<T, NextHopGroup>) {
                std::vector<sai_object_id_t> nhs;
                for (const auto& m : o.members) {
                    sai_object_id_t nh;
                    if (auto st = lookup(ObjectType::NextHop, m, nh); !st.isOk()) return st;
                    nhs.push_back(nh);
                }
                sai_attribute_t attr;
                attr.id = SAI_NEXT_HOP_GROUP_ATTR_TYPE;
                attr.value.s32 = SAI_NEXT_HOP_GROUP_TYPE_DYNAMIC_UNORDERED_ECMP;
                sai_object_id_t group;
                if (auto st = fromSai(nhgApi_->create_next_hop_group(&group, switch_, 1, &attr), "create nhg");
                    !st.isOk()) {
                    return st;
                }
                std::vector<sai_object_id_t> members;
                for (auto nh : nhs) {
                    sai_attribute_t ma[2];
                    ma[0].id = SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_GROUP_ID;
                    ma[0].value.oid = group;
                    ma[1].id = SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_ID;
                    ma[1].value.oid = nh;
                    sai_object_id_t member;
                    auto st = fromSai(nhgApi_->create_next_hop_group_member(&member, switch_, 2, ma), "create nhg member");
                    if (!st.isOk()) {
                        for (auto m : members) nhgApi_->remove_next_hop_group_member(m);
                        nhgApi_->remove_next_hop_group(group);
                        return st;
                    }
                    members.push_back(member);
                }
                groups_[c.key] = group;
                groupMembers_[c.key] = std::move(members);
                return Status::ok();
            } else if constexpr (std::is_same_v<T, Route>) {
                sai_object_id_t nh;
                sai_packet_action_t action;
                if (auto st = routeAttrs(o, nh, action); !st.isOk()) return st;
                auto e = routeEntry(o.prefix);
                sai_attribute_t attrs[2];
                attrs[0].id = SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION;
                attrs[0].value.s32 = action;
                attrs[1].id = SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID;
                attrs[1].value.oid = nh;
                uint32_t n = nh == SAI_NULL_OBJECT_ID ? 1 : 2;
                return fromSai(routeApi_->create_route_entry(&e, n, attrs), "create route " + c.key);
            }
        },
        c.obj);
}

Status SaiHwSwitch::update(const Change& c) {
    if (const auto* n = std::get_if<Neighbor>(&c.obj)) {
        auto e = neighborEntry(*n);
        sai_attribute_t attr;
        attr.id = SAI_NEIGHBOR_ENTRY_ATTR_DST_MAC_ADDRESS;
        toSaiMac(n->mac, attr.value.mac);
        return fromSai(neighborApi_->set_neighbor_entry_attribute(&e, &attr), "set neighbor " + c.key);
    }
    if (const auto* r = std::get_if<Route>(&c.obj)) {
        sai_object_id_t nh;
        sai_packet_action_t action;
        if (auto st = routeAttrs(*r, nh, action); !st.isOk()) return st;
        auto e = routeEntry(r->prefix);
        sai_attribute_t attr;
        attr.id = SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID;
        attr.value.oid = nh;
        if (auto st = fromSai(routeApi_->set_route_entry_attribute(&e, &attr), "set route nexthop " + c.key);
            !st.isOk()) {
            return st;
        }
        attr.id = SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION;
        attr.value.s32 = action;
        return fromSai(routeApi_->set_route_entry_attribute(&e, &attr), "set route action " + c.key);
    }
    return Status::error(Code::Unimplemented, std::string("update ") + toString(c.type()));
}

Status SaiHwSwitch::remove(const Change& c) {
    switch (c.type()) {
        case ObjectType::Route: {
            auto e = routeEntry(std::get<Route>(c.obj).prefix);
            return fromSai(routeApi_->remove_route_entry(&e), "remove route " + c.key);
        }
        case ObjectType::NextHopGroup: {
            auto g = groups_.find(c.key);
            if (g == groups_.end()) return Status::error(Code::NotFound, c.key);
            auto& members = groupMembers_[c.key];
            while (!members.empty()) {
                auto st = fromSai(nhgApi_->remove_next_hop_group_member(members.back()), "remove nhg member");
                if (!st.isOk()) return st;
                members.pop_back();
            }
            auto st = fromSai(nhgApi_->remove_next_hop_group(g->second), "remove nhg " + c.key);
            if (st.isOk()) {
                groups_.erase(g);
                groupMembers_.erase(c.key);
            }
            return st;
        }
        case ObjectType::NextHop: {
            auto it = nextHops_.find(c.key);
            if (it == nextHops_.end()) return Status::error(Code::NotFound, c.key);
            auto st = fromSai(nextHopApi_->remove_next_hop(it->second), "remove nexthop " + c.key);
            if (st.isOk()) nextHops_.erase(it);
            return st;
        }
        case ObjectType::Neighbor: {
            const auto& n = std::get<Neighbor>(c.obj);
            if (!rifs_.count(n.ifname)) return Status::error(Code::NotFound, c.key);
            auto e = neighborEntry(n);
            return fromSai(neighborApi_->remove_neighbor_entry(&e), "remove neighbor " + c.key);
        }
        case ObjectType::Rif: {
            auto it = rifs_.find(c.key);
            if (it == rifs_.end()) return Status::error(Code::NotFound, c.key);
            auto st = fromSai(rifApi_->remove_router_interface(it->second), "remove rif " + c.key);
            if (st.isOk()) rifs_.erase(it);
            return st;
        }
    }
    return Status::error(Code::Internal, "bad type");
}

sai_status_t SaiHwSwitch::routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const {
    auto e = routeEntry(prefix);
    sai_attribute_t attr;
    attr.id = SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID;
    auto s = routeApi_->get_route_entry_attribute(&e, 1, &attr);
    if (s == SAI_STATUS_SUCCESS) nextHop = attr.value.oid;
    return s;
}

sai_status_t SaiHwSwitch::groupMemberCount(const std::string& groupKey, uint32_t& count) const {
    auto g = groups_.find(groupKey);
    if (g == groups_.end()) return SAI_STATUS_ITEM_NOT_FOUND;
    // Read-only group attributes are not implemented by every SAI (libsaivs
    // included), so count members whose stored group id points back here.
    count = 0;
    for (auto member : groupMembers_.at(groupKey)) {
        sai_attribute_t attr;
        attr.id = SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_GROUP_ID;
        auto s = nhgApi_->get_next_hop_group_member_attribute(member, 1, &attr);
        if (s != SAI_STATUS_SUCCESS) return s;
        if (attr.value.oid == g->second) ++count;
    }
    return SAI_STATUS_SUCCESS;
}

std::string SaiHwSwitch::dump() const {
    std::ostringstream os;
    for (const auto& [k, v] : rifs_) os << "rif " << k << " " << oidStr(v) << "\n";
    for (const auto& [k, v] : nextHops_) os << "nexthop " << k << " " << oidStr(v) << "\n";
    for (const auto& [k, v] : groups_) {
        os << "nhg " << k << " " << oidStr(v) << " members " << groupMembers_.at(k).size() << "\n";
    }
    return os.str();
}

}  // namespace sd::hw
