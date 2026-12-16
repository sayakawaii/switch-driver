#pragma once

extern "C" {
#include <sai.h>
}

#include <map>
#include <string>
#include <vector>

#include "hw/HwSwitch.h"

namespace sd::hw {

struct SaiConfig {
    std::map<std::string, std::string> profile;  // passed to sai_api_initialize
    std::string srcMac = "00:11:22:33:44:55";
};

// Programs the core's objects through the SAI C API in-process. Linked against
// libsaivs for development and tests; the vendor libsai drops in unchanged.
class SaiHwSwitch : public HwSwitch {
public:
    explicit SaiHwSwitch(SaiConfig cfg);
    ~SaiHwSwitch() override;

    Status init();
    ApplyResult apply(const core::StateDelta& delta) override;

    // Port names are "Ethernet<first lane - 1>".
    const std::map<std::string, sai_object_id_t>& ports() const { return ports_; }
    sai_object_id_t switchId() const { return switch_; }
    sai_object_id_t oidOf(core::ObjectType t, const std::string& key) const;
    std::string dump() const;

    // Read-back helpers for tests and debugging.
    sai_status_t routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const;
    sai_status_t groupMemberCount(const std::string& groupKey, uint32_t& count) const;

private:
    Status initSwitch();
    Status create(const core::Change& c);
    Status update(const core::Change& c);
    Status remove(const core::Change& c);
    Status routeAttrs(const core::Route& r, sai_object_id_t& nextHop, sai_packet_action_t& action) const;
    Status lookup(core::ObjectType t, const std::string& key, sai_object_id_t& oid) const;
    sai_route_entry_t routeEntry(const std::string& prefix) const;
    sai_neighbor_entry_t neighborEntry(const core::Neighbor& n) const;

    SaiConfig cfg_;
    bool initialized_ = false;

    sai_switch_api_t* switchApi_ = nullptr;
    sai_port_api_t* portApi_ = nullptr;
    sai_router_interface_api_t* rifApi_ = nullptr;
    sai_neighbor_api_t* neighborApi_ = nullptr;
    sai_next_hop_api_t* nextHopApi_ = nullptr;
    sai_next_hop_group_api_t* nhgApi_ = nullptr;
    sai_route_api_t* routeApi_ = nullptr;

    sai_object_id_t switch_ = SAI_NULL_OBJECT_ID;
    sai_object_id_t vr_ = SAI_NULL_OBJECT_ID;
    sai_object_id_t cpuPort_ = SAI_NULL_OBJECT_ID;
    std::map<std::string, sai_object_id_t> ports_;

    std::map<std::string, sai_object_id_t> rifs_;
    std::map<std::string, sai_object_id_t> nextHops_;
    std::map<std::string, sai_object_id_t> groups_;
    std::map<std::string, std::vector<sai_object_id_t>> groupMembers_;
};

// Maps a SAI status to the core's status codes.
Status fromSai(sai_status_t s, const std::string& what);

}  // namespace sd::hw
