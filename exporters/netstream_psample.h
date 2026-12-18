#pragma once

#include <optional>

#include "exporters/Genl.h"
#include "exporters/SampleSource.h"

namespace sd::exporters {

// Decode one PSAMPLE_CMD_SAMPLE message. Separate from the live subscription
// so unit tests do not need a privileged kernel multicast group.
bool decodePsample(Attrs attrs, std::optional<uint32_t> filter, SampledPacket& out);

}  // namespace sd::exporters
