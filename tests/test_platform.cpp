#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>

#include "hw/Platform.h"

using namespace sd::hw;

namespace {

Platform load(const std::string& name) {
    Platform p;
    auto path = findPlatform(name, {SD_PLATFORM_DIR});
    EXPECT_FALSE(path.empty()) << name;
    auto st = loadPlatform(path, p);
    EXPECT_TRUE(st.isOk()) << st.message;
    return p;
}

}  // namespace

TEST(Platform, VsUsesStandardProgrammersAndLibsaivs) {
    auto p = load("vs");
    EXPECT_EQ(p.caps.chip, "vs");
    EXPECT_EQ(p.caps.dropMonitor, DropMonitorMethod::None);
    EXPECT_EQ(p.saiProfile.at("SAI_VS_SWITCH_TYPE"), "SAI_VS_SWITCH_TYPE_BCM56850");
    for (const auto& [feature, impl] : p.programmers) EXPECT_EQ(impl, "standard") << feature;
}

TEST(Platform, TomahawkProfilesOverrideOnlyChipSpecificFeatures) {
    for (const std::string name : {"th5", "th6"}) {
        auto p = load(name);
        EXPECT_EQ(p.caps.ecnMark, EcnMark::Fast) << name;
        EXPECT_TRUE(p.caps.egressSampling) << name;
        EXPECT_EQ(p.caps.dropMonitor, DropMonitorMethod::Mod) << name;
        EXPECT_EQ(p.programmers.at("route"), "standard") << name;
        EXPECT_EQ(p.programmers.at("copp"), "standard") << name;
        EXPECT_EQ(p.programmers.at("qos"), name) << name;
        EXPECT_EQ(p.programmers.at("dropmon"), name) << name;
    }
    EXPECT_GT(load("th6").caps.bufferBytes, load("th5").caps.bufferBytes);
}

TEST(Platform, RejectsBadValues) {
    Platform p;
    EXPECT_FALSE(parsePlatform("{", p).isOk());
    EXPECT_FALSE(parsePlatform(R"({"name":"x","capabilities":{"drop_monitor":"magic"}})", p).isOk());
    EXPECT_TRUE(parsePlatform(R"({"name":"x"})", p).isOk());
    EXPECT_EQ(p.caps.chip, "x");
}

TEST(Platform, PathsAndSaiProfileFiles) {
    EXPECT_EQ(findPlatform("/tmp/custom.json", {}), "/tmp/custom.json");
    EXPECT_EQ(findPlatform("nope", {SD_PLATFORM_DIR}), "");

    const char* path = "/tmp/sd-test-sai.profile";
    {
        std::ofstream out(path);
        out << "# comment\nSAI_VS_SWITCH_TYPE=SAI_VS_SWITCH_TYPE_BCM56850\r\nSAI_VS_HOSTIF_USE_TAP_DEVICE=true\n";
    }
    std::map<std::string, std::string> profile;
    ASSERT_TRUE(loadSaiProfile(path, profile).isOk());
    EXPECT_EQ(profile.size(), 2u);
    EXPECT_EQ(profile.at("SAI_VS_HOSTIF_USE_TAP_DEVICE"), "true");
    std::remove(path);
}
