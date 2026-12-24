# SPDX-License-Identifier: MPL-2.0
#
# Deneb native Digital Factory connector.

cmake_minimum_required(VERSION 3.12)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    message(FATAL_ERROR "Visual Studio/MSVC generators are not supported for deneb-dfsvc.")
endif()

project(deneb-dfsvc C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/../common/deneb_version.cmake)

if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    add_compile_options(-Os -ffunction-sections -fdata-sections)
    if(NOT WIN32)
        add_link_options(-Wl,--gc-sections)
    endif()
endif()

set(MBEDTLS_ROOT "" CACHE PATH "Path to static Mbed TLS 4.3 install")
set(MBEDTLS_SOURCE_DIR "" CACHE PATH "Build a private Mbed TLS source tree for the image")
set(ZMQ_STATIC_PATH "" CACHE PATH "Path to static libzmq.a")
set(ZMQ_INCLUDE_DIR "" CACHE PATH "Path to directory containing zmq.h")

# The owner has not named the release source or how its answer is trusted
# for public builds. Installed developer builds can opt in with --release-check.
option(DENEB_RELEASE_CHECK "Add the --check-release command" OFF)
option(DENEB_IMAGE_STORAGE "Read the Deneb image print profile" OFF)
set(PROFILE_SOURCES
    ../common/print/print_profile.c
    ../common/print/material_catalog.c
    ../common/print/print_state_rules.c)

add_executable(deneb-dfsvc
    src/main.c
    ../common/print/print_job_file.c
    ../common/print/printer_identity.c
    ${PROFILE_SOURCES}
    ../common/print/print_string.c
    ../common/lodepng/lodepng.c)
if(DENEB_IMAGE_STORAGE)
    target_sources(deneb-dfsvc PRIVATE
        ../common/print/sd_card.c ../common/print/background_action.c)
endif()

set_source_files_properties(
    ../common/lodepng/lodepng.c
    PROPERTIES
    COMPILE_DEFINITIONS "LODEPNG_NO_COMPILE_PNG;LODEPNG_NO_COMPILE_ENCODER;LODEPNG_NO_COMPILE_DISK;LODEPNG_NO_COMPILE_ERROR_TEXT"
)

target_compile_definitions(deneb-dfsvc PRIVATE
    $<$<BOOL:${DENEB_RELEASE_CHECK}>:DENEB_RELEASE_CHECK>
    $<$<BOOL:${DENEB_IMAGE_STORAGE}>:DENEB_IMAGE_STORAGE>
    DENEB_VERSION="${GIT_VERSION}")
target_include_directories(deneb-dfsvc PRIVATE
    src
    ../common/print
    ../common/lodepng)

if(ZMQ_INCLUDE_DIR)
    target_include_directories(deneb-dfsvc PRIVATE ${ZMQ_INCLUDE_DIR})
endif()
if(ZMQ_STATIC_PATH AND EXISTS "${ZMQ_STATIC_PATH}")
    target_link_libraries(deneb-dfsvc PRIVATE ${ZMQ_STATIC_PATH} stdc++)
else()
    find_library(ZMQ_LIB zmq)
    if(ZMQ_LIB)
        target_link_libraries(deneb-dfsvc PRIVATE ${ZMQ_LIB})
    else()
        message(FATAL_ERROR "libzmq not found. Set ZMQ_STATIC_PATH.")
    endif()
endif()

if(MBEDTLS_SOURCE_DIR)
    add_subdirectory("${MBEDTLS_SOURCE_DIR}" mbedtls EXCLUDE_FROM_ALL)
    target_link_libraries(deneb-dfsvc PRIVATE MbedTLS::mbedtls)
elseif(MBEDTLS_ROOT)
    target_include_directories(deneb-dfsvc PRIVATE "${MBEDTLS_ROOT}/include")
    target_link_libraries(deneb-dfsvc PRIVATE
        "${MBEDTLS_ROOT}/lib/libmbedtls.a"
        "${MBEDTLS_ROOT}/lib/libmbedx509.a"
        "${MBEDTLS_ROOT}/lib/libtfpsacrypto.a")
else()
    find_package(MbedTLS 4.1 CONFIG REQUIRED)
    target_link_libraries(deneb-dfsvc PRIVATE MbedTLS::mbedtls)
endif()

target_link_libraries(deneb-dfsvc PRIVATE m pthread)

install(TARGETS deneb-dfsvc DESTINATION /usr/bin)

if(NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    foreach(test IN ITEMS reconnect tls ingestion response)
        set(test_target deneb-df-${test}-tests)
        add_executable(${test_target} tests/test_${test}.c)
        target_include_directories(${test_target} PRIVATE
            $<TARGET_PROPERTY:deneb-dfsvc,INCLUDE_DIRECTORIES>)
        target_compile_definitions(${test_target} PRIVATE
            $<TARGET_PROPERTY:deneb-dfsvc,COMPILE_DEFINITIONS>)
        # Assert checks also drive fixture operations in Release builds.
        target_compile_options(${test_target} PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
        target_link_options(${test_target} PRIVATE -Wl,--gc-sections)
        target_link_libraries(${test_target} PRIVATE
            $<TARGET_PROPERTY:deneb-dfsvc,LINK_LIBRARIES>)
    endforeach()
    add_test(NAME deneb-df-reconnect-tests COMMAND deneb-df-reconnect-tests)
    # Exercise the actual message dispatcher after the loopback TLS upgrade.
    get_target_property(df_sources deneb-dfsvc SOURCES)
    list(REMOVE_ITEM df_sources src/main.c)
    target_sources(deneb-df-tls-tests PRIVATE ${df_sources})
    target_compile_definitions(deneb-df-tls-tests PRIVATE DENEB_RELEASE_CHECK
        DENEB_CLUSTER_UCI_CONFIG_DIR="config")
    # No test may rename the machine it runs on.
    target_link_options(deneb-df-tls-tests PRIVATE -Wl,--wrap=sethostname)
    add_test(NAME deneb-df-tls-tests COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tls.sh"
        $<TARGET_FILE:deneb-df-tls-tests>)
    set_tests_properties(deneb-df-tls-tests PROPERTIES TIMEOUT 15)
    add_test(NAME deneb-df-ingestion-tests COMMAND deneb-df-ingestion-tests)
    set_tests_properties(deneb-df-ingestion-tests PROPERTIES TIMEOUT 10)
    target_sources(deneb-df-response-tests PRIVATE ${PROFILE_SOURCES} ../common/print/print_job_file.c
        ../common/print/printer_identity.c)
    target_link_options(deneb-df-response-tests PRIVATE -Wl,--wrap=sethostname -Wl,--wrap=gethostname)
    target_compile_definitions(deneb-df-response-tests PRIVATE
        DENEB_DF_TRANSFER_FILE="transfer" DENEB_CLUSTER_UCI_CONFIG_DIR="config"
        DENEB_MATERIAL_CATALOG_DIR="profiles" DENEB_MATERIAL_CATALOG_NAME="profiles")
    add_test(NAME deneb-df-response-tests COMMAND deneb-df-response-tests)
    set_tests_properties(deneb-df-response-tests PROPERTIES TIMEOUT 10)
endif()
