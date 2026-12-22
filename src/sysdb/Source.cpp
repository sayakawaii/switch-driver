#include "sysdb/Source.h"

#include <deque>
#include <stdexcept>

#include <swss/consumerstatetable.h>
#include <swss/subscriberstatetable.h>

namespace sd::sysdb {

Source::Source(swss::DBConnector& applDb, swss::DBConnector& configDb, ApplMode mode, core::FwdCore& core)
    : core_(core), applDb_(applDb), mode_(mode) {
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
    applCount_ = inputs_.size();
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

// Called once per new set of subscriptions, before the first reconcile.
void Source::restore() {
    if (mode_ != ApplMode::Consume) throw std::logic_error("restore requires consumer mode");
    // SCAN may repeat rows. The input handlers apply idempotent SETs.
    for (size_t i = 0; i < applCount_; ++i) {
        auto& input = inputs_[i];
        swss::Table table(&applDb_, input.table);
        std::string prefix = input.table + table.getTableNameSeparator();
        std::string pattern = prefix + "*";
        int cursor = 0;
        do {
            auto page = applDb_.scan(cursor, pattern.c_str(), 256);
            cursor = page.first;
            for (const auto& name : page.second) {
                if (!name.starts_with(prefix)) throw std::runtime_error("invalid restore key");
                auto key = name.substr(prefix.size());
                core::FieldValues fields;
                if (table.get(key, fields)) input.handler(core_.intent(), key, "SET", fields);
            }
        } while (cursor);
    }
    // CONFIG_DB subscribers carry their initial snapshots. Pending deletes
    // queued during downtime must supersede materialized APPL_DB entries.
    for (unsigned pass = 0; pass < 4096; ++pass) {
        size_t n = 0;
        for (auto& in : inputs_) n += drain(in.consumer.get());
        if (!n) return;
    }
    throw std::runtime_error("restore queue did not quiesce");
}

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
