#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/model.h"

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
    std::set<std::string> interfaces;            // ports that get a RIF
    std::map<std::string, IntfAddr> addrs;       // key: ifname|address
    std::map<std::string, Neighbor> neighbors;   // key: neighborKey()
    std::map<std::string, RouteIntent> routes;   // key: canonical prefix
};

// Derives the desired hardware state. Next hops without a resolved neighbor are
// dropped; a route with no usable next hop is left out (pending). Connected and
// ip2me routes take precedence over a protocol route with the same prefix.
SwitchState resolve(const Intent& intent);

}  // namespace sd::core
