#pragma once

#include <string>

#include "hw/sai/programmers/qos/standard.h"

namespace sd::hw {

// Tomahawk 5 / 6 QoS: standard SAI for everything public, plus fast ECN
// marking through Broadcom Extended SAI. The extended attribute is not known
// yet, so asking for fast marking fails with Unimplemented instead of being
// silently ignored.
class TomahawkQosProgrammer : public StandardQosProgrammer {
public:
    TomahawkQosProgrammer(SaiContext& ctx, std::string chip) : StandardQosProgrammer(ctx), chip_(std::move(chip)) {}

protected:
    Status checkWredExtensions(const core::Wred& w) override;

private:
    std::string chip_;
};

}  // namespace sd::hw
