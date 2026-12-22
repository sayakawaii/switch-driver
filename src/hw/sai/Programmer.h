#pragma once

#include <memory>
#include <ostream>
#include <string>
#include <vector>

#include "common/status.h"
#include "core/delta.h"
#include "hw/sai/SaiContext.h"

namespace sd::hw {

// Programs the object types of one feature through SAI. A feature has a
// "standard" implementation using public SAI only; a chip overrides it where it
// needs Extended SAI or behaves differently. The platform profile picks one
// implementation per feature.
class Programmer {
public:
    explicit Programmer(SaiContext& ctx) : ctx_(ctx) {}
    virtual ~Programmer() = default;

    virtual Status init() { return Status::ok(); }
    virtual Status create(const core::Change& c) = 0;
    virtual Status update(const core::Change& c) = 0;
    virtual Status remove(const core::Change& c) = 0;
    virtual void dump(std::ostream&) const {}

protected:
    SaiContext& ctx_;
};

struct FeatureInfo {
    std::string name;
    std::vector<core::ObjectType> types;
};

// Every feature and the object types its programmer handles.
const std::vector<FeatureInfo>& saiFeatures();

// nullptr when the feature or implementation is unknown.
std::unique_ptr<Programmer> makeProgrammer(const std::string& feature, const std::string& impl, SaiContext& ctx);

// Implemented in the private SDK tree. Return nullptr for standard fallback.
std::unique_ptr<Programmer> makeVendorProgrammer(const std::string& feature, const std::string& impl, SaiContext& ctx);

}  // namespace sd::hw
