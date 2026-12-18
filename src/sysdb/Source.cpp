#include "sysdb/Source.h"

#include <deque>

#include <swss/consumerstatetable.h>
#include <swss/subscriberstatetable.h>

namespace sd::sysdb {

Source::Source(swss::DBConnector& applDb, swss::DBConnector& configDb, ApplMode mode, core::FwdCore& core)
    : core_(core) {
    // PORT_TABLE as portsyncd/portmgrd write it, not CONFIG_DB PORT: portsyncd only
    // accepts a port netdev once the port is in the consumed APPL_DB PORT_TABLE.
    const std::pair<const char*, Handler> appl[] = {
        {"PORT_TABLE", applyPort},
        {"INTF_TABLE", applyIntf},
        {"NEIGH_TABLE", applyNeigh},
        {"ROUTE_TABLE", applyRoute},
        {"COPP_TABLE", applyCopp},
    };
    for (const auto& [table, handler] : appl) {
        std::unique_ptr<swss::TableConsumable> c;
        if (mode == ApplMode::Consume) {
            c = std::make_unique<swss::ConsumerStateTable>(&applDb, table);
        } else {
            c = std::make_unique<swss::SubscriberStateTable>(&applDb, table);
        }
        inputs_.push_back({table, std::move(c), handler});
    }
    const std::pair<const char*, Handler> config[] = {
        {"DSCP_TO_TC_MAP", applyDscpToTc},
        {"TC_TO_QUEUE_MAP", applyTcToQueue},
        {"TC_TO_PRIORITY_GROUP_MAP", applyTcToPg},
        {"MAP_PFC_PRIORITY_TO_QUEUE", applyPfcToQueue},
        {"SCHEDULER", applyScheduler},
        {"WRED_PROFILE", applyWred},
        {"QUEUE", applyQueue},
        {"PORT_QOS_MAP", applyPortQos},
        {"SD_SAMPLING", applySampling},
        {"SD_DROP_MONITOR", applyDropMonitor},
    };
    for (const auto& [table, handler] : config) {
        inputs_.push_back({table, std::make_unique<swss::SubscriberStateTable>(&configDb, table), handler});
    }
}

Source::~Source() = default;

void Source::addTo(swss::Select& sel) {
    for (auto& in : inputs_) sel.addSelectable(in.consumer.get());
}

bool Source::owns(swss::Selectable* s) const {
    for (const auto& in : inputs_) {
        if (in.consumer.get() == s) return true;
    }
    return false;
}

size_t Source::drain(swss::Selectable* s) {
    for (auto& in : inputs_) {
        if (in.consumer.get() != s) continue;
        std::deque<swss::KeyOpFieldsValuesTuple> entries;
        in.consumer->pops(entries);
        for (const auto& e : entries) {
            core::FieldValues fvs(kfvFieldsValues(e).begin(), kfvFieldsValues(e).end());
            in.handler(core_.intent(), kfvKey(e), kfvOp(e), fvs);
        }
        return entries.size();
    }
    return 0;
}

}  // namespace sd::sysdb
