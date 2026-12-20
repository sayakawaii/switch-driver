#include <unistd.h>

#include <csignal>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <swss/dbconnector.h>
#include <swss/select.h>
#include <swss/selectableevent.h>
#include <swss/selectabletimer.h>
#include <swss/table.h>

#include "common/log.h"
#include "core/FwdCore.h"
#include "core/RouteAudit.h"
#include "core/dump.h"
#include "hw/Platform.h"
#include "hw/fake/FakeHwSwitch.h"
#include "hw/sai/SaiHwSwitch.h"
#include "sysdb/ResultWriter.h"
#include "sysdb/Source.h"

namespace {

volatile std::sig_atomic_t g_stop = 0;

void onSignal(int) { g_stop = 1; }

void usage() {
    std::fprintf(stderr,
                 "usage: switch-driver [--mode normal|shadow|replace] [--backend sai|fake]\n"
                 "                     [--platform NAME|PATH] [--sai-profile PATH] [--profile KEY=VALUE]...\n"
                 "                     [--mac SWITCH_SRC_MAC]\n"
                 "                     [--db-config PATH] [--fake-capacity route=N]\n"
                 "                     [--route-audit-interval SECONDS] (0 disables readback)\n"
                 "                     [--dump PATH] [--dump-json PATH]\n"
                 "  normal   consume APPL_DB and publish route responses (default)\n"
                 "  shadow   watch APPL_DB next to orchagent, program a private SAI instance, write nothing\n"
                 "  replace  run instead of orchagent and syncd: normal plus port oper status handling\n");
}

bool splitKv(const std::string& s, std::string& k, std::string& v) {
    auto pos = s.find('=');
    if (pos == std::string::npos) return false;
    k = s.substr(0, pos);
    v = s.substr(pos + 1);
    return true;
}

void writeFile(const std::string& path, const std::string& content) {
    auto tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << content;
    }
    std::filesystem::rename(tmp, path);
}

std::string textDump(const sd::core::SwitchState& state, const sd::hw::SaiHwSwitch* sai) {
    std::string out;
    for (size_t i = 0; i < sd::core::kObjectTypeCount; ++i) {
        auto t = static_cast<sd::core::ObjectType>(i);
        for (const auto& [key, _] : state.table(t)) out += std::string(sd::core::toString(t)) + " " + key + "\n";
    }
    if (sai) out += "--- sai\n" + sai->dump();
    return out;
}

std::vector<std::string> platformDirs() {
    std::vector<std::string> dirs;
    char exe[4096];
    auto n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        auto bin = std::filesystem::path(exe).parent_path();
        dirs.push_back((bin.parent_path() / "share/switch-driver/platform").string());
    }
#ifdef SD_PLATFORM_DIR
    dirs.push_back(SD_PLATFORM_DIR);
#endif
    dirs.push_back("platform");
    return dirs;
}

}  // namespace

