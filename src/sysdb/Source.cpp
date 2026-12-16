#include "sysdb/Source.h"

#include <deque>

#include "sysdb/parse.h"

namespace sd::sysdb {

Source::Source(swss::DBConnector& applDb, core::FwdCore& core)
    : core_(core), intf_(&applDb, "INTF_TABLE"), neigh_(&applDb, "NEIGH_TABLE"), route_(&applDb, "ROUTE_TABLE") {}

void Source::addTo(swss::Select& sel) {
    sel.addSelectable(&intf_);
    sel.addSelectable(&neigh_);
    sel.addSelectable(&route_);
}

bool Source::owns(swss::Selectable* s) const { return s == &intf_ || s == &neigh_ || s == &route_; }

size_t Source::drain(swss::Selectable* s) {
    auto* table = static_cast<swss::ConsumerStateTable*>(s);
    auto handler = s == &intf_ ? applyIntf : s == &neigh_ ? applyNeigh : applyRoute;

    std::deque<swss::KeyOpFieldsValuesTuple> entries;
    table->pops(entries);
    for (const auto& e : entries) {
        core::FieldValues fvs(kfvFieldsValues(e).begin(), kfvFieldsValues(e).end());
        handler(core_.intent(), kfvKey(e), kfvOp(e), fvs);
    }
    return entries.size();
}

}  // namespace sd::sysdb
