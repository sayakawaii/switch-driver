#pragma once

#include <string>

#include "core/model.h"

namespace sd::core {

// {"<type>": {"<key>": {fields...}}}, the format tools/compare/compare.py reads.
std::string toJson(const SwitchState& state);

}  // namespace sd::core
