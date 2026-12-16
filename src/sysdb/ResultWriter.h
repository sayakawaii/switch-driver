#pragma once

#include <swss/dbconnector.h>
#include <swss/notificationproducer.h>
#include <swss/table.h>

#include "core/FwdCore.h"

namespace sd::sysdb {

// Publishes route install results the same way orchagent's ResponsePublisher
// does: a notification on APPL_STATE_DB channel
// APPL_DB_ROUTE_TABLE_RESPONSE_CHANNEL (consumed by fpmsyncd for
// suppress-fib-pending), and the installed route in APPL_STATE_DB ROUTE_TABLE.
class ResultWriter : public core::ResultSink {
public:
    explicit ResultWriter(swss::DBConnector& applStateDb);

    void routeInstalled(const core::RouteIntent& route, const Status& status) override;
    void routeRemoved(const std::string& respKey) override;

private:
    swss::NotificationProducer channel_;
    swss::Table table_;
};

}  // namespace sd::sysdb
