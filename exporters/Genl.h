#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>

namespace sd::exporters {

using Bytes = std::span<const uint8_t>;
using Attrs = std::map<uint16_t, Bytes>;

bool parseAttrs(Bytes payload, Attrs& out);
std::string attrString(Bytes bytes);

// Linux generic netlink attributes are in native byte order. A value may
// be unaligned, and absent attributes are represented by empty spans.
template <typename T>
T scalar(Bytes bytes) {
    T result{};
    if (bytes.size() == sizeof(T)) std::memcpy(&result, bytes.data(), sizeof(T));
    return result;
}

// Read-only subscription to a named generic netlink multicast group.
class Genl {
public:
    Genl(const std::string& family, const std::string& group);
    ~Genl();
    Genl(const Genl&) = delete;
    Genl& operator=(const Genl&) = delete;

    // Attribute views are valid until the next receive().
    bool receive(uint8_t command, int timeoutMs, Attrs& attrs);

private:
    Genl();
    int fd_;
    uint16_t familyId_;
    std::array<uint8_t, 65536> buffer_;
};

}  // namespace sd::exporters
