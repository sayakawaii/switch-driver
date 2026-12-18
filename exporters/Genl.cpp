#include "exporters/Genl.h"

#include <linux/genetlink.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>
#include <system_error>

#include "src/common/log.h"

namespace sd::exporters {

bool parseAttrs(Bytes payload, Attrs& out) {
    Attrs attrs;
    while (!payload.empty()) {
        if (payload.size() < NLA_HDRLEN) return false;
        auto a = scalar<nlattr>(payload.first(NLA_HDRLEN));
        size_t step = NLA_ALIGN(a.nla_len);
        if (a.nla_len < NLA_HDRLEN || step > payload.size()) return false;
        attrs[a.nla_type & NLA_TYPE_MASK] = payload.subspan(NLA_HDRLEN, a.nla_len - NLA_HDRLEN);
        payload = payload.subspan(step);
    }
    out.swap(attrs);
    return true;
}

std::string attrString(Bytes bytes) {
    if (bytes.empty() || bytes.back() != 0) return {};
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size() - 1);
}

Genl::Genl() : fd_(socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC)), familyId_(GENL_ID_CTRL) {
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "generic netlink socket");
}

Genl::~Genl() { close(fd_); }

Genl::Genl(const std::string& family, const std::string& group) : Genl() {
    // The Linux controller resolves dynamic family and multicast group IDs.
    struct {
        nlmsghdr header;
        genlmsghdr ctrl;
        nlattr name;
        char value[GENL_NAMSIZ];
    } request{};
    if (family.empty() || family.size() >= GENL_NAMSIZ) throw std::invalid_argument("invalid family name");
    request.ctrl.cmd = CTRL_CMD_GETFAMILY;
    request.ctrl.version = 1;
    request.name.nla_type = CTRL_ATTR_FAMILY_NAME;
    request.name.nla_len = NLA_HDRLEN + family.size() + 1;
    std::memcpy(request.value, family.c_str(), family.size() + 1);
    request.header.nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN + NLA_ALIGN(request.name.nla_len);
    request.header.nlmsg_type = GENL_ID_CTRL;
    request.header.nlmsg_flags = NLM_F_REQUEST;
    request.header.nlmsg_seq = 1;
    sockaddr_nl kernel{};
    kernel.nl_family = AF_NETLINK;
    if (sendto(fd_, &request, request.header.nlmsg_len, 0,
               reinterpret_cast<sockaddr*>(&kernel), sizeof(kernel)) < 0)
        throw std::system_error(errno, std::generic_category(), "resolve family " + family);

    Attrs response, groups;
    try {
        if (!receive(CTRL_CMD_NEWFAMILY, 2000, response))
            throw std::runtime_error("no controller reply for netlink family " + family);
    } catch (const std::system_error& error) {
        throw std::system_error(error.code(), "resolve netlink family " + family);
    }
    familyId_ = scalar<uint16_t>(response[CTRL_ATTR_FAMILY_ID]);
    if (!familyId_ || !parseAttrs(response[CTRL_ATTR_MCAST_GROUPS], groups))
        throw std::runtime_error("invalid controller reply for netlink family " + family);
    for (const auto& [_, entry] : groups) {
        Attrs info;
        if (!parseAttrs(entry, info) || attrString(info[CTRL_ATTR_MCAST_GRP_NAME]) != group) continue;
        auto id = scalar<uint32_t>(info[CTRL_ATTR_MCAST_GRP_ID]);
        if (setsockopt(fd_, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &id, sizeof(id)) < 0)
            throw std::system_error(errno, std::generic_category(), "subscribe to " + family + "/" + group);
        return;
    }
    throw std::runtime_error("cannot resolve netlink group " + family + "/" + group);
}

bool Genl::receive(uint8_t command, int timeoutMs, Attrs& attrs) {
    pollfd pfd{fd_, POLLIN, 0};
    auto rc = poll(&pfd, 1, timeoutMs);
    if (rc == 0 || (rc < 0 && errno == EINTR)) return false;
    if (rc < 0) throw std::system_error(errno, std::generic_category(), "netlink poll");

    // The control reply and both packet notification families use one
    // message per datagram. Only accept events from the kernel (portid 0).
    sockaddr_nl from{};
    socklen_t len = sizeof(from);
    auto size = recvfrom(fd_, buffer_.data(), buffer_.size(), MSG_TRUNC | MSG_DONTWAIT,
                         reinterpret_cast<sockaddr*>(&from), &len);
    if (size < 0) {
        if (errno == EAGAIN || errno == EINTR) return false;
        if (errno == ENOBUFS) {
            SD_WARN("netlink receive buffer overrun, telemetry events lost");
            return false;
        }
        throw std::system_error(errno, std::generic_category(), "netlink receive");
    }
    if (from.nl_pid != 0 || size < int(NLMSG_HDRLEN + GENL_HDRLEN) || size_t(size) > buffer_.size()) return false;
    Bytes msg(buffer_.data(), size);
    auto h = scalar<nlmsghdr>(msg.first(NLMSG_HDRLEN));
    if (h.nlmsg_len != msg.size()) return false;
    msg = msg.subspan(NLMSG_HDRLEN);
    if (h.nlmsg_type == NLMSG_ERROR) {
        int err = scalar<int>(msg.first(sizeof(int)));
        if (err) throw std::system_error(-err, std::generic_category(), "netlink request");
        return false;
    }
    if (h.nlmsg_type != familyId_ || msg[0] != command) return false;
    return parseAttrs(msg.subspan(GENL_HDRLEN), attrs);
}

}  // namespace sd::exporters
