cmake_minimum_required(VERSION 3.16)
project(switch-driver CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-Wall -Wextra)

# Bundle build: binaries look for their own copies of libswsscommon/libsaivs in
# ../lib first. DT_RPATH (not RUNPATH) so it also applies to the libraries'
# own dependencies, ahead of the copies installed on a SONiC node.
option(SD_BUNDLE "Build for /opt/switch-driver with \$ORIGIN/../lib rpath" OFF)
if(SD_BUNDLE)
    set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
    set(CMAKE_INSTALL_RPATH "\$ORIGIN/../lib")
    set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
    add_link_options(-Wl,--disable-new-dtags)
endif()

find_library(SWSSCOMMON swsscommon REQUIRED)
find_library(SAIVS saivs REQUIRED)
find_library(HIREDIS hiredis REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)

set(SAI_INCLUDE_DIR /usr/include/sai CACHE PATH "SAI headers")

# Pure logic, no external dependencies beyond header-only json.
add_library(sd_core
    src/common/status.cpp
    src/core/model.cpp
    src/core/delta.cpp
    src/core/intent.cpp
    src/core/FwdCore.cpp
    src/core/dump.cpp
    src/features/copp/copp.cpp
    src/features/qos/qos.cpp
    src/features/sampling/sampling.cpp
    src/features/dropmon/dropmon.cpp
    src/hw/Platform.cpp)
target_include_directories(sd_core PUBLIC src)
target_link_libraries(sd_core PUBLIC nlohmann_json::nlohmann_json)
target_compile_definitions(sd_core PUBLIC SD_PLATFORM_DIR="${CMAKE_SOURCE_DIR}/platform")

add_library(sd_hw_fake src/hw/fake/FakeHwSwitch.cpp)
target_link_libraries(sd_hw_fake PUBLIC sd_core)

add_library(sd_hw_sai
    src/hw/sai/SaiHwSwitch.cpp
    src/hw/sai/SaiContext.cpp
    src/hw/sai/convert.cpp
    src/hw/sai/programmers/registry.cpp
    src/hw/sai/programmers/route/standard.cpp
    src/hw/sai/programmers/port_hostif/standard.cpp
    src/hw/sai/programmers/copp/standard.cpp
    src/hw/sai/programmers/qos/standard.cpp
    src/hw/sai/programmers/qos/tomahawk.cpp)
target_include_directories(sd_hw_sai PUBLIC ${SAI_INCLUDE_DIR})
target_link_libraries(sd_hw_sai PUBLIC sd_core ${SAIVS} ${SWSSCOMMON})

add_library(sd_sysdb src/sysdb/parse.cpp src/sysdb/Source.cpp src/sysdb/ResultWriter.cpp)
target_link_libraries(sd_sysdb PUBLIC sd_core ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

add_library(sd_exporters exporters/stubs.cpp)
target_include_directories(sd_exporters PUBLIC ${CMAKE_SOURCE_DIR})

add_executable(switch-driver src/main.cpp)
target_link_libraries(switch-driver PRIVATE sd_sysdb sd_hw_fake sd_hw_sai)

add_executable(sd-appl-write tools/appl_write.cpp)
target_link_libraries(sd-appl-write PRIVATE ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

install(TARGETS switch-driver sd-appl-write RUNTIME DESTINATION bin)
install(DIRECTORY platform/ DESTINATION share/switch-driver/platform)
install(DIRECTORY tools/compare/ DESTINATION share/switch-driver/compare)

enable_testing()
find_package(GTest REQUIRED)

add_executable(sd_unit_tests
    tests/test_delta.cpp
    tests/test_core.cpp
    tests/test_parse.cpp
    tests/test_features.cpp
    tests/test_platform.cpp
    exporters/test_exporters.cpp)
target_link_libraries(sd_unit_tests PRIVATE sd_hw_fake sd_sysdb sd_exporters GTest::gtest_main)
add_test(NAME unit COMMAND sd_unit_tests)

add_executable(sd_sai_tests tests/test_sai.cpp)
target_link_libraries(sd_sai_tests PRIVATE sd_hw_sai GTest::gtest_main)
# libsaivs needs the SONiC database config and a running redis.
add_test(NAME sai COMMAND bash -c "${CMAKE_SOURCE_DIR}/tools/e2e/redis-up.sh && $<TARGET_FILE:sd_sai_tests>")
set_tests_properties(sai PROPERTIES TIMEOUT 60)
