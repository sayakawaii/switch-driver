#include "hw/sai/convert.h"

#include <cstdio>
#include <cstring>

#include <swss/ipaddress.h>
#include <swss/ipprefix.h>
#include <swss/macaddress.h>

namespace sd::hw {

namespace {

sai_ip_address_t fromSwss(const swss::IpAddress& ip) {
    sai_ip_address_t out{};
    swss::ip_addr_t raw = ip.getIp();
    if (raw.family == AF_INET) {
        out.addr_family = SAI_IP_ADDR_FAMILY_IPV4;
        out.addr.ip4 = raw.ip_addr.ipv4_addr;
    } else {
        out.addr_family = SAI_IP_ADDR_FAMILY_IPV6;
        std::memcpy(out.addr.ip6, raw.ip_addr.ipv6_addr, sizeof(out.addr.ip6));
    }
    return out;
}

}  // namespace

sai_ip_address_t toSaiIp(const std::string& ip) { return fromSwss(swss::IpAddress(ip)); }

sai_ip_prefix_t toSaiPrefix(const std::string& prefix) {
    swss::IpPrefix p(prefix);
    sai_ip_address_t addr = fromSwss(p.getIp());
    sai_ip_address_t mask = fromSwss(p.getMask());
    sai_ip_prefix_t out{};
    out.addr_family = addr.addr_family;
    if (addr.addr_family == SAI_IP_ADDR_FAMILY_IPV4) {
        out.addr.ip4 = addr.addr.ip4;
        out.mask.ip4 = mask.addr.ip4;
    } else {
        std::memcpy(out.addr.ip6, addr.addr.ip6, sizeof(out.addr.ip6));
        std::memcpy(out.mask.ip6, mask.addr.ip6, sizeof(out.mask.ip6));
    }
    return out;
}

void toSaiMac(const std::string& mac, sai_mac_t out) {
    swss::MacAddress m(mac);
    std::memcpy(out, m.getMac(), sizeof(sai_mac_t));
}

std::string oidStr(sai_object_id_t oid) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "oid:0x%llx", static_cast<unsigned long long>(oid));
    return buf;
}

}  // namespace sd::hw
