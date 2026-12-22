#pragma once

#include <memory>
#include <string>
#include <vector>

#include <swss/dbconnector.h>
#include <swss/select.h>
#include <swss/table.h>

#include "core/FwdCore.h"
#include "sysdb/parse.h"

namespace sd::sysdb {

// Reads APPL_DB (PORT, INTF, NEIGH, ROUTE, COPP) and CONFIG_DB (QoS and
// telemetry) into the core's intent. Each drain() takes a whole batch; the caller
// reconciles once per batch.
//
// Consume pops APPL_DB entries, taking ownership as orchagent would. Subscribe
// only watches the tables after their owner has consumed them, so it can run
// next to orchagent without changing anything (shadow mode). CONFIG_DB is
// always subscribed.
class Source {
public:
    enum class ApplMode { Consume, Subscribe };

    Source(swss::DBConnector& applDb, swss::DBConnector& configDb, ApplMode mode, core::FwdCore& core);
    ~Source();

    void addTo(swss::Select& sel);
    bool owns(swss::Selectable* s) const;
    size_t drain(swss::Selectable* s);
    void restore();

private:
    struct Input {
        std::string table;
        std::unique_ptr<swss::TableConsumable> consumer;
        Handler handler;
    };

    core::FwdCore& core_;
    swss::DBConnector& applDb_;
    size_t applCount_ = 0;
    ApplMode mode_;
    std::vector<Input> inputs_;
};

}  // namespace sd::sysdb
