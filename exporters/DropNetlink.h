#pragma once

#include "exporters/DropSource.h"
#include "exporters/Genl.h"

namespace sd::exporters {

// Decode the Linux NET_DM_CMD_PACKET_ALERT attributes independently of I/O.
bool decodeDropAlert(Attrs attrs, const std::string& netdev, DropRecord& out);

}  // namespace sd::exporters
