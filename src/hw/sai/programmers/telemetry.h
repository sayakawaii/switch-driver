#pragma once

#include <cstring>
#include <initializer_list>

#include "common/log.h"
#include "hw/sai/SaiContext.h"

namespace sd::hw {

// A hostif channel and a TAM session both own chains of private SAI objects.
// Unwind in reverse dependency order, keeping failed removals for retry.
class TelemetryObjects {
    using Create = sai_status_t (*)(sai_object_id_t*, sai_object_id_t, uint32_t, const sai_attribute_t*);
    using Remove = sai_status_t (*)(sai_object_id_t);
    struct Item {
        sai_object_id_t oid;
        Remove remove;
        const char* name;
    };
    std::vector<Item> objects_;

public:
    Status add(SaiContext& ctx, const char* name, Create create, Remove remove,
               std::initializer_list<sai_attribute_t> attrs, sai_object_id_t& oid) {
        if (!create || !remove) return Status::error(Code::Unimplemented, std::string("missing SAI API for ") + name);
        sai_object_id_t id;
        auto st = fromSai(create(&id, ctx.switchId, static_cast<uint32_t>(attrs.size()), attrs.begin()),
                          std::string("create ") + name);
        if (st.isOk()) {
            objects_.push_back({id, remove, name});
            oid = id;
        }
        return st;
    }

    Status clear() {
        while (!objects_.empty()) {
            const auto& obj = objects_.back();
            auto s = obj.remove(obj.oid);
            if (s != SAI_STATUS_SUCCESS && s != SAI_STATUS_ITEM_NOT_FOUND)
                return fromSai(s, std::string("remove ") + obj.name);
            objects_.pop_back();
        }
        return Status::ok();
    }

    // Match this trap only. The default wildcard rule for front-panel
    // host interfaces must keep receiving all other CoPP traffic.
    template <size_t N, size_t M>
    Status channel(SaiContext& ctx, sai_object_id_t trap, const char (&family)[N], const char (&group)[M]) {
        static_assert(N <= SAI_HOSTIF_NAME_SIZE && M <= SAI_HOSTIF_GENETLINK_MCGRP_NAME_SIZE);
        auto* api = ctx.api.hostif;
        if (!api) return Status::error(Code::Unimplemented, "missing SAI hostif");
        auto type = saiAttr(SAI_HOSTIF_ATTR_TYPE);
        auto name = saiAttr(SAI_HOSTIF_ATTR_NAME);
        auto mc = saiAttr(SAI_HOSTIF_ATTR_GENETLINK_MCGRP_NAME);
        type.value.s32 = SAI_HOSTIF_TYPE_GENETLINK;
        std::memcpy(name.value.chardata, family, N);
        std::memcpy(mc.value.chardata, group, M);
        auto host = saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_HOST_IF);
        auto st = add(ctx, "genetlink hostif", api->create_hostif, api->remove_hostif, {type, name, mc}, host.value.oid);
        if (!st.isOk()) return st;

        type = saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_TYPE);
        auto id = saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_TRAP_ID);
        auto channel = saiAttr(SAI_HOSTIF_TABLE_ENTRY_ATTR_CHANNEL_TYPE);
        type.value.s32 = SAI_HOSTIF_TABLE_ENTRY_TYPE_TRAP_ID;
        id.value.oid = trap;
        channel.value.s32 = SAI_HOSTIF_TABLE_ENTRY_CHANNEL_TYPE_GENETLINK;
        sai_object_id_t entry;
        return add(ctx, "genetlink trap entry", api->create_hostif_table_entry, api->remove_hostif_table_entry,
                   {type, id, channel, host}, entry);
    }
};

}  // namespace sd::hw
