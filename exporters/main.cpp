#include "exporters/Collector.h"
#include "exporters/DropSource.h"
#include "exporters/SampleSource.h"

#include <charconv>
#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <thread>

#include <nlohmann/json.hpp>
#ifdef SD_WITH_SYSDB
#include <swss/dbconnector.h>
#include <swss/table.h>
#endif

#include "sysdb/parse.h"

namespace {
using namespace sd::exporters;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

volatile std::sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }

uint32_t number(const Json& value) {
    const auto text = value.is_string() ? value.get<std::string>() : value.dump();
    uint32_t n;
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end) throw std::invalid_argument("invalid unsigned integer");
    return n;
}

std::vector<uint8_t> header(const Json& record) {
    const auto hex = record.at("header_hex").get<std::string>();
    if (hex.empty() || hex.size() % 2 || hex.size() > 131070) throw std::invalid_argument("bad header length");
    std::vector<uint8_t> bytes(hex.size() / 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto* start = hex.data() + 2 * i;
        const auto result = std::from_chars(start, start + 2, bytes[i], 16);
        if (result.ec != std::errc{} || result.ptr != start + 2) throw std::invalid_argument("bad header_hex");
    }
    return bytes;
}

// Replay contains observations, never forwarding traffic. In live mode the
// kernel supplies the same SampledPacket / DropRecord structures.
void decode(const Json& j, SampledPacket& sample) {
    const auto direction = j.at("direction").get<std::string>();
    if (direction != "ingress" && direction != "egress") throw std::invalid_argument("bad direction");
    sample.egress = direction == "egress";
    sample.sampleRate = number(j.at("rate"));
    sample.header = header(j);
    sample.originalLength = number(j.at("original_length"));
    if (j.contains("iif")) sample.ingressIfindex = number(j.at("iif"));
    if (j.contains("oif")) sample.egressIfindex = number(j.at("oif"));
}

void decode(const Json& j, DropRecord& drop) {
    drop.ingressPort = j.at("ingress_port").get<std::string>();
    drop.reason = j.at("reason").get<std::string>();
    drop.detail = j.value("detail", "");
    if (j.contains("queue")) drop.queue = number(j.at("queue"));
    if (j.contains("original_length")) drop.originalLength = number(j.at("original_length"));
    drop.header = header(j);
}

class Config {
public:
    Config(std::string file, const std::string& db) : file_(std::move(file)) {
        if (!file_.empty()) return;
#ifdef SD_WITH_SYSDB
        swss::SonicDBConfig::initialize(db);
        db_ = std::make_unique<swss::DBConnector>("CONFIG_DB", 0);
#else
        (void)db;
        throw std::invalid_argument("portable build requires --config");
#endif
    }

    Json read(const std::string& mode) {
        Json config;
        if (!file_.empty()) {
            std::ifstream in(file_);
            if (!in) throw std::runtime_error("cannot open " + file_);
            Json doc = Json::parse(in);
            config["exporter"] = doc.at("SD_EXPORTER").at(mode);
            if (mode == "dropmon") config["policy"] = doc.at("SD_DROP_MONITOR").at("global");
        }
#ifdef SD_WITH_SYSDB
        else {
            auto row = [&](const std::string& table, const std::string& key) {
                swss::Table t(db_.get(), table);
                std::vector<swss::FieldValueTuple> pairs;
                Json result = Json::object();
                if (t.get(key, pairs))
                    for (const auto& [k, v] : pairs) result[k] = v;
                return result;
            };
            config["exporter"] = row("SD_EXPORTER", mode);
            if (mode == "dropmon") config["policy"] = row("SD_DROP_MONITOR", "global");
        }
#endif
        return config;
    }

private:
    std::string file_;
#ifdef SD_WITH_SYSDB
    std::unique_ptr<swss::DBConnector> db_;
#endif
};

struct Pipeline {
    std::unique_ptr<Collector> collector;
    std::unique_ptr<SampleSource> samples;
    std::unique_ptr<DropSource> drops;
    std::unique_ptr<SampleEncoder> v9;
    std::unique_ptr<DropEncoder> reports;
    std::set<std::string> classes;

