#include "core/model.h"

namespace sd::core {

const char* toString(ObjectType t) {
    switch (t) {
        case ObjectType::Rif: return "rif";
        case ObjectType::Neighbor: return "neighbor";
        case ObjectType::NextHop: return "nexthop";
        case ObjectType::NextHopGroup: return "nhg";
        case ObjectType::Route: return "route";
    }
    return "?";
}

std::string neighborKey(const std::string& ifname, const std::string& ip) { return ifname + "|" + ip; }

std::string groupKey(const std::vector<std::string>& sortedMembers) {
    std::string key;
    for (const auto& m : sortedMembers) {
        if (!key.empty()) key += ",";
        key += m;
    }
    return key;
}

const Object* SwitchState::find(ObjectType t, const std::string& key) const {
    const auto& tbl = table(t);
    auto it = tbl.find(key);
    return it == tbl.end() ? nullptr : &it->second;
}

void SwitchState::put(const std::string& key, Object obj) {
    tables_[obj.index()].insert_or_assign(key, std::move(obj));
}

void SwitchState::erase(ObjectType t, const std::string& key) { tables_[static_cast<size_t>(t)].erase(key); }

size_t SwitchState::size() const {
    size_t n = 0;
    for (const auto& t : tables_) n += t.size();
    return n;
}

}  // namespace sd::core
