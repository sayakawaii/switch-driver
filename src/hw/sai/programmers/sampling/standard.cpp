#include "hw/sai/programmers/sampling/standard.h"

#include "hw/sai/convert.h"

namespace sd::hw {

using namespace sd::core;

Status StandardSamplingProgrammer::create(const Change& c) {
    if (auto* p = std::get_if<PortSample>(&c.obj)) return bind(*p);
    auto* api = ctx_.api.samplepacket;
    if (!api || !api->create_samplepacket || !api->remove_samplepacket)
        return Status::error(Code::Unimplemented, "missing SAI samplepacket API");
    auto rate = saiAttr(SAI_SAMPLEPACKET_ATTR_SAMPLE_RATE);
    rate.value.u32 = std::get<SamplePacket>(c.obj).rate;
    if (!rate.value.u32) return Status::error(Code::InvalidParam, "sample rate must be positive");
    // Default SLOW_PATH + EXCLUSIVE: reuse the profile for equal rates,
    // while keeping a separate sampling decision on every port.
    sai_object_id_t oid;
    auto st = fromSai(api->create_samplepacket(&oid, ctx_.switchId, 1, &rate), "create samplepacket " + c.key);
    if (st.isOk()) ctx_.setOid(c.type(), c.key, oid);
    return st;
}

Status StandardSamplingProgrammer::update(const Change& c) {
    if (auto* p = std::get_if<PortSample>(&c.obj)) return bind(*p);
    // A profile is keyed by rate. Editing it would also affect every other
    // port still using the old rate.
    return Status::error(Code::InvalidParam, "change the sample rate by rebinding the port");
}

Status StandardSamplingProgrammer::program(sai_object_id_t port, const Binding& old, const Binding& next) {
    auto set = [&](sai_attr_id_t id, sai_object_id_t oid, const char* what) {
        auto a = saiAttr(id);
        a.value.oid = oid;
        return fromSai(ctx_.api.port->set_port_attribute(port, &a), what);
    };
    const auto in = SAI_PORT_ATTR_INGRESS_SAMPLEPACKET_ENABLE;
    const auto out = SAI_PORT_ATTR_EGRESS_SAMPLEPACKET_ENABLE;
    if (old.ingress != next.ingress) {
        if (auto st = set(in, next.ingress, "set ingress sampling"); !st.isOk()) return st;
    }
    if (old.egress != next.egress) {
        auto st = set(out, next.egress, "set egress sampling");
        if (!st.isOk() && old.ingress != next.ingress) {
            auto rollback = set(in, old.ingress, "restore ingress sampling");
            if (!rollback.isOk()) return Status::error(Code::Internal, st.message + ", " + rollback.message);
        }
        return st;
    }
    return Status::ok();
}

Status StandardSamplingProgrammer::bind(const PortSample& p) {
    if (!ctx_.api.samplepacket || !ctx_.api.samplepacket->create_samplepacket ||
        !ctx_.api.samplepacket->remove_samplepacket)
        return Status::error(Code::Unimplemented, "missing SAI samplepacket API");
    if (!p.egress.empty() && !ctx_.caps.egressSampling)
        return Status::error(Code::Unimplemented, "egress sampling unavailable");
    sai_object_id_t port;
    if (auto st = ctx_.lookup(ObjectType::Port, p.port, port); !st.isOk()) return st;
    Binding next;
    auto lookup = [&](const std::string& key, sai_object_id_t& oid) {
        return key.empty() ? Status::ok() : ctx_.lookup(ObjectType::SamplePacket, key, oid);
    };
    if (auto st = lookup(p.ingress, next.ingress); !st.isOk()) return st;
    if (auto st = lookup(p.egress, next.egress); !st.isOk()) return st;

    bool enable = next.ingress || next.egress;
    if (enable && bindings_.empty()) {
        // CoPP owns sample_packet. Do not create a second trap or bypass
        // its policer. Only require genetlink when sampling is requested.
        sai_object_id_t trap;
        if (auto st = ctx_.lookup(ObjectType::Trap, "sample_packet", trap); !st.isOk()) return st;
        if (auto st = channel_.clear(); !st.isOk()) return st;
        if (auto st = channel_.channel(ctx_, trap, "psample", "packets"); !st.isOk()) {
            if (auto undo = channel_.clear(); !undo.isOk()) SD_ERR("%s", undo.message.c_str());
            return st;
        }
    }
    auto it = bindings_.find(p.port);
    auto st = program(port, it != bindings_.end() ? it->second : Binding{}, next);
    if (st.isOk()) {
        if (enable) bindings_[p.port] = next;
        else bindings_.erase(p.port);
    }
    if (bindings_.empty()) {
        if (auto undo = channel_.clear(); !undo.isOk()) {
            if (st.isOk()) return undo;
            SD_ERR("%s", undo.message.c_str());
        }
    }
    return st;
}

Status StandardSamplingProgrammer::remove(const Change& c) {
    if (auto* p = std::get_if<PortSample>(&c.obj)) return bind({p->port, "", ""});
    sai_object_id_t oid;
    if (auto st = ctx_.lookup(c.type(), c.key, oid); !st.isOk()) return st;
    auto st = fromSai(ctx_.api.samplepacket->remove_samplepacket(oid), "remove samplepacket " + c.key);
    if (st.isOk()) ctx_.eraseOid(c.type(), c.key);
    return st;
}

void StandardSamplingProgrammer::dump(std::ostream& os) const {
    for (const auto& [k, oid] : ctx_.oids(ObjectType::SamplePacket))
        os << "samplepacket " << k << " " << oidStr(oid) << "\n";
    for (const auto& [port, b] : bindings_)
        os << "port_sample " << port << " ingress=" << oidStr(b.ingress) << " egress=" << oidStr(b.egress) << "\n";
}

}  // namespace sd::hw
