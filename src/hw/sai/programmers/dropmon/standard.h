#pragma once

#include "hw/sai/Programmer.h"
#include "hw/sai/programmers/telemetry.h"

namespace sd::hw {

// SAI TAM -> local collector -> user-defined trap -> NET_DM/events.
// Remote collector addresses and header selection belong to the exporter.
class StandardDropProgrammer : public Programmer {
public:
    using Programmer::Programmer;
    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

private:
    Status setup();
    Status addEvent(const std::string& cls);
    Status setClasses(const std::vector<std::string>& classes);
    Status pruneEvents();
    Status bind(bool enable);
    Status teardown();

    TelemetryObjects objects_;
    sai_object_id_t collector_ = SAI_NULL_OBJECT_ID;
    sai_object_id_t action_ = SAI_NULL_OBJECT_ID;
    std::map<std::string, sai_object_id_t> events_;
    std::vector<std::string> active_;
    sai_object_id_t tam_ = SAI_NULL_OBJECT_ID;
    bool bound_ = false;
};

}  // namespace sd::hw
