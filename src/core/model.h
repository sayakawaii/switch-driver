#pragma once

#include <array>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace sd::core {

// Declaration order is creation order: an object may only reference objects of
// an earlier type. Removal runs in reverse.
enum class ObjectType { Rif = 0, Neighbor, NextHop, NextHopGroup, Route };
constexpr size_t kObjectTypeCount = 5;
const char* toString(ObjectType t);

// Port router interface in the default VRF. Key: port name.
struct Rif {
    std::string port;
    bool operator==(const Rif&) const = default;
};

// Key: neighborKey(ifname, ip). The MAC is the only mutable field.
struct Neighbor {
    std::string ifname;
    std::string ip;
    std::string mac;
    bool operator==(const Neighbor&) const = default;
};

// One next hop per resolved neighbor; same key as the neighbor.
struct NextHop {
    std::string ifname;
    std::string ip;
    bool operator==(const NextHop&) const = default;
};

// Key: groupKey(members). Members are sorted next hop keys, so a membership
// change is a different group, never an in-place update.
struct NextHopGroup {
    std::vector<std::string> members;
    bool operator==(const NextHopGroup&) const = default;
};

enum class RouteTarget { NextHop, NextHopGroup, Rif, Cpu, Drop };

// Key: canonical prefix. Target and targetKey are mutable.
struct Route {
    std::string prefix;
    RouteTarget target = RouteTarget::Drop;
    std::string targetKey;
    bool operator==(const Route&) const = default;
};

using Object = std::variant<Rif, Neighbor, NextHop, NextHopGroup, Route>;

inline ObjectType typeOf(const Object& o) { return static_cast<ObjectType>(o.index()); }

std::string neighborKey(const std::string& ifname, const std::string& ip);
std::string groupKey(const std::vector<std::string>& sortedMembers);

class SwitchState {
public:
    using Table = std::map<std::string, Object>;

    const Table& table(ObjectType t) const { return tables_[static_cast<size_t>(t)]; }
    const Object* find(ObjectType t, const std::string& key) const;
    bool contains(ObjectType t, const std::string& key) const { return find(t, key) != nullptr; }
    void put(const std::string& key, Object obj);
    void erase(ObjectType t, const std::string& key);
    size_t size() const;

    bool operator==(const SwitchState&) const = default;

private:
    std::array<Table, kObjectTypeCount> tables_;
};

}  // namespace sd::core
