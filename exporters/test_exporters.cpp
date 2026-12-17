#include <gtest/gtest.h>

#include "exporters/DropSource.h"
#include "exporters/SampleSource.h"

using namespace sd::exporters;

TEST(Exporters, StubSourcesDeliverNothing) {
    SampledPacket p;
    EXPECT_FALSE(makePsampleSource("packets")->next(p, 0));
    DropRecord d;
    EXPECT_FALSE(makeMirrorOnDropSource("mod0")->next(d, 0));
}

TEST(Exporters, StubEncodersProduceNoDatagrams) {
    auto e = makeNetStreamV9Encoder(1);
    e->add(SampledPacket{"Ethernet0", "", 4096, 1500, {}});
    EXPECT_TRUE(e->flush().empty());
    auto d = makeDropReportEncoder();
    d->add(DropRecord{"Ethernet0", "buffer_full", 3, {}});
    EXPECT_TRUE(d->flush().empty());
}
