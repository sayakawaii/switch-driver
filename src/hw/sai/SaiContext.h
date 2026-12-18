#pragma once

extern "C" {
#include <sai.h>
}

#include <array>
#include <map>
#include <string>
#include <vector>

#include "common/status.h"
#include "core/model.h"
#include "hw/Capabilities.h"

namespace sd::hw {

struct SaiApis {
    sai_switch_api_t* sw = nullptr;
    sai_port_api_t* port = nullptr;
    sai_router_interface_api_t* rif = nullptr;
    sai_neighbor_api_t* neighbor = nullptr;
    sai_next_hop_api_t* nextHop = nullptr;
    sai_next_hop_group_api_t* nhg = nullptr;
    sai_route_api_t* route = nullptr;
    sai_hostif_api_t* hostif = nullptr;
    sai_policer_api_t* policer = nullptr;
    sai_qos_map_api_t* qosMap = nullptr;
    sai_scheduler_api_t* scheduler = nullptr;
    sai_wred_api_t* wred = nullptr;
    sai_queue_api_t* queue = nullptr;
    sai_samplepacket_api_t* samplepacket = nullptr;
    sai_tam_api_t* tam = nullptr;
};

// State shared by all programmers of one switch: API tables, well-known
// objects, the port name mapping and the OID of every programmed object.
class SaiContext {
public:
    explicit SaiContext(const Capabilities& caps) : caps(caps) {}

    const Capabilities& caps;
    SaiApis api;
    sai_object_id_t switchId = SAI_NULL_OBJECT_ID;
    sai_object_id_t vr = SAI_NULL_OBJECT_ID;
    sai_object_id_t cpuPort = SAI_NULL_OBJECT_ID;
    sai_object_id_t defaultTrapGroup = SAI_NULL_OBJECT_ID;

    // Hardware ports as discovered at init. Until a Port object binds a name by
    // lanes, ports are known as "Ethernet<first lane - 1>"; once any name is
    // bound, only bound names resolve.
    void addHwPort(sai_object_id_t oid, const std::vector<uint32_t>& lanes);
    void removeHwPort(sai_object_id_t oid);
    // NotFound when no hardware port has any of the lanes (the port can be created).
    Status bindPort(const std::string& name, const std::vector<uint32_t>& lanes, sai_object_id_t& oid);
    void unbindPort(const std::string& name);
    Status port(const std::string& name, sai_object_id_t& oid) const;
    std::string portName(sai_object_id_t oid) const;
    std::map<std::string, sai_object_id_t> portNames() const;

    // Unicast queue <index> of a port, by SAI_QUEUE_ATTR_INDEX.
    Status queue(sai_object_id_t port, uint32_t index, sai_object_id_t& oid);

    void setOid(core::ObjectType t, const std::string& key, sai_object_id_t oid);
    void eraseOid(core::ObjectType t, const std::string& key);
    // NotExecuted when the object is not programmed (yet).
    Status lookup(core::ObjectType t, const std::string& key, sai_object_id_t& oid) const;
    sai_object_id_t oidOf(core::ObjectType t, const std::string& key) const;
    const std::map<std::string, sai_object_id_t>& oids(core::ObjectType t) const {
        return oids_[static_cast<size_t>(t)];
    }

private:
    std::map<uint32_t, sai_object_id_t> laneToPort_;
    std::map<std::string, sai_object_id_t> defaultNames_;
    std::map<std::string, sai_object_id_t> bound_;
    std::map<sai_object_id_t, std::map<uint32_t, sai_object_id_t>> queues_;
    std::array<std::map<std::string, sai_object_id_t>, core::kObjectTypeCount> oids_;
};

// Maps a SAI status to the core's status codes.
Status fromSai(sai_status_t s, const std::string& what);

inline sai_attribute_t saiAttr(sai_attr_id_t id) {
    sai_attribute_t a{};
    a.id = id;
    return a;
}

}  // namespace sd::hw
