#include <csignal>
#include <fstream>
#include <memory>
#include <string>

#include <swss/dbconnector.h>
#include <swss/select.h>
#include <swss/selectabletimer.h>

#include "common/log.h"
#include "core/FwdCore.h"
#include "hw/fake/FakeHwSwitch.h"
#include "hw/sai/SaiHwSwitch.h"
#include "sysdb/ResultWriter.h"
#include "sysdb/Source.h"

namespace {

volatile std::sig_atomic_t g_stop = 0;

void onSignal(int) { g_stop = 1; }

void usage() {
    std::fprintf(stderr,
                 "usage: switch-driver [--db-config PATH] [--backend sai|fake]\n"
                 "                     [--profile KEY=VALUE]... [--fake-capacity route=N]\n"
                 "                     [--dump PATH]\n");
}

bool splitKv(const std::string& s, std::string& k, std::string& v) {
    auto pos = s.find('=');
    if (pos == std::string::npos) return false;
    k = s.substr(0, pos);
    v = s.substr(pos + 1);
    return true;
}

void writeDump(const std::string& path, const sd::core::SwitchState& state, const sd::hw::SaiHwSwitch* sai) {
    std::ofstream out(path, std::ios::trunc);
    for (size_t i = 0; i < sd::core::kObjectTypeCount; ++i) {
        auto t = static_cast<sd::core::ObjectType>(i);
        for (const auto& [key, _] : state.table(t)) out << sd::core::toString(t) << " " << key << "\n";
    }
    if (sai) out << "--- sai\n" << sai->dump();
}

}  // namespace

int main(int argc, char** argv) {
    std::string dbConfig = "/var/run/redis/sonic-db/database_config.json";
    std::string backend = "sai";
    std::string dumpPath;
    size_t routeCapacity = 0;
    sd::hw::SaiConfig saiCfg;
    saiCfg.profile = {
        {"SAI_VS_SWITCH_TYPE", "SAI_VS_SWITCH_TYPE_BCM56850"},
        {"SAI_VS_HOSTIF_USE_TAP_DEVICE", "false"},
    };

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
        } else if (arg == "--profile" && splitKv(next(), k, v)) {
            saiCfg.profile[k] = v;
        } else if (arg == "--fake-capacity" && splitKv(next(), k, v) && k == "route") {
            routeCapacity = std::stoul(v);
        } else if (arg == "--dump") {
            dumpPath = next();
        } else {
            usage();
            return 2;
        }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    swss::SonicDBConfig::initialize(dbConfig);
    swss::DBConnector applDb("APPL_DB", 0);
    swss::DBConnector applStateDb("APPL_STATE_DB", 0);

    std::unique_ptr<sd::hw::HwSwitch> hw;
    sd::hw::SaiHwSwitch* sai = nullptr;
    if (backend == "sai") {
        auto s = std::make_unique<sd::hw::SaiHwSwitch>(saiCfg);
        if (auto st = s->init(); !st.isOk()) {
            SD_ERR("sai init failed: %s", st.message.c_str());
            return 1;
        }
        sai = s.get();
        hw = std::move(s);
    } else if (backend == "fake") {
        auto f = std::make_unique<sd::hw::FakeHwSwitch>();
        if (routeCapacity) f->setCapacity(sd::core::ObjectType::Route, routeCapacity);
        hw = std::move(f);
    } else {
        usage();
        return 2;
    }

    sd::sysdb::ResultWriter writer(applStateDb);
    sd::core::FwdCore core(*hw, &writer);
    sd::sysdb::Source source(applDb, core);

    swss::Select sel;
    source.addTo(sel);
    swss::SelectableTimer retryTimer(timespec{1, 0});
    sel.addSelectable(&retryTimer);
    retryTimer.start();

    SD_INFO("switch-driver running, backend=%s", backend.c_str());
    while (!g_stop) {
        swss::Selectable* s = nullptr;
        int rc = sel.select(&s, 1000);
        if (rc != swss::Select::OBJECT) continue;

        if (s == &retryTimer) {
            if (!core.hasPending()) continue;
        } else if (source.owns(s)) {
            source.drain(s);
        }
        core.reconcile();
        if (!dumpPath.empty()) writeDump(dumpPath, core.programmed(), sai);
    }
    SD_INFO("switch-driver stopped");
    return 0;
}
