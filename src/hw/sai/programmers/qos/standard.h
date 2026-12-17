#pragma once

#include "hw/sai/Programmer.h"

namespace sd::hw {

// QoS maps, schedulers, WRED/ECN profiles, queue bindings and port QoS
// bindings (including PFC enable), standard SAI. Schedulers are bound with
// SAI_QUEUE_ATTR_SCHEDULER_PROFILE_ID.
class StandardQosProgrammer : public Programmer {
public:
    using Programmer::Programmer;

    Status create(const core::Change& c) override;
    Status update(const core::Change& c) override;
    Status remove(const core::Change& c) override;
    void dump(std::ostream& os) const override;

protected:
    // Hook for WRED features outside standard SAI, checked before the profile
    // is created or changed. Standard SAI has no fast ECN marking.
    virtual Status checkWredExtensions(const core::Wred& w);

    Status setWred(sai_object_id_t oid, const core::Wred& w);
    Status bindQueue(const core::QueueBinding& b, bool clear);
    Status bindPort(const core::PortQos& p, bool clear);
};

}  // namespace sd::hw
