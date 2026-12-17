#include "hw/sai/programmers/copp/standard.h"

#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

namespace {

constexpr const char* kDefaultGroup = "default";

// COPP_TABLE trap ids, as in SONiC's copporch.
const std::map<std::string, sai_hostif_trap_type_t> kTrapIds = {
    {"stp", SAI_HOSTIF_TRAP_TYPE_STP},
    {"lacp", SAI_HOSTIF_TRAP_TYPE_LACP},
    {"eapol", SAI_HOSTIF_TRAP_TYPE_EAPOL},
    {"lldp", SAI_HOSTIF_TRAP_TYPE_LLDP},
    {"pvrst", SAI_HOSTIF_TRAP_TYPE_PVRST},
    {"igmp_query", SAI_HOSTIF_TRAP_TYPE_IGMP_TYPE_QUERY},
    {"igmp_leave", SAI_HOSTIF_TRAP_TYPE_IGMP_TYPE_LEAVE},
    {"igmp_v1_report", SAI_HOSTIF_TRAP_TYPE_IGMP_TYPE_V1_REPORT},
    {"igmp_v2_report", SAI_HOSTIF_TRAP_TYPE_IGMP_TYPE_V2_REPORT},
    {"igmp_v3_report", SAI_HOSTIF_TRAP_TYPE_IGMP_TYPE_V3_REPORT},
    {"sample_packet", SAI_HOSTIF_TRAP_TYPE_SAMPLEPACKET},
    {"switch_cust_range", SAI_HOSTIF_TRAP_TYPE_SWITCH_CUSTOM_RANGE_BASE},
    {"arp_req", SAI_HOSTIF_TRAP_TYPE_ARP_REQUEST},
    {"arp_resp", SAI_HOSTIF_TRAP_TYPE_ARP_RESPONSE},
    {"dhcp", SAI_HOSTIF_TRAP_TYPE_DHCP},
    {"ospf", SAI_HOSTIF_TRAP_TYPE_OSPF},
    {"pim", SAI_HOSTIF_TRAP_TYPE_PIM},
    {"vrrp", SAI_HOSTIF_TRAP_TYPE_VRRP},
    {"isis", SAI_HOSTIF_TRAP_TYPE_ISIS},
    {"bgp", SAI_HOSTIF_TRAP_TYPE_BGP},
    {"dhcpv6", SAI_HOSTIF_TRAP_TYPE_DHCPV6},
    {"ospfv6", SAI_HOSTIF_TRAP_TYPE_OSPFV6},
    {"vrrpv6", SAI_HOSTIF_TRAP_TYPE_VRRPV6},
    {"bgpv6", SAI_HOSTIF_TRAP_TYPE_BGPV6},
    {"neigh_discovery", SAI_HOSTIF_TRAP_TYPE_IPV6_NEIGHBOR_DISCOVERY},
    {"mld_v1_v2", SAI_HOSTIF_TRAP_TYPE_IPV6_MLD_V1_V2},
    {"mld_v1_report", SAI_HOSTIF_TRAP_TYPE_IPV6_MLD_V1_REPORT},
    {"mld_v1_done", SAI_HOSTIF_TRAP_TYPE_IPV6_MLD_V1_DONE},
    {"mld_v2_report", SAI_HOSTIF_TRAP_TYPE_MLD_V2_REPORT},
    {"ip2me", SAI_HOSTIF_TRAP_TYPE_IP2ME},
    {"ssh", SAI_HOSTIF_TRAP_TYPE_SSH},
    {"snmp", SAI_HOSTIF_TRAP_TYPE_SNMP},
    {"router_custom_range", SAI_HOSTIF_TRAP_TYPE_ROUTER_CUSTOM_RANGE_BASE},
    {"l3_mtu_error", SAI_HOSTIF_TRAP_TYPE_L3_MTU_ERROR},
    {"ttl_error", SAI_HOSTIF_TRAP_TYPE_TTL_ERROR},
    {"udld", SAI_HOSTIF_TRAP_TYPE_UDLD},
    {"bfd", SAI_HOSTIF_TRAP_TYPE_BFD},
    {"bfdv6", SAI_HOSTIF_TRAP_TYPE_BFDV6},
    {"src_nat_miss", SAI_HOSTIF_TRAP_TYPE_SNAT_MISS},
    {"dest_nat_miss", SAI_HOSTIF_TRAP_TYPE_DNAT_MISS},
    {"ldp", SAI_HOSTIF_TRAP_TYPE_LDP},
    {"bfd_micro", SAI_HOSTIF_TRAP_TYPE_BFD_MICRO},
    {"bfdv6_micro", SAI_HOSTIF_TRAP_TYPE_BFDV6_MICRO},
    {"neighbor_miss", SAI_HOSTIF_TRAP_TYPE_NEIGHBOR_MISS},
};

bool packetAction(const std::string& s, int32_t& out) {
    static const std::map<std::string, sai_packet_action_t> m = {
        {"drop", SAI_PACKET_ACTION_DROP},     {"forward", SAI_PACKET_ACTION_FORWARD},
        {"copy", SAI_PACKET_ACTION_COPY},     {"copy_cancel", SAI_PACKET_ACTION_COPY_CANCEL},
        {"trap", SAI_PACKET_ACTION_TRAP},     {"log", SAI_PACKET_ACTION_LOG},
        {"deny", SAI_PACKET_ACTION_DENY},     {"transit", SAI_PACKET_ACTION_TRANSIT},
    };
    auto it = m.find(s);
    if (it == m.end()) return false;
    out = it->second;
    return true;
}

}  // namespace

