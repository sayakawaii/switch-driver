#include <functional>
#include <map>

#include "hw/sai/Programmer.h"
#include "hw/sai/programmers/copp/standard.h"
#include "hw/sai/programmers/dropmon/standard.h"
#include "hw/sai/programmers/placeholder.h"
#include "hw/sai/programmers/port_hostif/standard.h"
#include "hw/sai/programmers/qos/standard.h"
#include "hw/sai/programmers/qos/tomahawk.h"
#include "hw/sai/programmers/route/standard.h"
#include "hw/sai/programmers/sampling/standard.h"

namespace sd::hw {

using core::ObjectType;

const std::vector<FeatureInfo>& saiFeatures() {
    static const std::vector<FeatureInfo> features = {
        {"port_hostif", {ObjectType::Port, ObjectType::Hostif}},
        {"route",
         {ObjectType::Rif, ObjectType::Neighbor, ObjectType::NextHop, ObjectType::NextHopGroup, ObjectType::Route}},
        {"copp", {ObjectType::Policer, ObjectType::TrapGroup, ObjectType::Trap}},
        {"qos",
         {ObjectType::QosMap, ObjectType::Scheduler, ObjectType::Wred, ObjectType::QueueBinding, ObjectType::PortQos}},
        {"sampling", {ObjectType::SamplePacket, ObjectType::PortSample}},
        {"dropmon", {ObjectType::DropMonitor}},
    };
    return features;
}

std::unique_ptr<Programmer> makeProgrammer(const std::string& feature, const std::string& impl, SaiContext& ctx) {
#ifdef SD_VENDOR_ADAPTER
    if (auto p = makeVendorProgrammer(feature, impl, ctx)) return p;
#endif
    using Factory = std::function<std::unique_ptr<Programmer>(SaiContext&)>;
    auto placeholder = [](std::string reason) -> Factory {
        return [reason](SaiContext& c) { return std::make_unique<PlaceholderProgrammer>(c, reason); };
    };
    static const std::map<std::pair<std::string, std::string>, Factory> factories = {
        {{"port_hostif", "standard"}, [](SaiContext& c) { return std::make_unique<StandardPortProgrammer>(c); }},
        {{"route", "standard"}, [](SaiContext& c) { return std::make_unique<StandardRouteProgrammer>(c); }},
        {{"copp", "standard"}, [](SaiContext& c) { return std::make_unique<StandardCoppProgrammer>(c); }},
        {{"qos", "standard"}, [](SaiContext& c) { return std::make_unique<StandardQosProgrammer>(c); }},
        {{"qos", "th5"}, [](SaiContext& c) { return std::make_unique<TomahawkQosProgrammer>(c, "th5"); }},
        {{"qos", "th6"}, [](SaiContext& c) { return std::make_unique<TomahawkQosProgrammer>(c, "th6"); }},
        {{"sampling", "standard"}, [](SaiContext& c) { return std::make_unique<StandardSamplingProgrammer>(c); }},
        {{"sampling", "th5"}, placeholder("th5 sampling via Extended SAI (placeholder)")},
        {{"sampling", "th6"}, placeholder("th6 sampling via Extended SAI (placeholder)")},
        {{"dropmon", "standard"}, [](SaiContext& c) { return std::make_unique<StandardDropProgrammer>(c); }},
        {{"dropmon", "th5"}, placeholder("th5 Mirror-on-Drop via Extended SAI (placeholder)")},
        {{"dropmon", "th6"}, placeholder("th6 Mirror-on-Drop via Extended SAI (placeholder)")},
    };
    auto it = factories.find({feature, impl});
    return it == factories.end() ? nullptr : it->second(ctx);
}

}  // namespace sd::hw
