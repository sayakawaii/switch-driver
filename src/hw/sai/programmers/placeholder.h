#pragma once

#include <string>

#include "hw/sai/Programmer.h"

namespace sd::hw {

// Accepts nothing: every change fails with Unimplemented and the given reason.
// Used for features whose SAI path is not written yet (sampling and drop
// monitoring) and for Extended SAI parts still to be confirmed with the vendor.
class PlaceholderProgrammer : public Programmer {
public:
    PlaceholderProgrammer(SaiContext& ctx, std::string reason) : Programmer(ctx), reason_(std::move(reason)) {}

    Status create(const core::Change& c) override { return fail(c); }
    Status update(const core::Change& c) override { return fail(c); }
    Status remove(const core::Change& c) override { return fail(c); }

private:
    Status fail(const core::Change& c) const {
        return Status::error(Code::Unimplemented, std::string(core::toString(c.type())) + " " + c.key + ": " + reason_);
    }

    std::string reason_;
};

}  // namespace sd::hw