bool StandardCoppProgrammer::trapType(const std::string& id, sai_hostif_trap_type_t& out) {
    auto it = kTrapIds.find(id);
    if (it == kTrapIds.end()) return false;
    out = it->second;
    return true;
}

Status StandardCoppProgrammer::setPolicerRates(sai_object_id_t oid, const Policer& p) {
    sai_attribute_t a[5] = {saiAttr(SAI_POLICER_ATTR_CIR), saiAttr(SAI_POLICER_ATTR_CBS), saiAttr(SAI_POLICER_ATTR_PIR),
                            saiAttr(SAI_POLICER_ATTR_PBS), saiAttr(SAI_POLICER_ATTR_RED_PACKET_ACTION)};
    a[0].value.u64 = p.cir;
    a[1].value.u64 = p.cbs;
    a[2].value.u64 = p.pir;
    a[3].value.u64 = p.pbs;
    if (!packetAction(p.redAction, a[4].value.s32)) return Status::error(Code::InvalidParam, "red_action " + p.redAction);
    for (auto& attr : a) {
        bool trTcmOnly = attr.id == SAI_POLICER_ATTR_PIR || attr.id == SAI_POLICER_ATTR_PBS;
        if (trTcmOnly && p.mode != "tr_tcm") continue;
        if (auto st = fromSai(ctx_.api.policer->set_policer_attribute(oid, &attr), "set policer"); !st.isOk()) return st;
    }
    return Status::ok();
}

Status StandardCoppProgrammer::setTrapGroup(sai_object_id_t oid, const TrapGroup& g) {
    sai_object_id_t policer = SAI_NULL_OBJECT_ID;
    if (!g.policer.empty()) {
        if (auto st = ctx_.lookup(ObjectType::Policer, g.policer, policer); !st.isOk()) return st;
    }
    auto a = saiAttr(SAI_HOSTIF_TRAP_GROUP_ATTR_QUEUE);
    a.value.u32 = g.queue;
    if (auto st = fromSai(ctx_.api.hostif->set_hostif_trap_group_attribute(oid, &a), "set trap group queue"); !st.isOk()) {
        return st;
    }
    a = saiAttr(SAI_HOSTIF_TRAP_GROUP_ATTR_POLICER);
    a.value.oid = policer;
    return fromSai(ctx_.api.hostif->set_hostif_trap_group_attribute(oid, &a), "set trap group policer");
}

