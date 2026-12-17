#include "exporters/DropSource.h"
#include "exporters/SampleSource.h"

namespace sd::exporters {

namespace {

class ClosedSampleSource : public SampleSource {
public:
    bool next(SampledPacket&, int) override { return false; }
};

class ClosedDropSource : public DropSource {
public:
    bool next(DropRecord&, int) override { return false; }
};

// Counts input so callers can be tested; produces no datagrams yet.
template <typename Base, typename Item>
class NullEncoder : public Base {
public:
    void add(const Item&) override { ++count_; }
    std::vector<std::vector<uint8_t>> flush() override {
        count_ = 0;
        return {};
    }

private:
    size_t count_ = 0;
};

}  // namespace

std::unique_ptr<SampleSource> makePsampleSource(const std::string&) { return std::make_unique<ClosedSampleSource>(); }

std::unique_ptr<SampleEncoder> makeNetStreamV9Encoder(uint32_t) {
    return std::make_unique<NullEncoder<SampleEncoder, SampledPacket>>();
}

std::unique_ptr<DropSource> makeMirrorOnDropSource(const std::string&) { return std::make_unique<ClosedDropSource>(); }

std::unique_ptr<DropEncoder> makeDropReportEncoder() { return std::make_unique<NullEncoder<DropEncoder, DropRecord>>(); }

}  // namespace sd::exporters
