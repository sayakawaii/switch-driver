#include "hw/sai/programmers/qos/tomahawk.h"

namespace sd::hw {

Status TomahawkQosProgrammer::checkWredExtensions(const core::Wred& w) {
    if (!w.fastMark) return Status::ok();
    // Placeholder: the Extended SAI attribute for fast ECN marking on this chip
    // is to be confirmed with Broadcom.
    return Status::error(Code::Unimplemented, chip_ + ": fast ECN marking needs Extended SAI (placeholder)");
}

}  // namespace sd::hw