Status StandardCoppProgrammer::create(const Change& c) {
    if (const auto* p = std::get_if<Policer>(&c.obj)) {
        std::vector<sai_attribute_t> attrs;
        auto a = saiAttr(SAI_POLICER_ATTR_METER_TYPE);
        if (p->meterType == "packets") {
            a.value.s32 = SAI_METER_TYPE_PACKETS;
        } else if (p->meterType == "bytes") {
            a.value.s32 = SAI_METER_TYPE_BYTES;
        } else {
            return Status::error(Code::InvalidParam, "meter_type " + p->meterType);
        }
        attrs.push_back(a);
        a = saiAttr(SAI_POLICER_ATTR_MODE);
        if (p->mode == "sr_tcm") {
            a.value.s32 = SAI_POLICER_MODE_SR_TCM;
        } else if (p->mode == "tr_tcm") {
            a.value.s32 = SAI_POLICER_MODE_TR_TCM;
        } else if (p->mode == "storm") {
            a.value.s32 = SAI_POLICER_MODE_STORM_CONTROL;
        } else {
            return Status::error(Code::InvalidParam, "mode " + p->mode);
        }
        attrs.push_back(a);
        a = saiAttr(SAI_POLICER_ATTR_CIR);
        a.value.u64 = p->cir;
        attrs.push_back(a);
        a = saiAttr(SAI_POLICER_ATTR_CBS);
        a.value.u64 = p->cbs;
        attrs.push_back(a);
        if (p->mode == "tr_tcm") {
            a = saiAttr(SAI_POLICER_ATTR_PIR);
            a.value.u64 = p->pir;
            attrs.push_back(a);
            a = saiAttr(SAI_POLICER_ATTR_PBS);
            a.value.u64 = p->pbs;
            attrs.push_back(a);
        }
        a = saiAttr(SAI_POLICER_ATTR_RED_PACKET_ACTION);
        if (!packetAction(p->redAction, a.value.s32)) return Status::error(Code::InvalidParam, "red_action " + p->redAction);
        attrs.push_back(a);
        sai_object_id_t oid;
        auto st = fromSai(ctx_.api.policer->create_policer(&oid, ctx_.switchId, static_cast<uint32_t>(attrs.size()),
                                                           attrs.data()),
                          "create policer " + c.key);
        if (st.isOk()) {
            ctx_.setOid(ObjectType::Policer, c.key, oid);
            policers_[c.key] = *p;
        }
        return st;
    }

    if (const auto* g = std::get_if<TrapGroup>(&c.obj)) {
        if (c.key == kDefaultGroup) {
            auto st = setTrapGroup(ctx_.defaultTrapGroup, *g);
            if (st.isOk()) ctx_.setOid(ObjectType::TrapGroup, c.key, ctx_.defaultTrapGroup);
            return st;
        }
        std::vector<sai_attribute_t> attrs;
        auto a = saiAttr(SAI_HOSTIF_TRAP_GROUP_ATTR_QUEUE);
        a.value.u32 = g->queue;
        attrs.push_back(a);
        if (!g->policer.empty()) {
            a = saiAttr(SAI_HOSTIF_TRAP_GROUP_ATTR_POLICER);
            if (auto st = ctx_.lookup(ObjectType::Policer, g->policer, a.value.oid); !st.isOk()) return st;
            attrs.push_back(a);
        }
        sai_object_id_t oid;
        auto st = fromSai(ctx_.api.hostif->create_hostif_trap_group(&oid, ctx_.switchId,
                                                                    static_cast<uint32_t>(attrs.size()), attrs.data()),
                          "create trap group " + c.key);
        if (st.isOk()) ctx_.setOid(ObjectType::TrapGroup, c.key, oid);
        return st;
    }

    const auto& t = std::get<Trap>(c.obj);
    sai_hostif_trap_type_t type;
    if (!trapType(c.key, type)) return Status::error(Code::InvalidParam, "unknown trap id " + c.key);
    sai_attribute_t attrs[4] = {saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_TYPE), saiAttr(SAI_HOSTIF_TRAP_ATTR_PACKET_ACTION),
                                saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_PRIORITY), saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_GROUP)};
    attrs[0].value.s32 = type;
    if (!packetAction(t.action, attrs[1].value.s32)) return Status::error(Code::InvalidParam, "trap_action " + t.action);
    attrs[2].value.u32 = t.priority;
    if (auto st = ctx_.lookup(ObjectType::TrapGroup, t.group, attrs[3].value.oid); !st.isOk()) return st;
    sai_object_id_t oid;
    auto st = fromSai(ctx_.api.hostif->create_hostif_trap(&oid, ctx_.switchId, 4, attrs), "create trap " + c.key);
    if (st.isOk()) ctx_.setOid(ObjectType::Trap, c.key, oid);
    return st;
}

