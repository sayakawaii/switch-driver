#pragma once

#include <map>
#include <string>
#include <vector>

#include "common/status.h"
#include "hw/Capabilities.h"

namespace sd::hw {

// A platform profile (platform/<name>.json): chip capabilities, the SAI
// profile keys passed to sai_api_initialize, and which programmer
// implementation each feature uses. Changing chips means a new profile and,
// where the standard SAI path is not enough, chip-specific programmers.
struct Platform {
    std::string name;
    Capabilities caps;
    std::map<std::string, std::string> saiProfile;
    std::map<std::string, std::string> programmers;  // feature -> implementation
};

Status parsePlatform(const std::string& json, Platform& out);
Status loadPlatform(const std::string& path, Platform& out);

// "vs" -> <dir>/vs.json for the first directory that has it; anything with a
// '/' or ending in .json is used as a path.
std::string findPlatform(const std::string& nameOrPath, const std::vector<std::string>& dirs);

// Reads a sai.profile style file: KEY=VALUE per line, '#' comments.
Status loadSaiProfile(const std::string& path, std::map<std::string, std::string>& out);

}  // namespace sd::hw
