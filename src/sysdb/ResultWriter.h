#pragma once

#include <map>
#include <string>
#include <vector>

#include <swss/dbconnector.h>

#include "core/FwdCore.h"
#include "core/RouteFeedback.h"

namespace sd::core {
struct RouteAudit;
}

namespace sd::sysdb {

// Preserve fpmsyncd's wire format. FwdCore sends the compatibility callbacks
// first, then routeFeedback completes the batch in the same event-loop turn.
class ResultWriter : public core::ResultSink {
public:
    explicit ResultWriter(swss::DBConnector& applStateDb);

    void routeInstalled(const core::RouteIntent& route, const Status& status) override;
    void routeRemoved(const std::string& respKey) override;
    void routeFeedback(const std::vector<core::RouteFeedback>& changes) override;
    void heartbeat();
    void audit(const core::RouteAudit& result);

private:
    struct Response {
        core::FieldValues fields;
        std::string message;
    };
    std::map<std::string, Response> staged_;
    swss::DBConnector& db_;
    std::string separator_;
    std::string epoch_;
    uint64_t sequence_ = 0;
};

}  // namespace sd::sysdb
