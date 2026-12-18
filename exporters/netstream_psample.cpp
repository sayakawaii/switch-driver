#include "exporters/netstream_psample.h"

#include <linux/psample.h>
#include <net/if.h>

#include <charconv>
#include <stdexcept>
#include <utility>

namespace sd::exporters {

namespace {

std::string ifName(uint32_t id) {
    char name[IF_NAMESIZE];
    return id && if_indextoname(id, name) ? name : "";
}

class Psample final : public SampleSource {
public:
    explicit Psample(std::optional<uint32_t> group) : group_(group) {}

    bool next(SampledPacket& out, int timeoutMs) override {
        Attrs attrs;
        return channel_.receive(PSAMPLE_CMD_SAMPLE, timeoutMs, attrs) &&
               decodePsample(std::move(attrs), group_, out);
    }

private:
    std::optional<uint32_t> group_;
    Genl channel_{PSAMPLE_GENL_NAME, PSAMPLE_NL_MCGRP_SAMPLE_NAME};
};

}  // namespace

bool decodePsample(Attrs attrs, std::optional<uint32_t> filter, SampledPacket& out) {
    if (attrs[PSAMPLE_ATTR_SAMPLE_GROUP].size() != sizeof(uint32_t)) return false;
    auto group = scalar<uint32_t>(attrs[PSAMPLE_ATTR_SAMPLE_GROUP]);
    if (filter && group != *filter) return false;
    auto frame = attrs[PSAMPLE_ATTR_DATA];
    auto rate = scalar<uint32_t>(attrs[PSAMPLE_ATTR_SAMPLE_RATE]);
    auto length = scalar<uint32_t>(attrs[PSAMPLE_ATTR_ORIGSIZE]);
    if (frame.empty() || !rate || length < frame.size()) return false;

    // Newer kernels can supply a scaled probability instead of a 1:N
    // interval. This flag is absent from the Debian 12 and Ubuntu 22.04 UAPI.
    constexpr uint16_t probabilityFlag = 16;  // PSAMPLE_ATTR_SAMPLE_PROBABILITY
    if (attrs.contains(probabilityFlag))
        rate = (uint64_t(UINT32_MAX) + rate / 2) / rate;

    auto iif = scalar<uint16_t>(attrs[PSAMPLE_ATTR_IIFINDEX]);
    auto oif = scalar<uint16_t>(attrs[PSAMPLE_ATTR_OIFINDEX]);
    // SONiC's sFlow HLD assigns group 1 to ingress and 2 to egress. Both
    // indices can be present even for ingress samples. For other groups
    // accept only an unambiguous direction.
    if (group != 1 && group != 2 && bool(iif) == bool(oif)) return false;
    bool egress = group == 2 || (group != 1 && oif);
    if (egress ? !oif : !iif) return false;
    out = {ifName(iif), ifName(oif), rate, length, {frame.begin(), frame.end()}, egress, iif, oif};
    return true;
}

std::unique_ptr<SampleSource> makePsampleSource(const std::string& group) {
    std::optional<uint32_t> filter;
    if (group != PSAMPLE_NL_MCGRP_SAMPLE_NAME) {
        uint32_t number;
        auto end = group.data() + group.size();
        auto [ptr, err] = std::from_chars(group.data(), end, number);
        if (ptr != end || err != std::errc{}) throw std::invalid_argument("invalid psample group: " + group);
        filter = number;
    }
    return std::make_unique<Psample>(filter);
}

}  // namespace sd::exporters
