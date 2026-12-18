#include "exporters/Collector.h"

#include <arpa/inet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>
#include <system_error>

namespace sd::exporters {

Collector::Collector(const std::string& address, uint16_t port, const std::string& interface) {
    if (!port || interface.empty() || interface.size() >= IFNAMSIZ ||
        interface.find('\0') != std::string::npos || address.find('\0') != std::string::npos)
        throw std::invalid_argument("bad collector address, port or interface");
    const auto index = if_nametoindex(interface.c_str());
    if (!index) throw std::invalid_argument("unknown interface " + interface);

    sockaddr_in v4{};
    sockaddr_in6 v6{};
    const sockaddr* dest;
    socklen_t size;
    if (inet_pton(AF_INET, address.c_str(), &v4.sin_addr) == 1 && v4.sin_addr.s_addr != INADDR_ANY) {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(port);
        dest = reinterpret_cast<const sockaddr*>(&v4);
        size = sizeof(v4);
    } else if (inet_pton(AF_INET6, address.c_str(), &v6.sin6_addr) == 1 &&
               !IN6_IS_ADDR_UNSPECIFIED(&v6.sin6_addr) && !IN6_IS_ADDR_V4MAPPED(&v6.sin6_addr)) {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(port);
        if (IN6_IS_ADDR_LINKLOCAL(&v6.sin6_addr)) v6.sin6_scope_id = index;
        dest = reinterpret_cast<const sockaddr*>(&v6);
        size = sizeof(v6);
    } else {
        throw std::invalid_argument("collector must be an IPv4 or IPv6 host address");
    }
    fd_ = socket(dest->sa_family, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "socket");
    if (setsockopt(fd_, SOL_SOCKET, SO_BINDTODEVICE, interface.c_str(), interface.size() + 1) < 0 ||
        connect(fd_, dest, size) < 0) {
        const int error = errno;
        close(fd_);
        throw std::system_error(error, std::generic_category(), "collector via " + interface);
    }
}

Collector::~Collector() { close(fd_); }

bool Collector::send(const std::vector<uint8_t>& datagram) const {
    return ::send(fd_, datagram.data(), datagram.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(datagram.size());
}

}  // namespace sd::exporters
