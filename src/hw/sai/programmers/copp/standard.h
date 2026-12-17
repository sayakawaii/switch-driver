#pragma once

#include <map>
#include <string>

#include "hw/sai/Programmer.h"

namespace sd::hw {

// Policer, hostif trap group and hostif trap, standard SAI. The "default" trap
// group is the switch's default group: it is configured, never created.
class StandardCoppProgrammer : public Programmer {
public:
    using Programmer::Programmer;

    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

    // SAI trap type for a COPP_TABLE trap id; false if unknown.
    static bool trapType(const std::string& id, sai_hostif_trap_type_t& out);

protected:
    Status setPolicerRates(sai_object_id_t oid, const core::Policer& p);
    Status setTrapGroup(sai_object_id_t oid, const core::TrapGroup& g);

    std::map<std::string, core::Policer> policers_;
};

}  // namespace sd::hw
