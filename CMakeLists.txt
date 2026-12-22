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

option(SD_PORTABLE "Build core, Fake, exporters and offline tests without SONiC libraries" OFF)
find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)

set(SAI_INCLUDE_DIR /usr/include/sai CACHE PATH "SAI headers")
set(SD_VENDOR_SAI "" CACHE FILEPATH "Private SAI library, built against SAI_INCLUDE_DIR")
set(SD_VENDOR_ADAPTER "" CACHE FILEPATH "Optional private programmer factory source")
if(SD_VENDOR_SAI AND (SD_PORTABLE OR SD_BUNDLE))
    message(FATAL_ERROR "Vendor builds cannot use VS bundles or portable mode")
endif()
if(SD_VENDOR_ADAPTER AND NOT SD_VENDOR_SAI)
    message(FATAL_ERROR "A private adapter requires SD_VENDOR_SAI")
endif()
if(EXISTS "${SAI_INCLUDE_DIR}/sai.h")
    # Probe the actual header set: vendors may backport individual extensions.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES "${SAI_INCLUDE_DIR};${SAI_INCLUDE_DIR}/../experimental")
    unset(SD_TAM_FILTERS CACHE)
    check_cxx_source_compiles("#include <sai.h>
    int main(){return int(SAI_TAM_EVENT_ATTR_PACKET_DROP_TYPE) +
      int(SAI_TAM_EVENT_ATTR_IN_DROP_REASON) + int(SAI_TAM_EVENT_ATTR_BUFFER_DROP_REASON) +
      int(SAI_PACKET_DROP_TYPE_INGRESS) + int(SAI_PACKET_DROP_TYPE_BUFFER) +
      int(SAI_BUFFER_DROP_REASON_ANY);}" SD_TAM_FILTERS)
    unset(CMAKE_REQUIRED_INCLUDES)
    if(SD_TAM_FILTERS)
        add_compile_definitions(SD_TAM_FILTERS=1)
    else()
        message(STATUS "No standard TAM reason filters: refusing unfiltered hardware monitoring")
    endif()
endif()

# Pure logic, no external dependencies beyond header-only json.
add_library(sd_core
    src/common/status.cpp
    src/core/model.cpp
    src/core/delta.cpp
    src/core/intent.cpp
    src/core/FwdCore.cpp
    src/core/RouteAudit.cpp
    src/core/dump.cpp
    src/features/copp/copp.cpp
    src/features/qos/qos.cpp
    src/features/sampling/sampling.cpp
    src/features/dropmon/dropmon.cpp
    src/sysdb/telemetry.cpp
    src/hw/Platform.cpp)
target_include_directories(sd_core PUBLIC src)
target_link_libraries(sd_core PUBLIC nlohmann_json::nlohmann_json)
target_compile_definitions(sd_core PUBLIC SD_PLATFORM_DIR="${CMAKE_SOURCE_DIR}/platform")

add_library(sd_hw_fake src/hw/fake/FakeHwSwitch.cpp)
target_link_libraries(sd_hw_fake PUBLIC sd_core)

add_library(sd_exporters
    exporters/Collector.cpp
    exporters/Genl.cpp
    exporters/Packet.cpp
    exporters/netstream.cpp
    exporters/netstream_psample.cpp
    exporters/DropReport.cpp
    exporters/DropSource.cpp)
target_include_directories(sd_exporters PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(sd_exporters PUBLIC nlohmann_json::nlohmann_json)

add_executable(sd-exporter exporters/main.cpp)
target_link_libraries(sd-exporter PRIVATE sd_exporters sd_core Threads::Threads)
install(TARGETS sd-exporter RUNTIME DESTINATION bin)

enable_testing()
find_package(GTest REQUIRED)
add_executable(sd_unit_tests
    tests/test_delta.cpp
    tests/test_core.cpp
    tests/test_route_audit.cpp
    tests/test_features.cpp
    tests/test_platform.cpp
    tests/test_telemetry.cpp
    tests/netstream.cpp
    tests/drop_export.cpp)
target_link_libraries(sd_unit_tests PRIVATE sd_hw_fake sd_exporters GTest::gtest_main)
add_test(NAME unit COMMAND sd_unit_tests)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME telemetry_udp COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/telemetry_udp.py
                                  $<TARGET_FILE:sd-exporter>)
set_tests_properties(telemetry_udp PROPERTIES TIMEOUT 30)
add_test(NAME review COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/test_review.py)
add_test(NAME node_management COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/test_node.py)
set_tests_properties(review node_management PROPERTIES TIMEOUT 60)

if(SD_PORTABLE)
    # Use the real programmer code with stubbed SAI method tables when
    # headers are available. No vendor library or running switch required.
    if(EXISTS "${SAI_INCLUDE_DIR}/sai.h")
        add_executable(sd_telemetry_sai
            tests/test_sai_telemetry.cpp
            src/hw/sai/SaiContext.cpp
            src/hw/sai/programmers/sampling/standard.cpp
            src/hw/sai/programmers/dropmon/standard.cpp)
        target_include_directories(sd_telemetry_sai PRIVATE ${SAI_INCLUDE_DIR} ${SAI_INCLUDE_DIR}/../experimental)
        target_link_libraries(sd_telemetry_sai PRIVATE sd_core GTest::gtest_main)
        add_test(NAME telemetry_sai COMMAND sd_telemetry_sai)
    endif()
    return()
endif()

find_library(SWSSCOMMON swsscommon REQUIRED)
if(SD_VENDOR_SAI)
    if(NOT EXISTS "${SD_VENDOR_SAI}" OR NOT EXISTS "${SAI_INCLUDE_DIR}/saiversion.h")
        message(FATAL_ERROR "Supply the matching vendor library and headers")
    endif()
    set(SAIVS "${SD_VENDOR_SAI}")
    add_compile_definitions(SD_VENDOR_SAI=1)
else()
    find_library(SAIVS saivs REQUIRED)
endif()
find_library(HIREDIS hiredis REQUIRED)
target_compile_definitions(sd-exporter PRIVATE SD_WITH_SYSDB)
target_link_libraries(sd-exporter PRIVATE ${SWSSCOMMON} ${HIREDIS})

add_library(sd_hw_sai
    src/hw/sai/SaiHwSwitch.cpp
    src/hw/sai/SaiContext.cpp
    src/hw/sai/convert.cpp
    src/hw/sai/programmers/registry.cpp
    src/hw/sai/programmers/route/standard.cpp
    src/hw/sai/programmers/port_hostif/standard.cpp
    src/hw/sai/programmers/copp/standard.cpp
    src/hw/sai/programmers/sampling/standard.cpp
    src/hw/sai/programmers/dropmon/standard.cpp
    src/hw/sai/programmers/qos/standard.cpp
    src/hw/sai/programmers/qos/tomahawk.cpp)
target_include_directories(sd_hw_sai PUBLIC ${SAI_INCLUDE_DIR} ${SAI_INCLUDE_DIR}/../experimental)
if(SD_VENDOR_ADAPTER)
    target_sources(sd_hw_sai PRIVATE "${SD_VENDOR_ADAPTER}")
    target_compile_definitions(sd_hw_sai PRIVATE SD_VENDOR_ADAPTER=1)
endif()
target_link_libraries(sd_hw_sai PUBLIC sd_core ${SAIVS} ${SWSSCOMMON})

add_library(sd_sysdb src/sysdb/parse.cpp src/sysdb/Source.cpp src/sysdb/ResultWriter.cpp)
target_link_libraries(sd_sysdb PUBLIC sd_core ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

add_executable(switch-driver src/main.cpp)
target_link_libraries(switch-driver PRIVATE sd_sysdb sd_hw_fake sd_hw_sai)

add_executable(sd-appl-write tools/appl_write.cpp)
target_link_libraries(sd-appl-write PRIVATE ${SWSSCOMMON} ${HIREDIS} Threads::Threads)

install(TARGETS switch-driver sd-appl-write RUNTIME DESTINATION bin)
install(DIRECTORY platform/ DESTINATION share/switch-driver/platform)
install(DIRECTORY tools/compare/ DESTINATION share/switch-driver/compare)
install(PROGRAMS tools/route_status.py DESTINATION bin RENAME sd-route-status)

target_sources(sd_unit_tests PRIVATE tests/test_parse.cpp)
target_link_libraries(sd_unit_tests PRIVATE sd_sysdb)

# Never launch VS integration tests against a real hardware library.
if(SD_VENDOR_SAI)
    return()
endif()

add_executable(sd_sai_tests tests/test_sai.cpp tests/test_sai_telemetry.cpp)
target_link_libraries(sd_sai_tests PRIVATE sd_hw_sai GTest::gtest_main)
# Private Unix sockets keep tests off the host's SONiC databases.
add_test(NAME sai COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/telemetry_db.py
                          --sai-tests $<TARGET_FILE:sd_sai_tests>)
add_test(NAME telemetry_db COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/telemetry_db.py
                                   $<TARGET_FILE:switch-driver> $<TARGET_FILE:sd-exporter>)
set_tests_properties(sai telemetry_db PROPERTIES TIMEOUT 60)
add_test(NAME route_feedback_db COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/route_feedback_db.py
                                        $<TARGET_FILE:switch-driver> $<TARGET_FILE:sd-appl-write>)
set_tests_properties(route_feedback_db PROPERTIES TIMEOUT 120)
add_executable(sd_feedback_tests tests/test_feedback_batch.cpp)
target_link_libraries(sd_feedback_tests PRIVATE sd_sysdb sd_hw_fake GTest::gtest_main)
add_test(NAME feedback_batch COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/telemetry_db.py
                                    --isolated-tests $<TARGET_FILE:sd_feedback_tests>)
set_tests_properties(feedback_batch PROPERTIES TIMEOUT 60)
add_test(NAME restore COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/test_restore.py
                             $<TARGET_FILE:switch-driver> $<TARGET_FILE:sd-appl-write>)
set_tests_properties(restore PROPERTIES TIMEOUT 60)
