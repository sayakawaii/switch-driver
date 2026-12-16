#pragma once

#include <vector>

#include "core/model.h"

namespace sd::core {

enum class Op { Create, Update, Remove };
const char* toString(Op op);

struct Change {
    Op op;
    std::string key;
    Object obj;  // new content for Create/Update, old content for Remove

    ObjectType type() const { return typeOf(obj); }
};

// Ordered so that applying the changes front to back never references a
// missing object: creates bottom-up, then updates, then removes top-down.
using StateDelta = std::vector<Change>;

StateDelta computeDelta(const SwitchState& from, const SwitchState& to);
void applyChange(SwitchState& state, const Change& change);

}  // namespace sd::core
