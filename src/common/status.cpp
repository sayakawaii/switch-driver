#include "common/status.h"

namespace sd {

const char* Status::codeStr() const {
    switch (code) {
        case Code::Success: return "SWSS_RC_SUCCESS";
        case Code::Full: return "SWSS_RC_FULL";
        case Code::NotExecuted: return "SWSS_RC_NOT_EXECUTED";
        case Code::InvalidParam: return "SWSS_RC_INVALID_PARAM";
        case Code::NotFound: return "SWSS_RC_NOT_FOUND";
        case Code::Exists: return "SWSS_RC_EXISTS";
        case Code::InUse: return "SWSS_RC_IN_USE";
        case Code::Unimplemented: return "SWSS_RC_UNIMPLEMENTED";
        case Code::Internal: return "SWSS_RC_INTERNAL";
    }
    return "SWSS_RC_UNKNOWN";
}

}  // namespace sd
