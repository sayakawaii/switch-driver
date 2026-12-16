#pragma once

#include <swss/consumerstatetable.h>
#include <swss/dbconnector.h>
#include <swss/select.h>

#include "core/FwdCore.h"

namespace sd::sysdb {

// Reads INTF_TABLE, NEIGH_TABLE and ROUTE_TABLE from APPL_DB into the core's
// intent. Each drain() pops a whole batch; the caller reconciles once per batch.
class Source {
public:
    Source(swss::DBConnector& applDb, core::FwdCore& core);

    void addTo(swss::Select& sel);
    bool owns(swss::Selectable* s) const;
    size_t drain(swss::Selectable* s);

private:
    core::FwdCore& core_;
    swss::ConsumerStateTable intf_;
    swss::ConsumerStateTable neigh_;
    swss::ConsumerStateTable route_;
};

}  // namespace sd::sysdb