    Pipeline(const Json& config, bool replay) {
        const auto& row = config.at("exporter");
        if (row.empty()) return;  // SD_EXPORTER was removed
        if (config.contains("policy")) {
            const auto& policy = config.at("policy");
            if (policy.empty()) return;
            sd::core::FieldValues fields;
            for (const auto& [k, v] : policy.items()) fields.emplace_back(k, v.get<std::string>());
            sd::core::Intent intent;
            if (!sd::sysdb::applyDropMonitor(intent, "global", "SET", fields))
                throw std::invalid_argument("invalid drop policy");
            if (!intent.dropmon.enabled) return;
            for (const auto c : intent.dropmon.classes) classes.insert(sd::features::dropmon::toString(c));
            reports = makeDropReportEncoder(intent.dropmon.includeInnerHeaders);
            if (!replay) drops = makeNetDmSource(row.value("netdev", ""));
        } else {
            v9 = makeNetStreamV9Encoder(row.contains("source_id") ? number(row.at("source_id")) : 0);
            if (!replay) samples = makePsampleSource(row.value("group", "packets"));
        }
        const auto port = number(row.at("port"));
        if (!port || port > 65535) throw std::invalid_argument("invalid collector port");
        collector = std::make_unique<Collector>(row.at("collector").get<std::string>(), port,
                                                row.at("interface").get<std::string>());
    }

    bool step(const Json* replay) {
        std::vector<std::vector<uint8_t>> datagrams;
        if (v9) {
            SampledPacket p;
            if (replay) decode(*replay, p);
            else if (!samples->next(p, 250)) return true;
            v9->add(p);
            datagrams = v9->flush();
        } else {
            DropRecord d;
            if (replay) decode(*replay, d);
            else if (!drops->next(d, 250)) return true;
            if (!classes.count(d.reason)) return true;
            reports->add(d);
            datagrams = reports->flush();
        }
        if (datagrams.empty()) return false;
        for (const auto& d : datagrams)
            if (!collector->send(d)) return false;
        return true;
    }
};

int run(int argc, char** argv) {
    const std::string usage =
        "usage: sd-exporter netstream|dropmon [--config FILE | --db-config FILE] [--replay JSONL]";
    const std::string mode = argc > 1 ? argv[1] : "";
    if ((mode != "netstream" && mode != "dropmon") || argc % 2) throw std::invalid_argument(usage);
    std::string file, db, replay;
    for (int i = 2; i < argc; i += 2) {
        const std::string opt = argv[i];
        if (opt == "--config" && db.empty()) file = argv[i + 1];
        else if (opt == "--db-config" && file.empty()) db = argv[i + 1];
        else if (opt == "--replay") replay = argv[i + 1];
        else throw std::invalid_argument(usage);
    }
    Config config(file, db.empty() ? "/var/run/redis/sonic-db/database_config.json" : db);
    if (!replay.empty()) {
        Pipeline out(config.read(mode), true);
        if (!out.collector) throw std::runtime_error("no active exporter or drop policy");
        std::ifstream input(replay);
        if (!input) throw std::runtime_error("cannot open " + replay);
        for (std::string line; std::getline(input, line);) {
            const auto record = Json::parse(line);
            if (!out.step(&record)) throw std::runtime_error("invalid record or UDP send failed");
        }
        if (!input.eof()) throw std::runtime_error("replay read failed");
        return 0;
    }

    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    Json last;
    std::unique_ptr<Pipeline> out;
    auto refresh = Clock::now();
    uint64_t failed = 0;
    while (!stopping) {
        if (Clock::now() >= refresh) {
            auto next = config.read(mode);
            if (next != last) {
                out = std::make_unique<Pipeline>(next, false);
                last = std::move(next);
                std::cerr << mode << (out->collector ? " configured\n" : " disabled\n");
            }
            if (failed) std::cerr << mode << ": rejected records or UDP send failures: " << failed << '\n';
            failed = 0;
            refresh = Clock::now() + std::chrono::seconds(2);
        }
        if (!out->collector) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        else if (!out->step(nullptr)) ++failed;
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "sd-exporter: " << e.what() << '\n';
        return 1;
    }
}
