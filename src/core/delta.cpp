#include "core/delta.h"

namespace sd::core {

const char* toString(Op op) {
    switch (op) {
        case Op::Create: return "create";
        case Op::Update: return "update";
        case Op::Remove: return "remove";
    }
    return "?";
}

StateDelta computeDelta(const SwitchState& from, const SwitchState& to) {
    StateDelta delta;
    for (size_t i = 0; i < kObjectTypeCount; ++i) {
        auto t = static_cast<ObjectType>(i);
        for (const auto& [key, obj] : to.table(t)) {
            if (!from.contains(t, key)) delta.push_back({Op::Create, key, obj});
        }
    }
    for (size_t i = 0; i < kObjectTypeCount; ++i) {
        auto t = static_cast<ObjectType>(i);
        for (const auto& [key, obj] : to.table(t)) {
            const Object* old = from.find(t, key);
            if (old && !(*old == obj)) delta.push_back({Op::Update, key, obj});
        }
    }
    for (size_t i = kObjectTypeCount; i-- > 0;) {
        auto t = static_cast<ObjectType>(i);
        for (const auto& [key, obj] : from.table(t)) {
            if (!to.contains(t, key)) delta.push_back({Op::Remove, key, obj});
        }
    }
    return delta;
}

void applyChange(SwitchState& state, const Change& change) {
    if (change.op == Op::Remove) {
        state.erase(change.type(), change.key);
    } else {
        state.put(change.key, change.obj);
    }
}

}  // namespace sd::core
