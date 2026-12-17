#pragma once

#include <map>
#include <set>
#include <string>

#include "hw/sai/Programmer.h"

namespace sd::hw {

// Port configuration (lane binding, admin state, MTU) and one netdev host
// interface per port. With libsaivs and SAI_VS_HOSTIF_USE_TAP_DEVICE=true the
// host interface is a tap the kernel routes through.
class StandardPortProgrammer : public Programmer {
public:
    using Programmer::Programmer;

    Status init() override;
    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

    // Mirrors a port oper status change onto its host interface. Returns the
    // port name, empty if the port is not configured.
    std::string operStatusChanged(sai_object_id_t port, bool up);

private:
    Status createHwPort(const std::string& name, const core::Port& p);
    Status setPortAttrs(sai_object_id_t port, const core::Port& p, const core::Port* old);
    Status setHostifOper(sai_object_id_t hostif, bool up);

    std::map<std::string, core::Port> ports_;
    std::set<sai_object_id_t> created_;  // ports this programmer created, removed with their Port object
};

}  // namespace sd::hw
