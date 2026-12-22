// Exercise the VS checkpoint contract only. No SDK or live SONiC DB access.
#include <arpa/inet.h>
#include <cstdlib>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <swss/dbconnector.h>
extern "C" {
#include <sai.h>
}

namespace {
std::map<std::string, std::string> profile;
auto cursor = profile.cbegin();

const char* get(sai_switch_profile_id_t, const char* name) {
    const auto it = name ? profile.find(name) : profile.end();
    return it == profile.end() ? nullptr : it->second.c_str();
}

int next(sai_switch_profile_id_t, const char** name, const char** value) {
    if (!value) {
        cursor = profile.cbegin();
        return 0;
    }
    if (!name || cursor == profile.cend()) return -1;
    *name = cursor->first.c_str();
    *value = cursor->second.c_str();
    ++cursor;
    return 0;
}

void require(sai_status_t actual, const char* operation, sai_status_t expected = SAI_STATUS_SUCCESS) {
    if (actual != expected) {
        throw std::runtime_error(std::string(operation) + " returned " + std::to_string(actual) +
                                 ", expected " + std::to_string(expected));
    }
}

template <typename T>
T* api(sai_api_t kind) {
    void* table = nullptr;
    require(sai_api_query(kind, &table), "SAI API query");
    if (!table) throw std::runtime_error("SAI returned a null API");
    return static_cast<T*>(table);
}

void probe(bool warm) {
    const auto sw = api<sai_switch_api_t>(SAI_API_SWITCH);
    const auto rt = api<sai_route_api_t>(SAI_API_ROUTE);
    sai_object_id_t id = SAI_NULL_OBJECT_ID;
    sai_attribute_t init{};
    init.id = SAI_SWITCH_ATTR_INIT_SWITCH;
    init.value.booldata = true;
    require(sw->create_switch(&id, 1, &init), "create switch");
    sai_attribute_t defaults[2]{};
    defaults[0].id = SAI_SWITCH_ATTR_DEFAULT_VIRTUAL_ROUTER_ID;
    defaults[1].id = SAI_SWITCH_ATTR_CPU_PORT;
    require(sw->get_switch_attribute(id, 2, defaults), "resolve VR and CPU port");
    const auto cpu = defaults[1].value.oid;
    if (!id || !defaults[0].value.oid || !cpu) throw std::runtime_error("missing switch defaults");

    sai_route_entry_t entry{};
    entry.switch_id = id;
    entry.vr_id = defaults[0].value.oid;
    entry.destination.addr_family = SAI_IP_ADDR_FAMILY_IPV4;
    inet_pton(AF_INET, "192.0.2.237", &entry.destination.addr.ip4);
    entry.destination.mask.ip4 = htonl(0xffffffffU);
    sai_attribute_t attrs[2]{};
    attrs[0].id = SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION;
    attrs[1].id = SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID;
    if (!warm) {
        require(rt->get_route_entry_attribute(&entry, 2, attrs), "cold precondition", SAI_STATUS_ITEM_NOT_FOUND);
        attrs[0].value.s32 = SAI_PACKET_ACTION_FORWARD;
        attrs[1].value.oid = cpu;
        require(rt->create_route_entry(&entry, 2, attrs), "program test route");
    }
    // A missing checkpoint may silently fall back to a cold init. The second
    // process must find the non-default prefix without issuing any route SET.
    attrs[0].value.s32 = SAI_PACKET_ACTION_DROP;
    attrs[1].value.oid = SAI_NULL_OBJECT_ID;
    require(rt->get_route_entry_attribute(&entry, 2, attrs), "read test route");
    if (attrs[0].value.s32 != SAI_PACKET_ACTION_FORWARD || attrs[1].value.oid != cpu)
        throw std::runtime_error("route action or target mismatch");

    sai_attribute_t restart{};
    restart.id = SAI_SWITCH_ATTR_RESTART_WARM;
    restart.value.booldata = !warm;
    require(sw->set_switch_attribute(id, &restart), "set warm restart flag");
    if (warm) {
        require(rt->remove_route_entry(&entry), "delete test route");
        require(rt->get_route_entry_attribute(&entry, 2, attrs), "verify deletion", SAI_STATUS_ITEM_NOT_FOUND);
    }
    require(sw->remove_switch(id), "remove switch");
    std::cout << (warm ? "warm GET before replay" : "cold CREATE and GET")
              << " 192.0.2.237/32 FORWARD to CPU oid=" << cpu << '\n';
}
}  // namespace

int main() {
    const char* db = std::getenv("SD_TEST_DB_CONFIG");
    const char* checkpoint = std::getenv("SD_TEST_VS_FILE");
    const char* phase = std::getenv("SD_TEST_VS_PHASE");
    if (!db || !checkpoint || !phase || (std::string(phase) != "save" && std::string(phase) != "restore"))
        return 2;
    const bool warm = std::string(phase) == "restore";
    profile = {{"SAI_VS_SWITCH_TYPE", "SAI_VS_SWITCH_TYPE_BCM56850"},
               {"SAI_VS_HOSTIF_USE_TAP_DEVICE", "false"},
               {SAI_KEY_BOOT_TYPE, warm ? "1" : "0"},
               {warm ? SAI_KEY_WARM_BOOT_READ_FILE : SAI_KEY_WARM_BOOT_WRITE_FILE, checkpoint}};
    cursor = profile.cbegin();
    sai_service_method_table_t service{get, next};
    bool initialized = false;
    try {
        swss::SonicDBConfig::initialize(db);
        require(sai_api_initialize(0, &service), "initialize virtual SAI");
        initialized = true;
        probe(warm);
        initialized = false;
        require(sai_api_uninitialize(), "uninitialize virtual SAI");
    } catch (const std::exception& exc) {
        std::cerr << "VS " << phase << " failed: " << exc.what() << '\n';
        if (initialized) sai_api_uninitialize();
        return 1;
    }
}
