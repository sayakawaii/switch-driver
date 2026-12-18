#pragma once

extern "C" {
#include <sai.h>
}

#include <cstdio>
#include <string>

namespace sd::hw {

sai_ip_address_t toSaiIp(const std::string& ip);
sai_ip_prefix_t toSaiPrefix(const std::string& prefix);
void toSaiMac(const std::string& mac, sai_mac_t out);
inline std::string oidStr(sai_object_id_t oid) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "oid:0x%llx", static_cast<unsigned long long>(oid));
    return buf;
}

}  // namespace sd::hw
