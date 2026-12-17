#include "hw/sai/SaiContext.h"

namespace sd::hw {

using namespace sd::core;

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

void SaiContext::addHwPort(sai_object_id_t oid, const std::vector<uint32_t>& lanes) {
    if (lanes.empty()) return;
    for (auto l : lanes) laneToPort_[l] = oid;
    defaultNames_["Ethernet" + std::to_string(lanes[0] - 1)] = oid;
}

Status SaiContext::bindPort(const std::string& name, const std::vector<uint32_t>& lanes, sai_object_id_t& oid) {
    if (lanes.empty()) return Status::error(Code::InvalidParam, "port " + name + " has no lanes");
    auto it = laneToPort_.find(lanes[0]);
    if (it == laneToPort_.end()) {
        for (auto l : lanes) {
            if (laneToPort_.count(l)) {
                return Status::error(Code::InvalidParam, "port " + name + ": lanes do not match one hardware port");
            }
        }
        return Status::error(Code::NotFound, "port " + name + ": no hardware port with lane " + std::to_string(lanes[0]));
    }
    for (auto l : lanes) {
        auto other = laneToPort_.find(l);
        if (other == laneToPort_.end() || other->second != it->second) {
            return Status::error(Code::InvalidParam, "port " + name + ": lanes do not match one hardware port");
        }
    }
    for (const auto& [n, o] : bound_) {
        if (o == it->second && n != name) {
            return Status::error(Code::Exists, "port " + name + ": hardware port already bound to " + n);
        }
    }
    bound_[name] = it->second;
    oid = it->second;
    return Status::ok();
}

void SaiContext::unbindPort(const std::string& name) { bound_.erase(name); }

void SaiContext::removeHwPort(sai_object_id_t oid) {
    std::erase_if(laneToPort_, [oid](const auto& kv) { return kv.second == oid; });
    std::erase_if(defaultNames_, [oid](const auto& kv) { return kv.second == oid; });
    std::erase_if(bound_, [oid](const auto& kv) { return kv.second == oid; });
    queues_.erase(oid);
}

Status SaiContext::port(const std::string& name, sai_object_id_t& oid) const {
    if (!bound_.empty()) {
        auto it = bound_.find(name);
        if (it == bound_.end()) return Status::error(Code::NotExecuted, "port " + name + " not configured");
        oid = it->second;
        return Status::ok();
    }
    auto it = defaultNames_.find(name);
    if (it == defaultNames_.end()) return Status::error(Code::InvalidParam, "unknown port " + name);
    oid = it->second;
    return Status::ok();
}

std::string SaiContext::portName(sai_object_id_t oid) const {
    for (const auto& [n, o] : portNames()) {
        if (o == oid) return n;
    }
    return "";
}

std::map<std::string, sai_object_id_t> SaiContext::portNames() const { return bound_.empty() ? defaultNames_ : bound_; }

Status SaiContext::queue(sai_object_id_t port, uint32_t index, sai_object_id_t& oid) {
    auto cached = queues_.find(port);
    if (cached == queues_.end()) {
        std::vector<sai_object_id_t> list(256);
        auto a = saiAttr(SAI_PORT_ATTR_QOS_QUEUE_LIST);
        a.value.objlist.count = static_cast<uint32_t>(list.size());
        a.value.objlist.list = list.data();
        if (auto st = fromSai(api.port->get_port_attribute(port, 1, &a), "get queue list"); !st.isOk()) return st;
        list.resize(a.value.objlist.count);

        std::map<uint32_t, sai_object_id_t> byIndex;
        for (size_t pos = 0; pos < list.size(); ++pos) {
            sai_attribute_t qa[2] = {saiAttr(SAI_QUEUE_ATTR_TYPE), saiAttr(SAI_QUEUE_ATTR_INDEX)};
            if (api.queue->get_queue_attribute(list[pos], 2, qa) != SAI_STATUS_SUCCESS) {
                // Not every SAI reports these; fall back to list order.
                byIndex.emplace(static_cast<uint32_t>(pos), list[pos]);
                continue;
            }
            if (qa[0].value.s32 == SAI_QUEUE_TYPE_MULTICAST) continue;
            byIndex.emplace(qa[1].value.u8, list[pos]);
        }
        cached = queues_.emplace(port, std::move(byIndex)).first;
    }
    auto it = cached->second.find(index);
    if (it == cached->second.end()) return Status::error(Code::InvalidParam, "queue " + std::to_string(index) + " not found");
    oid = it->second;
    return Status::ok();
}

void SaiContext::setOid(ObjectType t, const std::string& key, sai_object_id_t oid) {
    oids_[static_cast<size_t>(t)][key] = oid;
}

void SaiContext::eraseOid(ObjectType t, const std::string& key) { oids_[static_cast<size_t>(t)].erase(key); }

Status SaiContext::lookup(ObjectType t, const std::string& key, sai_object_id_t& oid) const {
    const auto& m = oids_[static_cast<size_t>(t)];
    auto it = m.find(key);
    if (it == m.end()) {
        return Status::error(Code::NotExecuted, std::string(toString(t)) + " " + key + " not programmed");
    }
    oid = it->second;
    return Status::ok();
}

sai_object_id_t SaiContext::oidOf(ObjectType t, const std::string& key) const {
    sai_object_id_t oid = SAI_NULL_OBJECT_ID;
    lookup(t, key, oid);
    return oid;
}

}  // namespace sd::hw
