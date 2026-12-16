#pragma once

#include <string>

namespace sd {

// Result of programming one object. Code names follow SONiC's SWSS_RC_* so the
// route response channel stays compatible with fpmsyncd.
enum class Code {
    Success,
    Full,         // resource exhausted; retried
    NotExecuted,  // a dependency is not programmed yet; retried
    InvalidParam,
    NotFound,
    Exists,
    InUse,
    Unimplemented,
    Internal,
};

struct Status {
    Code code = Code::Success;
    std::string message;

    static Status ok() { return {}; }
    static Status error(Code c, std::string msg) { return {c, std::move(msg)}; }

    bool isOk() const { return code == Code::Success; }
    bool retryable() const { return code == Code::Full || code == Code::NotExecuted; }
    const char* codeStr() const;
};

}  // namespace sd
