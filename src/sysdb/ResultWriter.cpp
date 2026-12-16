#include "sysdb/ResultWriter.h"

namespace sd::sysdb {

ResultWriter::ResultWriter(swss::DBConnector& applStateDb)
    : channel_(&applStateDb, "APPL_DB_ROUTE_TABLE_RESPONSE_CHANNEL"), table_(&applStateDb, "ROUTE_TABLE") {}

void ResultWriter::routeInstalled(const core::RouteIntent& route, const Status& status) {
    // fpmsyncd treats the route as installed only if err_str is exactly
    // "SWSS_RC_SUCCESS".
    std::vector<swss::FieldValueTuple> values;
    values.emplace_back("err_str", status.isOk() ? status.codeStr() : status.message);
    for (const auto& fv : route.fields) values.emplace_back(fv);
    channel_.send(status.codeStr(), route.respKey, values);

    if (status.isOk()) {
        std::vector<swss::FieldValueTuple> state(route.fields.begin(), route.fields.end());
        table_.set(route.respKey, state);
    }
}

void ResultWriter::routeRemoved(const std::string& respKey) {
    std::vector<swss::FieldValueTuple> values{{"err_str", "SWSS_RC_SUCCESS"}};
    channel_.send("SWSS_RC_SUCCESS", respKey, values);
    table_.del(respKey);
}

}  // namespace sd::sysdb
