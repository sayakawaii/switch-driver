#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sd::exporters {

// An exporter owns its socket. Failure to bind to the specified management
// interface is fatal: never fall back to a data-plane route.
class Collector {
public:
    Collector(const std::string& address, uint16_t port, const std::string& interface);
    ~Collector();
    Collector(const Collector&) = delete;
    Collector& operator=(const Collector&) = delete;
    bool send(const std::vector<uint8_t>& datagram) const;

private:
    int fd_ = -1;
};

}  // namespace sd::exporters
