// Writes one entry into an APPL_DB table the way SONiC producers do
// (ProducerStateTable), so switch-driver sees it exactly like fpmsyncd output.
//
//   sd-appl-write [--db-config PATH] TABLE KEY field=value...
//   sd-appl-write [--db-config PATH] --del TABLE KEY

#include <cstdio>
#include <string>
#include <vector>

#include <swss/dbconnector.h>
#include <swss/producerstatetable.h>

int main(int argc, char** argv) {
    std::string dbConfig = "/var/run/redis/sonic-db/database_config.json";
    bool del = false;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--db-config" && i + 1 < argc) {
            dbConfig = argv[++i];
        } else if (a == "--del") {
            del = true;
        } else {
            args.push_back(a);
        }
    }
    if (args.size() < 2) {
        std::fprintf(stderr, "usage: sd-appl-write [--db-config PATH] [--del] TABLE KEY [field=value...]\n");
        return 2;
    }

    swss::SonicDBConfig::initialize(dbConfig);
    swss::DBConnector db("APPL_DB", 0);
    swss::ProducerStateTable table(&db, args[0]);
    if (del) {
        table.del(args[1]);
        return 0;
    }
    std::vector<swss::FieldValueTuple> fvs;
    for (size_t i = 2; i < args.size(); ++i) {
        auto pos = args[i].find('=');
        if (pos == std::string::npos) {
            std::fprintf(stderr, "bad field %s\n", args[i].c_str());
            return 2;
        }
        fvs.emplace_back(args[i].substr(0, pos), args[i].substr(pos + 1));
    }
    table.set(args[1], fvs);
    return 0;
}
