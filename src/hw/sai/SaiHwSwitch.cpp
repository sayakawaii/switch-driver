#include "hw/sai/SaiHwSwitch.h"

#include <sstream>

#include "common/log.h"
#include "hw/sai/convert.h"
#include "hw/sai/programmers/port_hostif/standard.h"
#include "hw/sai/programmers/route/standard.h"

namespace sd::hw {

using namespace sd::core;

namespace {

// sai_api_initialize() keeps the service table pointer, so the profile must
// outlive the switch. One SAI instance per process.
const std::map<std::string, std::string>* g_profile = nullptr;
std::map<std::string, std::string>::const_iterator g_profileIt;
SaiHwSwitch* g_instance = nullptr;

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

SaiConfig SaiConfig::fromPlatform(const Platform& p) {
    SaiConfig cfg;
    cfg.profile = p.saiProfile;
    cfg.caps = p.caps;
    cfg.programmers = p.programmers;
    return cfg;
}

SaiHwSwitch::SaiHwSwitch(SaiConfig cfg) : cfg_(std::move(cfg)), ctx_(cfg_.caps) {}

SaiHwSwitch::~SaiHwSwitch() {
    if (g_instance == this) g_instance = nullptr;
    if (!initialized_) return;
    programmers_.clear();
    if (ctx_.switchId != SAI_NULL_OBJECT_ID) ctx_.api.sw->remove_switch(ctx_.switchId);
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

void SaiHwSwitch::onPortState(uint32_t count, const sai_port_oper_status_notification_t* data) {
    auto* self = g_instance;
    if (!self) return;
    {
        std::lock_guard<std::mutex> lock(self->eventsMutex_);
        for (uint32_t i = 0; i < count; ++i) {
            self->events_.emplace_back(data[i].port_id, data[i].port_state == SAI_PORT_OPER_STATUS_UP);
        }
    }
    if (self->notify_) self->notify_();
}

Status SaiHwSwitch::initSwitch() {
    g_profile = &cfg_.profile;
    g_profileIt = cfg_.profile.begin();
    g_instance = this;
    if (auto s = sai_api_initialize(0, &g_services); s != SAI_STATUS_SUCCESS) return fromSai(s, "api initialize");
    initialized_ = true;
    // libsaivs requires an initialized API even for the version query.
    // Reject a mismatched library before obtaining function tables or
    // creating a switch, including when a vendor SDK is linked.
    sai_api_version_t version{};
    if (sai_query_api_version(&version) != SAI_STATUS_SUCCESS || version != SAI_API_VERSION) {
        return Status::error(Code::InvalidParam, "SAI API mismatch: headers " +
            std::to_string(SAI_API_VERSION) + ", library " + std::to_string(version));
    }

    auto& api = ctx_.api;
    struct ApiSlot {
        sai_api_t api;
        void** table;
    } apis[] = {
        {SAI_API_SWITCH, reinterpret_cast<void**>(&api.sw)},
        {SAI_API_PORT, reinterpret_cast<void**>(&api.port)},
        {SAI_API_ROUTER_INTERFACE, reinterpret_cast<void**>(&api.rif)},
        {SAI_API_NEIGHBOR, reinterpret_cast<void**>(&api.neighbor)},
        {SAI_API_NEXT_HOP, reinterpret_cast<void**>(&api.nextHop)},
        {SAI_API_NEXT_HOP_GROUP, reinterpret_cast<void**>(&api.nhg)},
        {SAI_API_ROUTE, reinterpret_cast<void**>(&api.route)},
        {SAI_API_HOSTIF, reinterpret_cast<void**>(&api.hostif)},
        {SAI_API_POLICER, reinterpret_cast<void**>(&api.policer)},
        {SAI_API_QOS_MAP, reinterpret_cast<void**>(&api.qosMap)},
        {SAI_API_SCHEDULER, reinterpret_cast<void**>(&api.scheduler)},
        {SAI_API_WRED, reinterpret_cast<void**>(&api.wred)},
        {SAI_API_QUEUE, reinterpret_cast<void**>(&api.queue)},
    };
    for (auto& a : apis) {
        if (auto s = sai_api_query(a.api, a.table); s != SAI_STATUS_SUCCESS) return fromSai(s, "api query");
    }
    // Missing optional APIs should only fail the requested feature.
    if (sai_api_query(SAI_API_SAMPLEPACKET, reinterpret_cast<void**>(&api.samplepacket)) != SAI_STATUS_SUCCESS)
        api.samplepacket = nullptr;
    if (cfg_.caps.dropMonitor == DropMonitorMethod::Tam &&
        sai_api_query(SAI_API_TAM, reinterpret_cast<void**>(&api.tam)) != SAI_STATUS_SUCCESS)
        api.tam = nullptr;

    sai_attribute_t attrs[3] = {saiAttr(SAI_SWITCH_ATTR_INIT_SWITCH), saiAttr(SAI_SWITCH_ATTR_SRC_MAC_ADDRESS),
                                saiAttr(SAI_SWITCH_ATTR_PORT_STATE_CHANGE_NOTIFY)};
    attrs[0].value.booldata = true;
    toSaiMac(cfg_.srcMac, attrs[1].value.mac);
    attrs[2].value.ptr = reinterpret_cast<sai_pointer_t>(&SaiHwSwitch::onPortState);
    if (auto s = api.sw->create_switch(&ctx_.switchId, 3, attrs); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "create switch");
    }

    auto getOid = [&](sai_attr_id_t id, sai_object_id_t& out, const char* what) {
        auto a = saiAttr(id);
        auto st = fromSai(api.sw->get_switch_attribute(ctx_.switchId, 1, &a), what);
        if (st.isOk()) out = a.value.oid;
        return st;
    };
    if (auto st = getOid(SAI_SWITCH_ATTR_DEFAULT_VIRTUAL_ROUTER_ID, ctx_.vr, "get default vr"); !st.isOk()) return st;
    if (auto st = getOid(SAI_SWITCH_ATTR_CPU_PORT, ctx_.cpuPort, "get cpu port"); !st.isOk()) return st;
    if (auto st = getOid(SAI_SWITCH_ATTR_DEFAULT_TRAP_GROUP, ctx_.defaultTrapGroup, "get default trap group");
        !st.isOk()) {
        return st;
    }

    std::vector<sai_object_id_t> portList(1024);
    auto a = saiAttr(SAI_SWITCH_ATTR_PORT_LIST);
    a.value.objlist.count = static_cast<uint32_t>(portList.size());
    a.value.objlist.list = portList.data();
    if (auto s = api.sw->get_switch_attribute(ctx_.switchId, 1, &a); s != SAI_STATUS_SUCCESS) {
        return fromSai(s, "get port list");
    }
    portList.resize(a.value.objlist.count);
    for (auto port : portList) {
        uint32_t lanes[16];
        auto la = saiAttr(SAI_PORT_ATTR_HW_LANE_LIST);
        la.value.u32list.count = 16;
        la.value.u32list.list = lanes;
        if (auto s = api.port->get_port_attribute(port, 1, &la); s != SAI_STATUS_SUCCESS) {
            return fromSai(s, "get port lanes");
        }
        ctx_.addHwPort(port, std::vector<uint32_t>(lanes, lanes + la.value.u32list.count));
    }

    for (const auto& f : saiFeatures()) {
        auto it = cfg_.programmers.find(f.name);
        std::string impl = it == cfg_.programmers.end() ? "standard" : it->second;
        auto p = makeProgrammer(f.name, impl, ctx_);
        if (!p) return Status::error(Code::InvalidParam, "no programmer " + impl + " for feature " + f.name);
        if (auto st = p->init(); !st.isOk()) return st;
        for (auto t : f.types) byType_[static_cast<size_t>(t)] = p.get();
        if (f.name == "route") route_ = dynamic_cast<StandardRouteProgrammer*>(p.get());
        if (f.name == "port_hostif") port_ = dynamic_cast<StandardPortProgrammer*>(p.get());
        SD_INFO("feature %s: %s programmer", f.name.c_str(), impl.c_str());
        programmers_.push_back(std::move(p));
    }

    SD_INFO("sai switch %s ready (%s), %zu ports", oidStr(ctx_.switchId).c_str(), cfg_.caps.chip.c_str(),
            portList.size());
    return Status::ok();
}

Status SaiHwSwitch::apply(const Change& c) {
    auto* p = byType_[static_cast<size_t>(c.type())];
    if (!p) return Status::error(Code::Internal, std::string("no programmer for ") + toString(c.type()));
    switch (c.op) {
        case Op::Create: return p->create(c);
        case Op::Update: return p->update(c);
        case Op::Remove: return p->remove(c);
    }
    return Status::error(Code::Internal, "bad op");
}

ApplyResult SaiHwSwitch::apply(const StateDelta& delta) {
    ApplyResult result;
    result.results.reserve(delta.size());
    for (const auto& c : delta) result.results.push_back(apply(c));
    return result;
}

Status SaiHwSwitch::queueStats(const std::string& port, uint32_t index, QueueStats& out) const {
    sai_object_id_t p, q;
    if (auto st = ctx_.port(port, p); !st.isOk()) return st;
    if (auto st = ctx_.queue(p, index, q); !st.isOk()) return st;
    sai_stat_id_t ids[] = {SAI_QUEUE_STAT_PACKETS, SAI_QUEUE_STAT_BYTES, SAI_QUEUE_STAT_DROPPED_PACKETS,
                           SAI_QUEUE_STAT_WRED_ECN_MARKED_PACKETS};
    uint64_t v[4] = {};
    if (auto st = fromSai(ctx_.api.queue->get_queue_stats(q, 4, ids, v), "get queue stats"); !st.isOk()) return st;
    out = {v[0], v[1], v[2], v[3]};
    return Status::ok();
}

void SaiHwSwitch::setEventNotifier(std::function<void()> notify) {
    std::lock_guard<std::mutex> lock(eventsMutex_);
    notify_ = std::move(notify);
}

std::vector<PortOperEvent> SaiHwSwitch::processPortEvents() {
    std::vector<std::pair<sai_object_id_t, bool>> events;
    {
        std::lock_guard<std::mutex> lock(eventsMutex_);
        events.swap(events_);
    }
    std::vector<PortOperEvent> out;
    for (const auto& [oid, up] : events) {
        auto name = port_ ? port_->operStatusChanged(oid, up) : "";
        if (!name.empty()) out.push_back({name, up});
    }
    return out;
}

Status SaiHwSwitch::verifyRoute(const Route& expected, std::string& difference) const {
    if (!route_) return Status::error(Code::Unimplemented, "route programmer readback");
    return route_->verifyRoute(expected, difference);
}

sai_status_t SaiHwSwitch::routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const {
    return route_ ? route_->routeNextHop(prefix, nextHop) : SAI_STATUS_NOT_IMPLEMENTED;
}

sai_status_t SaiHwSwitch::groupMemberCount(const std::string& groupKey, uint32_t& count) const {
    return route_ ? route_->groupMemberCount(groupKey, count) : SAI_STATUS_NOT_IMPLEMENTED;
}

std::string SaiHwSwitch::dump() const {
    std::ostringstream os;
    for (const auto& p : programmers_) p->dump(os);
    return os.str();
}

}  // namespace sd::hw
