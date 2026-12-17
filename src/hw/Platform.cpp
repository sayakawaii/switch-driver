#include "hw/Platform.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

namespace sd::hw {

const char* toString(DropMonitorMethod m) {
    switch (m) {
        case DropMonitorMethod::None: return "none";
        case DropMonitorMethod::Mod: return "mod";
        case DropMonitorMethod::Tam: return "tam";
    }
    return "?";
}

Status parsePlatform(const std::string& text, Platform& out) {
    try {
        auto j = nlohmann::json::parse(text);
        Platform p;
        p.name = j.at("name").get<std::string>();
        p.caps.chip = j.value("chip", p.name);
        if (j.contains("capabilities")) {
            const auto& c = j["capabilities"];
            p.caps.queuesPerPort = c.value("queues_per_port", p.caps.queuesPerPort);
            p.caps.cpuQueues = c.value("cpu_queues", p.caps.cpuQueues);
            p.caps.maxPolicers = c.value("max_policers", p.caps.maxPolicers);
            p.caps.egressSampling = c.value("egress_sampling", p.caps.egressSampling);
            p.caps.bufferBytes = c.value("buffer_bytes", p.caps.bufferBytes);
            p.caps.maxEcmpMembers = c.value("max_ecmp_members", p.caps.maxEcmpMembers);
            auto ecn = c.value("ecn_mark", std::string("wred"));
            if (ecn == "wred") {
                p.caps.ecnMark = EcnMark::Wred;
            } else if (ecn == "fast") {
                p.caps.ecnMark = EcnMark::Fast;
            } else {
                return Status::error(Code::InvalidParam, "ecn_mark: " + ecn);
            }
            auto dm = c.value("drop_monitor", std::string("none"));
            if (dm == "none") {
                p.caps.dropMonitor = DropMonitorMethod::None;
            } else if (dm == "mod") {
                p.caps.dropMonitor = DropMonitorMethod::Mod;
            } else if (dm == "tam") {
                p.caps.dropMonitor = DropMonitorMethod::Tam;
            } else {
                return Status::error(Code::InvalidParam, "drop_monitor: " + dm);
            }
        }
        if (j.contains("sai_profile")) {
            for (const auto& [k, v] : j["sai_profile"].items()) p.saiProfile[k] = v.get<std::string>();
        }
        if (j.contains("programmers")) {
            for (const auto& [k, v] : j["programmers"].items()) p.programmers[k] = v.get<std::string>();
        }
        out = std::move(p);
        return Status::ok();
    } catch (const std::exception& e) {
        return Status::error(Code::InvalidParam, std::string("platform json: ") + e.what());
    }
}

Status loadPlatform(const std::string& path, Platform& out) {
    std::ifstream in(path);
    if (!in) return Status::error(Code::NotFound, "cannot open " + path);
    std::stringstream ss;
    ss << in.rdbuf();
    auto st = parsePlatform(ss.str(), out);
    if (!st.isOk()) st.message = path + ": " + st.message;
    return st;
}

std::string findPlatform(const std::string& nameOrPath, const std::vector<std::string>& dirs) {
    if (nameOrPath.find('/') != std::string::npos ||
        (nameOrPath.size() > 5 && nameOrPath.compare(nameOrPath.size() - 5, 5, ".json") == 0)) {
        return nameOrPath;
    }
    for (const auto& d : dirs) {
        auto p = std::filesystem::path(d) / (nameOrPath + ".json");
        if (std::filesystem::exists(p)) return p.string();
    }
    return "";
}

Status loadSaiProfile(const std::string& path, std::map<std::string, std::string>& out) {
    std::ifstream in(path);
    if (!in) return Status::error(Code::NotFound, "cannot open " + path);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        out[line.substr(0, pos)] = line.substr(pos + 1);
    }
    return Status::ok();
}

}  // namespace sd::hw
