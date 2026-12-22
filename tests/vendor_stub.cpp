// Link test for SD_VENDOR_SAI. No real switch. API query is deliberately
// unreachable when the library reports a different version than the headers.
extern "C" {
#include <sai.h>
}
#include <cstdlib>

extern "C" sai_status_t sai_api_initialize(uint64_t, const sai_service_method_table_t*) {
    return SAI_STATUS_SUCCESS;
}
extern "C" sai_status_t sai_api_uninitialize() { return SAI_STATUS_SUCCESS; }
extern "C" sai_status_t sai_query_api_version(sai_api_version_t* version) {
    *version = SAI_API_VERSION + 1;
    return SAI_STATUS_SUCCESS;
}
extern "C" sai_status_t sai_api_query(sai_api_t, void**) {
    std::abort();  // ABI check must precede the first table lookup
}