int main(int argc, char** argv) {
    std::string dbConfig = "/var/run/redis/sonic-db/database_config.json";
    std::string backend = "sai";
    std::string mode = "normal";
    std::string platformArg = "vs";
    std::string saiProfilePath;
    std::string srcMac;
    std::map<std::string, std::string> profileOverrides;
    std::string dumpPath, jsonPath;
    size_t routeCapacity = 0;
    unsigned auditInterval = 0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(2);
            }
            return argv[++i];
        };
        std::string k, v;
        if (arg == "--db-config") {
            dbConfig = next();
        } else if (arg == "--backend") {
            backend = next();
        } else if (arg == "--mode") {
            mode = next();
        } else if (arg == "--platform") {
            platformArg = next();
        } else if (arg == "--sai-profile") {
            saiProfilePath = next();
        } else if (arg == "--mac") {
            srcMac = next();
        } else if (arg == "--profile" && splitKv(next(), k, v)) {
            profileOverrides[k] = v;
        } else if (arg == "--fake-capacity" && splitKv(next(), k, v) && k == "route") {
            routeCapacity = std::stoul(v);
        } else if (arg == "--route-audit-interval") {
            const auto value = next();
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, auditInterval);
            if (parsed.ec != std::errc{} || parsed.ptr != end) {
                usage();
                return 2;
            }
        } else if (arg == "--dump") {
            dumpPath = next();
        } else if (arg == "--dump-json") {
            jsonPath = next();
        } else {
            usage();
            return 2;
        }
    }
    if (mode != "normal" && mode != "shadow" && mode != "replace") {
        usage();
        return 2;
    }

    sd::hw::Platform platform;
    auto platformPath = sd::hw::findPlatform(platformArg, platformDirs());
    if (platformPath.empty()) {
        SD_ERR("platform %s not found", platformArg.c_str());
        return 1;
    }
    if (auto st = sd::hw::loadPlatform(platformPath, platform); !st.isOk()) {
        SD_ERR("%s", st.message.c_str());
        return 1;
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    swss::SonicDBConfig::initialize(dbConfig);
    swss::DBConnector applDb("APPL_DB", 0);
    swss::DBConnector configDb("CONFIG_DB", 0);
    swss::DBConnector applStateDb("APPL_STATE_DB", 0);

    std::unique_ptr<sd::hw::HwSwitch> hw;
    sd::hw::SaiHwSwitch* sai = nullptr;
    swss::SelectableEvent portEvent;
    if (backend == "sai") {
        auto cfg = sd::hw::SaiConfig::fromPlatform(platform);
        if (!saiProfilePath.empty()) {
            if (auto st = sd::hw::loadSaiProfile(saiProfilePath, cfg.profile); !st.isOk()) {
                SD_ERR("%s", st.message.c_str());
                return 1;
            }
        }
        for (const auto& [k, v] : profileOverrides) cfg.profile[k] = v;
        if (!srcMac.empty()) cfg.srcMac = srcMac;
        // A shadow instance must never create netdevs next to the real ones.
        if (mode == "shadow") cfg.profile["SAI_VS_HOSTIF_USE_TAP_DEVICE"] = "false";

        auto s = std::make_unique<sd::hw::SaiHwSwitch>(cfg);
        if (auto st = s->init(); !st.isOk()) {
            SD_ERR("sai init failed: %s", st.message.c_str());
            return 1;
        }
        s->setEventNotifier([&portEvent] { portEvent.notify(); });
        sai = s.get();
        hw = std::move(s);
    } else if (backend == "fake") {
        auto f = std::make_unique<sd::hw::FakeHwSwitch>(platform.caps);
        if (routeCapacity) f->setCapacity(sd::core::ObjectType::Route, routeCapacity);
        hw = std::move(f);
    } else {
        usage();
        return 2;
    }

    std::unique_ptr<sd::sysdb::ResultWriter> writer;
    if (mode != "shadow") writer = std::make_unique<sd::sysdb::ResultWriter>(applStateDb);
    sd::core::FwdCore core(*hw, writer.get());
    sd::core::RouteAuditor auditor;
    unsigned auditTicks = 0;
    sd::sysdb::Source source(applDb, configDb,
                             mode == "shadow" ? sd::sysdb::Source::ApplMode::Subscribe
                                              : sd::sysdb::Source::ApplMode::Consume,
                             core);
    swss::Table portTable(&applDb, "PORT_TABLE");

    swss::Select sel;
    source.addTo(sel);
    swss::SelectableTimer retryTimer(timespec{1, 0});
    sel.addSelectable(&retryTimer);
    sel.addSelectable(&portEvent);
    retryTimer.start();

    SD_INFO("switch-driver running, mode=%s backend=%s platform=%s", mode.c_str(), backend.c_str(),
            platform.name.c_str());
    while (!g_stop) {
        swss::Selectable* s = nullptr;
        int rc = sel.select(&s, 1000);
        if (rc != swss::Select::OBJECT) continue;

        if (s == &portEvent) {
            auto events = sai->processPortEvents();
            // A shadow instance has no links; orchagent's oper_status in PORT_TABLE is used instead.
            if (mode == "shadow") continue;
            for (const auto& e : events) {
                SD_INFO("port %s oper %s", e.port.c_str(), e.up ? "up" : "down");
                if (e.up) {
                    core.intent().operDown.erase(e.port);
                } else {
                    core.intent().operDown.insert(e.port);
                }
                if (mode == "replace") portTable.hset(e.port, "oper_status", e.up ? "up" : "down");
            }
            if (events.empty()) continue;
        } else if (s == &retryTimer) {
            if (writer) writer->heartbeat();
            if (auditInterval && ++auditTicks >= auditInterval) {
                auditTicks = 0;
                if (auto audit = auditor.step(*hw, core.programmed(), 256)) {
                    if (writer) writer->audit(*audit);
                    if (!audit->issues.empty()) {
                        SD_WARN("route audit: missing=%zu unexpected=%zu mismatched=%zu unknown=%zu",
                                audit->missing, audit->unexpected, audit->mismatched, audit->unknown);
                    }
                }
            }
            if (!core.hasPending()) continue;
        } else if (source.owns(s)) {
            // A single pop may consume the whole batch. Remaining wake-ups
            // must not trigger a full reconciliation or rapid table-full retries.
            if (source.drain(s) == 0) continue;
        }
        core.reconcile();
        if (!dumpPath.empty()) writeFile(dumpPath, textDump(core.programmed(), sai));
        if (!jsonPath.empty()) writeFile(jsonPath, sd::core::toJson(core.programmed()));
    }
    SD_INFO("switch-driver stopped");
    return 0;
}
