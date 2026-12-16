#pragma once

#include <string>

#include "core/intent.h"

namespace sd::sysdb {

// Apply one APPL_DB entry (SONiC format, as written by intfmgrd, neighsyncd
// and fpmsyncd) to the intent. Return false if the entry is ignored.
bool applyIntf(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyNeigh(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyRoute(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);

}  // namespace sd::sysdb
