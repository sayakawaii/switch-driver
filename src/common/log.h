#pragma once

#include <cstdio>

#define SD_LOG(level, fmt, ...) std::fprintf(stderr, "[" level "] " fmt "\n", ##__VA_ARGS__)
#define SD_INFO(fmt, ...) SD_LOG("INFO", fmt, ##__VA_ARGS__)
#define SD_WARN(fmt, ...) SD_LOG("WARN", fmt, ##__VA_ARGS__)
#define SD_ERR(fmt, ...) SD_LOG("ERR ", fmt, ##__VA_ARGS__)
