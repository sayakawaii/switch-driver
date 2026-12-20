#pragma once

#include <map>
#include <string>
#include <vector>

#include "hw/sai/Programmer.h"

namespace sd::hw {

// RIF, neighbor, next hop, next hop group and route, standard SAI.
class StandardRouteProgrammer : public Programmer {
public:
    using Programmer::Programmer;

    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

    Status verifyRoute(const core::Route& expected, std::string& difference) const;
    sai_status_t routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const;
    sai_status_t groupMemberCount(const std::string& groupKey, uint32_t& count) const;

protected:
    Status routeAttrs(const core::Route& r, sai_object_id_t& nextHop, sai_packet_action_t& action) const;
    sai_route_entry_t routeEntry(const std::string& prefix) const;
    Status neighborEntry(const core::Neighbor& n, sai_neighbor_entry_t& e) const;

    std::map<std::string, std::vector<sai_object_id_t>> groupMembers_;
};

}  // namespace sd::hw
