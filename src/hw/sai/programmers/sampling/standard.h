#pragma once

#include "hw/sai/Programmer.h"
#include "hw/sai/programmers/telemetry.h"

namespace sd::hw {

class StandardSamplingProgrammer : public Programmer {
public:
    using Programmer::Programmer;
    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

private:
    struct Binding {
        sai_object_id_t ingress = SAI_NULL_OBJECT_ID;
        sai_object_id_t egress = SAI_NULL_OBJECT_ID;
    };
    Status bind(const core::PortSample& p);
    Status program(sai_object_id_t port, const Binding& old, const Binding& next);
    std::map<std::string, Binding> bindings_;
    TelemetryObjects channel_;
};

}  // namespace sd::hw
