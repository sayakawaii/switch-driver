#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace sd::core {

// Declaration order is creation order: an object may only reference objects of
// an earlier type. Removal runs in reverse.
enum class ObjectType {
    // ports and host interfaces
    Port = 0,
    Hostif,
    // routing
    Rif,
    Neighbor,
    NextHop,
    NextHopGroup,
    Route,
    // copp
    Policer,
    TrapGroup,
    Trap,
    // qos
    QosMap,
    Scheduler,
    Wred,
    QueueBinding,
    PortQos,
    // sampling and drop monitoring
    SamplePacket,
    PortSample,
    DropMonitor,
};
constexpr size_t kObjectTypeCount = 18;
const char* toString(ObjectType t);

// Front panel port configuration. Key: port name. The hardware port is found by
// its lanes; the name is only bound once this object is programmed.
struct Port {
    std::vector<uint32_t> lanes;
    bool adminUp = false;
    uint32_t mtu = 9100;
    uint32_t speed = 100000;  // Mb/s; used when the port has to be created
    bool operator==(const Port&) const = default;
};

// Netdev host interface named after the port. Key: port name.
struct Hostif {
    std::string port;
    bool operator==(const Hostif&) const = default;
};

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

// Key: CoPP group name. meterType and mode are fixed at creation.
struct Policer {
    std::string meterType = "packets";  // packets | bytes
    std::string mode = "sr_tcm";        // sr_tcm | tr_tcm | storm
    uint64_t cir = 0;
    uint64_t cbs = 0;
    uint64_t pir = 0;
    uint64_t pbs = 0;
    std::string redAction = "drop";  // drop | forward | copy | trap ...
    bool operator==(const Policer&) const = default;
};

// Key: CoPP group name; "default" is the switch's default trap group.
struct TrapGroup {
    uint32_t queue = 0;
    std::string policer;  // Policer key, empty for none
    bool operator==(const TrapGroup&) const = default;
};

// Key: trap id as written in COPP_TABLE, e.g. "bgp", "arp_req".
struct Trap {
    std::string group;
    std::string action = "trap";  // trap | copy | drop | forward
    uint32_t priority = 0;
    bool operator==(const Trap&) const = default;
};

// Key: "<type>|<name>", type one of dscp_to_tc, tc_to_queue, tc_to_pg,
// pfc_to_queue.
struct QosMap {
    std::string type;
    std::map<uint32_t, uint32_t> entries;
    bool operator==(const QosMap&) const = default;
};

// Key: scheduler name.
struct Scheduler {
    std::string type = "DWRR";  // STRICT | DWRR | WRR
    uint32_t weight = 1;
    bool operator==(const Scheduler&) const = default;
};

struct WredColor {
    bool enable = false;
    uint64_t minThreshold = 0;  // bytes
    uint64_t maxThreshold = 0;
    uint32_t dropProbability = 100;  // percent
    bool operator==(const WredColor&) const = default;
};

// Key: WRED profile name.
struct Wred {
    std::string ecn = "ecn_none";  // ecn_none | ecn_green | ecn_yellow | ecn_red | ecn_green_yellow | ... | ecn_all
    WredColor green;
    WredColor yellow;
    WredColor red;
    bool fastMark = false;  // only set when the chip reports the capability
    bool operator==(const Wred&) const = default;
};

// Key: "<port>|<queue index>".
struct QueueBinding {
    std::string port;
    uint32_t index = 0;
    std::string scheduler;  // Scheduler key, empty for none
    std::string wred;       // Wred key, empty for none
    bool operator==(const QueueBinding&) const = default;
};

// Key: port name. maps: QosMap type -> QosMap key.
struct PortQos {
    std::string port;
    std::map<std::string, std::string> maps;
    uint8_t pfcMask = 0;  // bit n set: PFC enabled on priority n
    bool operator==(const PortQos&) const = default;
};

// Key: sampling rate as a decimal string.
struct SamplePacket {
    uint32_t rate = 0;  // 1 in N
    bool operator==(const SamplePacket&) const = default;
};

// Key: port name. ingress/egress: SamplePacket key, empty for off.
struct PortSample {
    std::string port;
    std::string ingress;
    std::string egress;
    bool operator==(const PortSample&) const = default;
};

// Key: "global".
struct DropMonitor {
    std::string method;                // mod | tam, from Capabilities
    std::vector<std::string> classes;  // sorted drop class names
    bool innerHeaders = true;
    bool operator==(const DropMonitor&) const = default;
};

using Object = std::variant<Port, Hostif, Rif, Neighbor, NextHop, NextHopGroup, Route, Policer, TrapGroup, Trap,
                            QosMap, Scheduler, Wred, QueueBinding, PortQos, SamplePacket, PortSample, DropMonitor>;
static_assert(std::variant_size_v<Object> == kObjectTypeCount);

inline ObjectType typeOf(const Object& o) { return static_cast<ObjectType>(o.index()); }

using ObjectRef = std::pair<ObjectType, std::string>;

// Objects this one references and that must be programmed before it. Port
// names referenced by Rif, QueueBinding and friends are not listed: hardware
// ports always exist.
std::vector<ObjectRef> refsOf(const Object& o);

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
