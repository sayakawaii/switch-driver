#include <gtest/gtest.h>

#include "features/copp/copp.h"
#include "features/dropmon/dropmon.h"
#include "features/qos/qos.h"
#include "features/sampling/sampling.h"

using namespace sd::features;

TEST(Features, InterfaceHeadersCompile) {
    copp::Intent c;
    qos::Intent q;
    sampling::Intent s;
    dropmon::Intent d;
    EXPECT_TRUE(c.groups.empty() && q.queues.empty() && s.ports.empty() && !d.enabled);
}
