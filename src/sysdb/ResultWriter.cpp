#include "sysdb/ResultWriter.h"

#include <algorithm>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <swss/rediscommand.h>
#include <swss/redisreply.h>

#include "core/RouteAudit.h"

namespace sd::sysdb {
namespace {

using Json = nlohmann::json;
constexpr size_t kBatchSize = 100;

// Only the active instance may publish. An erased DB or a newer writer
// invalidates this instance: stop rather than resurrect old success records.
long long eval(swss::DBConnector& db, const char* script, const std::vector<std::string>& args) {
    std::vector<std::string> cmd{"EVAL", script, "0"};
    cmd.insert(cmd.end(), args.begin(), args.end());
    swss::RedisCommand command;
    command.format(cmd);
    swss::RedisReply reply(&db, command, REDIS_REPLY_INTEGER);
    auto value = reply.getReply<long long>();
    if (value < 0) throw std::runtime_error("route feedback epoch or sequence lost");
    return value;
}

constexpr char kStart[] = R"lua(
local e = redis.call('INCR', 'SD_ROUTE_EPOCH')
redis.call('HSET', 'SD_ROUTE_PROGRESS', 'epoch', redis.call('GET', 'SD_ROUTE_EPOCH'),
           'sequence', '0', 'batches', '0')
redis.call('DEL', 'SD_ROUTE_AUDIT')
redis.call('SET', 'SD_ROUTE_LEASE', redis.call('GET', 'SD_ROUTE_EPOCH'), 'EX', 5)
return e
)lua";

// Commit a bounded set of current states, then publish notifications. Progress
// describes the output stream only. It is never proof that all routes succeeded.
constexpr char kCommit[] = R"lua(
local progress = 'SD_ROUTE_PROGRESS'
if redis.call('HGET',progress,'epoch') ~= ARGV[1]
   or redis.call('HGET',progress,'sequence') ~= ARGV[2] then return -1 end
local rows = cjson.decode(ARGV[4])
for _,r in ipairs(rows) do
    local name = 'SD_ROUTE_FEEDBACK'..ARGV[3]..r.prefix
    local old = redis.call('HGET', name, 'resp_key')
    if old and old ~= r.key then redis.call('DEL', 'ROUTE_TABLE'..ARGV[3]..old) end
    local installed = 'ROUTE_TABLE'..ARGV[3]..r.key
    redis.call('DEL', installed)
    if (r.phase == 'ready' or r.phase == 'degraded') and #r.fields > 0 then
        redis.call('HSET', installed, unpack(r.fields))
    end
    redis.call('HSET',name,'prefix',r.prefix,'resp_key',r.key,'epoch',ARGV[1],
               'sequence',r.seq,'generation',r.gen,'phase',r.phase,'requested',r.requested,
               'active',r.active,'programmed',r.programmed,'code',r.code,'reason',r.reason)
    if r.phase == 'removed' then redis.call('EXPIRE',name,300)
    else redis.call('PERSIST', name) end
end
redis.call('HSET',progress,'sequence',rows[#rows].seq)
redis.call('HINCRBY',progress,'batches',1)
redis.call('SET','SD_ROUTE_LEASE',ARGV[1],'EX',5)
for _,r in ipairs(rows) do
    redis.call('PUBLISH','APPL_DB_ROUTE_TABLE_RESPONSE_CHANNEL',r.message)
end
redis.call('PUBLISH','SD_ROUTE_PROGRESS_CHANNEL',ARGV[1]..':'..rows[#rows].seq)
return #rows
)lua";

}  // namespace

ResultWriter::ResultWriter(swss::DBConnector& db)
    : db_(db), separator_(swss::SonicDBConfig::getSeparator(&db)),
      epoch_(std::to_string(eval(db, kStart, {}))) {}

void ResultWriter::routeInstalled(const core::RouteIntent& route, const Status& status) {
    // NotificationProducer encodes the channel payload as alternating strings.
    // Never let an error message equal the success token checked by fpmsyncd.
    std::string error = status.isOk() || status.message.empty() || status.message == "SWSS_RC_SUCCESS"
                            ? status.codeStr() : status.message;
    Json message = Json::array({status.codeStr(), route.respKey, "err_str", error});
    for (const auto& [key, value] : route.fields) {
        if (key == "err_str") continue;
        message.push_back(key);
        message.push_back(value);
    }
    staged_[route.respKey] = {route.fields, message.dump()};
}

void ResultWriter::routeRemoved(const std::string& respKey) {
    staged_[respKey] = {{}, Json::array({"SWSS_RC_SUCCESS", respKey, "err_str", "SWSS_RC_SUCCESS"}).dump()};
}

void ResultWriter::routeFeedback(const std::vector<core::RouteFeedback>& changes) {
    for (size_t start = 0; start < changes.size(); start += kBatchSize) {
        Json rows = Json::array();
        size_t end = std::min(start + kBatchSize, changes.size());
        for (size_t i = start; i < end; ++i) {
            const auto& f = changes[i];
            const auto& response = staged_.at(f.respKey);
            auto fields = Json::array();
            for (const auto& [key, value] : response.fields) {
                fields.push_back(key);
                fields.push_back(value);
            }
            rows.push_back({{"prefix", f.prefix}, {"key", f.respKey}, {"gen", std::to_string(f.generation)},
                            {"seq", std::to_string(sequence_ + rows.size() + 1)}, {"phase", toString(f.phase)},
                            {"requested", f.requested}, {"active", f.active}, {"programmed", f.programmed ? "1" : "0"},
                            {"code", f.status.codeStr()}, {"reason", f.status.message}, {"fields", std::move(fields)},
                            {"message", response.message}});
        }
        eval(db_, kCommit, {epoch_, std::to_string(sequence_), separator_, rows.dump()});
        sequence_ += rows.size();
    }
    staged_.clear();
}

void ResultWriter::heartbeat() {
    eval(db_, R"lua(
if redis.call('HGET','SD_ROUTE_PROGRESS','epoch') ~= ARGV[1] then return -1 end
redis.call('SET','SD_ROUTE_LEASE',ARGV[1],'EX',5)
return 1
)lua", {epoch_});
}

void ResultWriter::audit(const core::RouteAudit& a) {
    auto issues = Json::array();
    for (const auto& i : a.issues) {
        if (issues.size() >= 32) break;
        issues.push_back({{"prefix", i.prefix}, {"kind", toString(i.kind)}, {"detail", i.detail}});
    }
    eval(db_, R"lua(
if redis.call('HGET','SD_ROUTE_PROGRESS','epoch') ~= ARGV[1] then return -1 end
redis.call('HSET','SD_ROUTE_AUDIT','epoch',ARGV[1],'sequence',ARGV[2],'checked',ARGV[3],
           'missing',ARGV[4],'unexpected',ARGV[5],'mismatched',ARGV[6],'unknown',ARGV[7],
           'enumerated',ARGV[8],'issues',ARGV[9])
return redis.call('HINCRBY','SD_ROUTE_AUDIT','round',1)
)lua", {epoch_, std::to_string(sequence_), std::to_string(a.checked), std::to_string(a.missing),
        std::to_string(a.unexpected), std::to_string(a.mismatched), std::to_string(a.unknown),
        a.enumerated ? "1" : "0", issues.dump()});
}

}  // namespace sd::sysdb
