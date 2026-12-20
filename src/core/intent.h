#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/model.h"
#include "features/copp/copp.h"
#include "features/dropmon/dropmon.h"
#include "features/qos/qos.h"
#include "features/sampling/sampling.h"
#include "hw/Capabilities.h"

namespace sd::core {

using FieldValues = std::vector<std::pair<std::string, std::string>>;

struct NextHopRef {
    std::string ip;
    std::string ifname;
};

struct RouteIntent {
    std::string respKey;  // key as written in APPL_DB, echoed in the response
    std::string prefix;   // canonical prefix
    std::vector<NextHopRef> nexthops;
    bool blackhole = false;
    FieldValues fields;  // original fields, echoed in the response
};

struct IntfAddr {
    std::string ifname;
    std::string subnet;      // connected route, e.g. 10.0.0.0/31
    std::string hostPrefix;  // ip2me route, e.g. 10.0.0.0/32
};

// What the upper layers asked for, as read from sysDB. Hardware objects are
// derived from this by resolve(); nothing here references an OID.
struct Intent {
    std::map<std::string, Port> ports;           // APPL_DB PORT_TABLE, key: port name
    std::set<std::string> operDown;              // ports whose link is down
    std::set<std::string> interfaces;            // ports that get a RIF
    std::map<std::string, IntfAddr> addrs;       // key: ifname|address
    std::map<std::string, std::string> loopbackAddrs;  // key: LoopbackN|address, value: host prefix
    std::map<std::string, Neighbor> neighbors;   // key: neighborKey()
    std::map<std::string, RouteIntent> routes;   // key: canonical prefix

    features::copp::Intent copp;
    features::qos::Intent qos;
    features::sampling::Intent sampling;
    features::dropmon::Intent dropmon;
};

// Derives the desired hardware state. Next hops without a resolved neighbor are
// dropped; a route with no usable next hop is left out (pending). Connected and
// ip2me routes take precedence over a protocol route with the same prefix.
// Omit disabled or oper-down ports from ECMP while a usable member remains.
// When all are down the group stays installed and feedback reports pending.
// When PORT_TABLE ports are known, a RIF is only created on a configured port.
SwitchState resolve(const Intent& intent, const hw::Capabilities& caps = {});

}  // namespace sd::core
