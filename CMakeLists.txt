cmake_minimum_required(VERSION 3.16)
project(switch-driver CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-Wall -Wextra)

find_library(SWSSCOMMON swsscommon REQUIRED)
find_library(SAIVS saivs REQUIRED)
find_library(HIREDIS hiredis REQUIRED)
find_package(Threads REQUIRED)

set(SAI_INCLUDE_DIR /usr/include/sai CACHE PATH "SAI headers")

# Pure logic, no external dependencies.
add_library(sd_core
    src/common/status.cpp
    src/core/model.cpp
    src/core/delta.cpp
    src/core/intent.cpp
    src/core/FwdCore.cpp)
target_include_directories(sd_core PUBLIC src)

add_library(sd_hw_fake src/hw/fake/FakeHwSwitch.cpp)
target_link_libraries(sd_hw_fake PUBLIC sd_core)

add_library(sd_hw_sai src/hw/sai/SaiHwSwitch.cpp src/hw/sai/convert.cpp)
target_include_directories(sd_hw_sai PUBLIC ${SAI_INCLUDE_DIR})
target_link_libraries(sd_hw_sai PUBLIC sd_core ${SAIVS} ${SWSSCOMMON})

add_library(sd_sysdb src/sysdb/parse.cpp src/sysdb/Source.cpp src/sysdb/ResultWriter.cpp)
target_link_libraries(sd_sysdb PUBLIC sd_core ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

add_executable(switch-driver src/main.cpp)
target_link_libraries(switch-driver PRIVATE sd_sysdb sd_hw_fake sd_hw_sai)

add_executable(sd-appl-write tools/appl_write.cpp)
target_link_libraries(sd-appl-write PRIVATE ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

enable_testing()
find_package(GTest REQUIRED)

add_executable(sd_unit_tests tests/test_delta.cpp tests/test_core.cpp tests/test_parse.cpp tests/test_features.cpp)
target_link_libraries(sd_unit_tests PRIVATE sd_hw_fake sd_sysdb GTest::gtest_main)
add_test(NAME unit COMMAND sd_unit_tests)

add_executable(sd_sai_tests tests/test_sai.cpp)
target_link_libraries(sd_sai_tests PRIVATE sd_hw_sai GTest::gtest_main)
# libsaivs needs the SONiC database config and a running redis.
add_test(NAME sai COMMAND bash -c "${CMAKE_SOURCE_DIR}/tools/e2e/redis-up.sh && $<TARGET_FILE:sd_sai_tests>")
set_tests_properties(sai PROPERTIES TIMEOUT 60)