Status StandardCoppProgrammer::update(const Change& c) {
    sai_object_id_t oid;
    if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);

    if (const auto* p = std::get_if<Policer>(&c.obj)) {
        auto& old = policers_[c.key];
        if (old.meterType != p->meterType || old.mode != p->mode) {
            return Status::error(Code::Unimplemented, "policer " + c.key + ": meter_type and mode are create-only");
        }
        auto st = setPolicerRates(oid, *p);
        if (st.isOk()) old = *p;
        return st;
    }
    if (const auto* g = std::get_if<TrapGroup>(&c.obj)) return setTrapGroup(oid, *g);

    const auto& t = std::get<Trap>(c.obj);
    auto a = saiAttr(SAI_HOSTIF_TRAP_ATTR_PACKET_ACTION);
    if (!packetAction(t.action, a.value.s32)) return Status::error(Code::InvalidParam, "trap_action " + t.action);
    if (auto st = fromSai(ctx_.api.hostif->set_hostif_trap_attribute(oid, &a), "set trap action"); !st.isOk()) return st;
    a = saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_PRIORITY);
    a.value.u32 = t.priority;
    if (auto st = fromSai(ctx_.api.hostif->set_hostif_trap_attribute(oid, &a), "set trap priority"); !st.isOk()) return st;
    a = saiAttr(SAI_HOSTIF_TRAP_ATTR_TRAP_GROUP);
    if (auto st = ctx_.lookup(ObjectType::TrapGroup, t.group, a.value.oid); !st.isOk()) return st;
    return fromSai(ctx_.api.hostif->set_hostif_trap_attribute(oid, &a), "set trap group");
}

Status StandardCoppProgrammer::remove(const Change& c) {
    sai_object_id_t oid;
    if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return Status::error(Code::NotFound, c.key);
    Status st;
    switch (c.type()) {
        case ObjectType::Policer:
            st = fromSai(ctx_.api.policer->remove_policer(oid), "remove policer " + c.key);
            if (st.isOk()) policers_.erase(c.key);
            break;
        case ObjectType::TrapGroup:
            st = c.key == kDefaultGroup ? setTrapGroup(oid, TrapGroup{})
                                        : fromSai(ctx_.api.hostif->remove_hostif_trap_group(oid), "remove trap group " + c.key);
            break;
        case ObjectType::Trap:
            st = fromSai(ctx_.api.hostif->remove_hostif_trap(oid), "remove trap " + c.key);
            break;
        default:
            return Status::error(Code::Internal, "copp programmer: unexpected type");
    }
    if (st.isOk()) ctx_.eraseOid(c.type(), c.key);
    return st;
}

void StandardCoppProgrammer::dump(std::ostream& os) const {
    for (auto t : {ObjectType::Policer, ObjectType::TrapGroup, ObjectType::Trap}) {
        for (const auto& [k, v] : ctx_.oids(t)) os << toString(t) << " " << k << " " << oidStr(v) << "\n";
    }
}

}  // namespace sd::hw
