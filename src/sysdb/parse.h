#pragma once

#include <string>

#include "core/intent.h"

namespace sd::sysdb {

using Handler = bool (*)(core::Intent&, const std::string& key, const std::string& op, const core::FieldValues&);

// Apply one APPL_DB entry (SONiC format, as written by intfmgrd, neighsyncd,
// fpmsyncd and coppmgrd) to the intent. Return false if the entry is ignored.
bool applyIntf(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyNeigh(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyRoute(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyCopp(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);

// CONFIG_DB entries. Keys are relative to the table ("Ethernet0", "Ethernet0|3").
bool applyPort(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyDscpToTc(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyTcToQueue(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyTcToPg(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyPfcToQueue(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyScheduler(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyWred(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyQueue(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyPortQos(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applySampling(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);
bool applyDropMonitor(core::Intent& intent, const std::string& key, const std::string& op, const core::FieldValues& fvs);

}  // namespace sd::sysdb
