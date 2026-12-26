# SPDX-License-Identifier: MPL-2.0
#
# Deneb API Server - CMake Build System
# Implements UltiMaker REST API v1 for Cura LAN compatibility.

cmake_minimum_required(VERSION 3.12)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    message(FATAL_ERROR
        "Visual Studio/MSVC generators are not supported for deneb-api. "
        "Use WSL/Linux with gcc or the MIPS musl toolchain instead."
    )
endif()

project(deneb-api C)

if(MSVC)
    message(FATAL_ERROR
        "MSVC/Visual Studio builds are not supported for deneb-api. "
        "Use WSL/Linux with gcc or the MIPS musl toolchain instead. "
        "For a host verification build from Windows, run through WSL, e.g. "
        "convert the repository path with wslpath, then run "
        "cmake -S web -B /tmp/deneb-web-build -DBUILD_HOST_STUB=ON && cmake --build /tmp/deneb-web-build"
    )
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Version
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/deneb_version.cmake)
add_definitions(-DDENEB_VERSION="${GIT_VERSION}")

# Optimization
if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    add_compile_options(-Os -ffunction-sections -fdata-sections)
    if(NOT WIN32)
        add_link_options(-Wl,--gc-sections)
    endif()
elseif(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2 -ffunction-sections -fdata-sections)
    if(NOT WIN32)
        add_link_options(-Wl,--gc-sections)
    endif()
endif()

set(DENEB_API_SOURCES
    src/main.c
    src/api_multipart.c
    src/api_http.c
    src/api_printer.c
    src/api_validate.c
    src/api_print_job.c
    src/upload_spool.c
    src/api_system.c
    src/api_materials.c
    src/api_cluster.c
    src/api_auth.c
    src/api_deneb.c
    src/backend_zmq.c
    src/df_bridge.c
    src/json_writer.c
    src/md5.c
    ../common/print/buildplate_level.c
    ../common/print/command_format.c
    ../common/print/diagnostics_export.c
    ../common/print/diagnostics_log_extract.c
    ../common/print/frame_light.c
    ../common/print/gcode_command.c
    ../common/print/json_field.c
    ../common/print/json_file.c
    ../common/print/json_string.c
    ../common/print/manual_motion.c
    ../common/print/material_catalog.c
    ../common/print/material_workflow.c
    ../common/print/printer_identity.c
    ../common/print/print_backend_route.c
    ../common/print/pending_job_dispatch.c
    ../common/print/pending_job_file.c
    ../common/print/sha256.c
    ../common/print/print_action_rules.c
    ../common/print/print_history.c
    ../common/print/print_record.c
    ../common/print/record_file.c
    ../common/print/update_notice.c
    ../common/print/print_action_dispatch.c
    ../common/print/print_job_file.c
    ../common/print/print_job_review.c
    ../common/print/print_job_summary.c
    ../common/print/print_profile.c
    ../common/print/print_state_rules.c
    ../common/print/print_string.c
    ../common/print/print_timing_rules.c
    ../common/print/printer_status_response.c
    ../common/print/settings_store.c
    ../common/print/status_payload.c
    ../common/print/status_state.c
    ../common/print/system_language.c
    ../common/print/web_pairing.c
    ../common/lodepng/lodepng.c
    ../printsvc/src/pending_job.c
    ../printsvc/src/pending_job_registration.c
    ../printsvc/src/print_control.c
)

set_source_files_properties(
    ../common/lodepng/lodepng.c
    PROPERTIES
    COMPILE_DEFINITIONS "LODEPNG_NO_COMPILE_PNG;LODEPNG_NO_COMPILE_ENCODER;LODEPNG_NO_COMPILE_DISK;LODEPNG_NO_COMPILE_ERROR_TEXT"
)

set(DENEB_API_INCLUDE_DIRS
    src
    ../common/print
    ../printsvc/src
    ../common/lodepng
)
add_executable(deneb-api ${DENEB_API_SOURCES})
target_include_directories(deneb-api PRIVATE ${DENEB_API_INCLUDE_DIRS})

option(DENEB_IMAGE_STORAGE "Require accepted microSD storage in the Deneb image" OFF)
if(DENEB_IMAGE_STORAGE)
    target_sources(deneb-api PRIVATE src/history_queue.c ../common/print/sd_card.c ../common/print/background_action.c)
    target_compile_definitions(deneb-api PRIVATE DENEB_IMAGE_STORAGE)
endif()


option(DENEB_RAM_PREVIEW "Read-only dashboard on the interactive RAM image" OFF)
option(DENEB_IMAGE_ADMIN "Installed image administration over the image HTTPS proxy" OFF)
option(DENEB_SD_EXT4 "Experimental microSD executor for isolated Linux images" OFF)
if(DENEB_SD_EXT4)
    if(NOT CMAKE_CROSSCOMPILING OR NOT DENEB_IMAGE_ADMIN OR DENEB_RAM_PREVIEW)
        message(FATAL_ERROR "The microSD executor requires a full cross-built administration image")
    endif()
    target_compile_definitions(deneb-api PRIVATE DENEB_SD_EXT4)
endif()
# The owner has not named the release source or how its answer is trusted
# for public builds. Installed developer builds can opt in with --release-check.
option(DENEB_RELEASE_CHECK "Check for update route for the Web UI" OFF)
if(DENEB_RAM_PREVIEW)
    if(NOT DENEB_IMAGE_ADMIN)
        message(FATAL_ERROR "RAM dashboard requires the interactive profile")
    endif()
    target_compile_definitions(deneb-api PRIVATE DENEB_RAM_PREVIEW)
endif()
if(DENEB_RELEASE_CHECK)
    if(NOT DENEB_IMAGE_ADMIN OR DENEB_RAM_PREVIEW)
        message(FATAL_ERROR "The release check requires installed image administration")
    endif()
    target_sources(deneb-api PRIVATE ../common/print/release_check.c)
    target_compile_definitions(deneb-api PRIVATE DENEB_RELEASE_CHECK)
    if(NOT CMAKE_CROSSCOMPILING)
        target_compile_definitions(deneb-api PRIVATE DENEB_RELEASE_CLIENT="/dev/null")
    endif()
endif()
if(DENEB_IMAGE_ADMIN)
    target_sources(deneb-api PRIVATE src/upload_receipt.c)
    if(NOT DENEB_IMAGE_STORAGE)
        message(FATAL_ERROR "Administration requires image storage and Web pairing")
    endif()
    target_compile_definitions(deneb-api PRIVATE DENEB_IMAGE_ADMIN
        DENEB_API_LOCALE_DIR="/usr/share/deneb/www/locales")
    target_sources(deneb-api PRIVATE src/api_admin.c ../common/print/admin_settings.c ../common/print/saved_job.c)
    if(NOT CMAKE_CROSSCOMPILING)
        target_compile_definitions(deneb-api PRIVATE DENEB_ADMIN_ROOT="/dev/null")
    elseif(NOT DENEB_RAM_PREVIEW)
        target_compile_definitions(deneb-api PRIVATE DENEB_WIFI_PROFILE)
        target_link_libraries(deneb-api PRIVATE uci)
    endif()
endif()

# Host stub build (no ZMQ)
option(BUILD_HOST_STUB "Build with stub ZMQ for host testing" OFF)

set(DENEB_MDNS_NAME_SOURCES ../common/print/printer_name_watch.c
    ../common/print/printer_identity.c ../common/print/print_state_rules.c
    ../common/print/print_string.c)
add_executable(deneb-mdns src/mdns_advertiser.c ${DENEB_MDNS_NAME_SOURCES})
target_include_directories(deneb-mdns PRIVATE ../common/print)
target_compile_definitions(deneb-mdns PRIVATE DENEB_VERSION="${GIT_VERSION}")

# ZMQ (static link for MIPS target)
if(NOT BUILD_HOST_STUB)
    set(ZMQ_STATIC_PATH "" CACHE PATH "Path to static libzmq.a")
    set(ZMQ_INCLUDE_DIR "" CACHE PATH "Path to directory containing zmq.h")
    if(ZMQ_STATIC_PATH AND EXISTS "${ZMQ_STATIC_PATH}")
        target_link_libraries(deneb-api PRIVATE ${ZMQ_STATIC_PATH} stdc++)
        if(ZMQ_INCLUDE_DIR)
            target_include_directories(deneb-api PRIVATE ${ZMQ_INCLUDE_DIR})
        endif()
    else()
        find_library(ZMQ_LIB zmq)
        if(ZMQ_LIB)
            target_link_libraries(deneb-api PRIVATE ${ZMQ_LIB})
        else()
            message(WARNING "libzmq not found. Set -DZMQ_STATIC_PATH=/path/to/libzmq.a")
        endif()
    endif()
endif()

target_link_libraries(deneb-api PRIVATE m pthread crypt)

if(BUILD_HOST_STUB)
    if(DENEB_SD_EXT4)
        message(FATAL_ERROR "DENEB_SD_EXT4 requires a live controller backend")
    endif()
    target_compile_definitions(deneb-api PRIVATE BACKEND_ZMQ_STUB)
elseif(DENEB_IMAGE_ADMIN AND NOT DENEB_RAM_PREVIEW)
    target_compile_definitions(deneb-api PRIVATE DENEB_WEB_RESTART DENEB_WEB_USB)
    target_sources(deneb-api PRIVATE src/admin_usb.c)
endif()

install(TARGETS deneb-api deneb-mdns DESTINATION /usr/bin)

# The OpenWrt package and loopback fixture share exactly these immutable
# filenames. Source and stock-based packaging keep their relative URLs.
if(DENEB_IMAGE_STORAGE OR NOT CMAKE_CROSSCOMPILING)
    set(asset_root "${CMAKE_CURRENT_BINARY_DIR}/image-www")
    file(MAKE_DIRECTORY "${asset_root}/assets")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS www/index.html)
    file(READ www/index.html index)
    if(DENEB_RAM_PREVIEW)
        string(REPLACE "<body>" "<body data-ram-preview>" index "${index}")
    endif()
    set(assets css/style.css js/i18n.js js/api.js js/ui.js js/release_check.js js/network.js js/app.js)
    if(NOT DENEB_RELEASE_CHECK)
        # Without the switch the Web UI has no release card or script.
        list(REMOVE_ITEM assets js/release_check.js)
        string(REPLACE "    <script src=\"js/release_check.js\"></script>\n" "" index "${index}")
        string(FIND "${index}" "release_check" kept)
        if(NOT kept EQUAL -1)
            message(FATAL_ERROR "index.html still loads the release check")
        endif()
    endif()
    foreach(asset IN LISTS assets)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "www/${asset}")
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/www/${asset}" digest)
        get_filename_component(ext "${asset}" EXT)
        configure_file("www/${asset}" "${asset_root}/assets/${digest}${ext}" COPYONLY)
        if(DENEB_IMAGE_STORAGE)
            install(FILES "${asset_root}/assets/${digest}${ext}" DESTINATION /usr/share/deneb/www/assets)
        endif()
        string(REPLACE "\"${asset}\"" "\"assets/${digest}${ext}\"" index "${index}")
    endforeach()
    file(WRITE "${asset_root}/index.html" "${index}")
    configure_file(www/maintenance.html "${asset_root}/maintenance.html" COPYONLY)
    if(DENEB_IMAGE_STORAGE)
        install(FILES "${asset_root}/index.html" "${asset_root}/maintenance.html"
            DESTINATION /usr/share/deneb/www)
    endif()
endif()

# Host-only connection regressions exercise production server/client code.
if(NOT CMAKE_CROSSCOMPILING)
enable_testing()
add_executable(deneb-jog-tests tests/test_jog.c ../common/print/material_workflow.c ../common/print/print_state_rules.c)
target_include_directories(deneb-jog-tests PRIVATE src ../common/print)
target_compile_definitions(deneb-jog-tests PRIVATE DENEB_IMAGE_ADMIN)
target_compile_options(deneb-jog-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(deneb-jog-tests PRIVATE -Wl,--gc-sections)
add_test(NAME deneb-jog-tests COMMAND deneb-jog-tests)
add_executable(deneb-admin-format-tests tests/test_admin_format.c ../common/print/background_action.c)
target_include_directories(deneb-admin-format-tests PRIVATE src ../common/print)
target_compile_definitions(deneb-admin-format-tests PRIVATE DENEB_IMAGE_ADMIN)
target_compile_options(deneb-admin-format-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(deneb-admin-format-tests PRIVATE -Wl,--gc-sections)
add_test(NAME deneb-admin-format-tests COMMAND deneb-admin-format-tests)
add_test(NAME deneb-admin-format-rejects-stub
    COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}" -B admin-format-stub
        -DCMAKE_SYSTEM_NAME=Linux -DBUILD_HOST_STUB=ON
        -DDENEB_IMAGE_STORAGE=ON -DDENEB_IMAGE_ADMIN=ON -DDENEB_SD_EXT4=ON)
set_tests_properties(deneb-admin-format-rejects-stub PROPERTIES
    PASS_REGULAR_EXPRESSION "CMake Error.*DENEB_SD_EXT4 requires a live controller backend")
add_executable(deneb-admin-storage-tests tests/test_admin_storage.c src/api_http.c src/api_print_job.c src/upload_spool.c
    src/json_writer.c ../common/print/print_job_file.c ../common/print/print_job_review.c
    ../common/print/print_profile.c ../common/print/print_state_rules.c ../common/print/material_catalog.c
    ../common/print/sha256.c ../common/print/saved_job.c
    ../common/print/diagnostics_export.c ../common/print/diagnostics_log_extract.c)
target_include_directories(deneb-admin-storage-tests PRIVATE ${DENEB_API_INCLUDE_DIRS})
target_compile_definitions(deneb-admin-storage-tests PRIVATE DENEB_IMAGE_ADMIN DENEB_IMAGE_STORAGE
    DENEB_PRINT_JOB_LOCAL_SCAN_DIR=".")
target_compile_options(deneb-admin-storage-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(deneb-admin-storage-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=fstatvfs
    -Wl,--wrap=deneb_print_job_file_metadata_fd)
add_test(NAME deneb-admin-storage-tests COMMAND deneb-admin-storage-tests)
add_executable(deneb-receipt-tests tests/test_upload_receipt.c src/upload_receipt.c)
target_include_directories(deneb-receipt-tests PRIVATE src)
target_compile_options(deneb-receipt-tests PRIVATE -UNDEBUG)
add_test(NAME deneb-receipt-tests COMMAND deneb-receipt-tests)
add_executable(deneb-history-queue-tests tests/test_history_queue.c src/history_queue.c)
target_include_directories(deneb-history-queue-tests PRIVATE src ../common/print)
target_compile_definitions(deneb-history-queue-tests PRIVATE DENEB_IMAGE_STORAGE)
target_compile_options(deneb-history-queue-tests PRIVATE -UNDEBUG)
target_link_libraries(deneb-history-queue-tests PRIVATE pthread)
add_test(NAME deneb-history-queue-tests COMMAND deneb-history-queue-tests)
set_tests_properties(deneb-history-queue-tests PROPERTIES TIMEOUT 10)
add_executable(deneb-card-records-tests tests/test_card_records.c
    src/api_cluster.c src/api_http.c src/api_multipart.c
    ../common/print/print_history.c ../common/print/material_catalog.c
    ../common/print/print_profile.c ../common/print/print_state_rules.c)
target_include_directories(deneb-card-records-tests PRIVATE ${DENEB_API_INCLUDE_DIRS})
target_compile_definitions(deneb-card-records-tests PRIVATE DENEB_IMAGE_STORAGE
    DENEB_PRINT_HISTORY_PATH="flash/deneb-print-history.json"
    DENEB_MATERIAL_CATALOG_DIR="flash/deneb-materials")
target_compile_options(deneb-card-records-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(deneb-card-records-tests PRIVATE -Wl,--gc-sections
    -Wl,--wrap=fstat -Wl,--wrap=fstatat -Wl,--wrap=fsync)
add_test(NAME deneb-card-records-tests COMMAND deneb-card-records-tests)
set_tests_properties(deneb-card-records-tests PROPERTIES TIMEOUT 10)
add_executable(deneb-activity-tests tests/test_remote_activity.c)
target_include_directories(deneb-activity-tests PRIVATE ../common/print)
target_compile_options(deneb-activity-tests PRIVATE -UNDEBUG)
add_test(NAME deneb-activity-tests COMMAND deneb-activity-tests)
add_executable(deneb-touch-sound-settings-tests tests/test_touch_sound_settings.c
    ../common/print/admin_settings.c ../common/print/background_action.c ../common/print/record_file.c)
target_include_directories(deneb-touch-sound-settings-tests PRIVATE ../common/print)
target_compile_definitions(deneb-touch-sound-settings-tests PRIVATE DENEB_IMAGE_ADMIN DENEB_ADMIN_ROOT=".")
target_compile_options(deneb-touch-sound-settings-tests PRIVATE -UNDEBUG)
target_link_options(deneb-touch-sound-settings-tests PRIVATE -Wl,--wrap=fsync
    -Wl,--wrap=deneb_background_action_exclusive)
add_test(NAME deneb-touch-sound-settings-tests COMMAND deneb-touch-sound-settings-tests)
set_tests_properties(deneb-touch-sound-settings-tests PROPERTIES TIMEOUT 5)
add_executable(deneb-mdns-tests tests/test_mdns.c ${DENEB_MDNS_NAME_SOURCES})
target_include_directories(deneb-mdns-tests PRIVATE ../common/print)
target_compile_options(deneb-mdns-tests PRIVATE -UNDEBUG)
foreach(function popen fopen getifaddrs freeifaddrs if_nametoindex inet_ntop
                 socket bind fcntl close setsockopt clock_gettime select recvfrom sendto)
    target_link_options(deneb-mdns-tests PRIVATE "-Wl,--wrap=${function}")
endforeach()
add_test(NAME deneb-mdns-tests COMMAND deneb-mdns-tests)
set_tests_properties(deneb-mdns-tests PROPERTIES TIMEOUT 5)
add_test(NAME deneb-mdns-init-tests COMMAND sh "${CMAKE_SOURCE_DIR}/tests/test_mdns_init.sh"
    "${CMAKE_SOURCE_DIR}/init/deneb-mdns.init")
set_tests_properties(deneb-mdns-init-tests PROPERTIES TIMEOUT 5)
add_executable(deneb-sse-tests tests/test_sse.c)
target_include_directories(deneb-sse-tests PRIVATE src ../common/print)
target_compile_options(deneb-sse-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
target_link_options(deneb-sse-tests PRIVATE -Wl,--gc-sections)
target_link_libraries(deneb-sse-tests PRIVATE pthread)
add_test(NAME deneb-sse-tests COMMAND deneb-sse-tests)
foreach(upload_test IN ITEMS deneb-storage-upload-tests deneb-browser-storage-upload-tests)
    add_executable(${upload_test} tests/test_storage_upload.c src/api_http.c src/api_deneb.c src/upload_spool.c
        src/api_multipart.c src/api_print_job.c ../common/print/print_job_file.c
        ../common/print/print_job_review.c
        ../common/lodepng/lodepng.c ../common/print/background_action.c)
    target_include_directories(${upload_test} PRIVATE ${DENEB_API_INCLUDE_DIRS})
    target_compile_definitions(${upload_test} PRIVATE
        DENEB_IMAGE_STORAGE DENEB_WEB_PAIR_PATH="pair" DENEB_UPLOAD_TEMP_DIR="." DENEB_PRINT_JOB_LOCAL_SCAN_DIR="card")
    target_compile_options(${upload_test} PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(${upload_test} PRIVATE -Wl,--gc-sections -Wl,--wrap=api_http_route
        -Wl,--wrap=api_print_job_commit_upload -Wl,--wrap=api_print_job_release_upload
        -Wl,--wrap=deneb_print_job_file_extract_ufp_model_gcode
        -Wl,--wrap=renameat2 -Wl,--wrap=renameat -Wl,--wrap=fstatvfs
        -Wl,--wrap=mkdtemp -Wl,--wrap=write -Wl,--wrap=fsync -Wl,--wrap=fstatfs)
    target_link_libraries(${upload_test} PRIVATE m pthread)
    add_test(NAME ${upload_test} COMMAND ${upload_test})
    set_tests_properties(${upload_test} PROPERTIES TIMEOUT 5)
endforeach()
target_compile_definitions(deneb-browser-storage-upload-tests PRIVATE
    DENEB_IMAGE_ADMIN DENEB_ACTIVITY_PATH="activity")
target_sources(deneb-browser-storage-upload-tests PRIVATE src/upload_receipt.c
    ../common/print/print_action_rules.c ../common/print/print_string.c)
# The same upload path to the print service in a second process, both with
# the real card checks.
file(GLOB service_sources ../printsvc/src/*.c)
list(FILTER service_sources EXCLUDE REGEX
    "/(diagnostics_sd|ipc_zmq|main|motion_firmware_verify|status_monitor|status_only_main|storage_[a-z]+)[.]c$")
add_executable(deneb-upload-marker-tests tests/test_upload_marker.c src/api_http.c src/upload_spool.c
    src/api_multipart.c src/api_print_job.c ${service_sources} ../common/lodepng/lodepng.c
    ../common/print/background_action.c ../common/print/buildplate_level.c ../common/print/command_format.c
    ../common/print/gcode_command.c ../common/print/json_field.c ../common/print/json_string.c
    ../common/print/material_catalog.c ../common/print/material_workflow.c ../common/print/pending_job_file.c
    ../common/print/print_history.c ../common/print/print_job_file.c ../common/print/print_job_review.c
    ../common/print/print_job_summary.c
    ../common/print/print_profile.c ../common/print/print_record.c ../common/print/print_state_rules.c
    ../common/print/print_string.c ../common/print/print_timing_rules.c ../common/print/printer_identity.c
    ../common/print/record_file.c ../common/print/settings_store.c
    ../common/print/sha256.c ../common/print/status_payload.c
    ../common/print/status_state.c)
target_include_directories(deneb-upload-marker-tests PRIVATE ${DENEB_API_INCLUDE_DIRS})
target_compile_definitions(deneb-upload-marker-tests PRIVATE
    DENEB_IMAGE_STORAGE DENEB_WEB_PAIR_PATH="pair" DENEB_UPLOAD_TEMP_DIR="." DENEB_PRINT_JOB_LOCAL_SCAN_DIR="card"
    DENEB_API_SOCKET_PATH="api.sock" DENEB_PENDING_JOB_PATH="pending.json" DENEB_ACTIVE_THUMB_PATH="active-thumb"
    DENEB_PRINTSVC_DIAGNOSTIC_LOG="service.log" DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK="service.log")
target_compile_options(deneb-upload-marker-tests PRIVATE -ffunction-sections -fdata-sections)
target_link_options(deneb-upload-marker-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=api_http_route
    -Wl,--wrap=api_http_init)
target_link_libraries(deneb-upload-marker-tests PRIVATE m pthread)
add_test(NAME deneb-upload-marker-tests COMMAND deneb-upload-marker-tests)
set_tests_properties(deneb-upload-marker-tests PROPERTIES TIMEOUT 30)
add_executable(deneb-ufp-thumbnail-tests tests/test_ufp_thumbnail.c)
target_include_directories(deneb-ufp-thumbnail-tests PRIVATE ../common/lodepng)
target_compile_options(deneb-ufp-thumbnail-tests PRIVATE -ffunction-sections -fdata-sections)
target_link_options(deneb-ufp-thumbnail-tests PRIVATE -Wl,--gc-sections)
add_test(NAME deneb-ufp-thumbnail-tests COMMAND deneb-ufp-thumbnail-tests)
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME deneb-browser-network-tests
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_network.cjs")
    add_test(NAME deneb-browser-sse-tests
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_api_sse.cjs")
    add_test(NAME deneb-browser-motion-tests
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_ui_motion.cjs")
    add_test(NAME deneb-socket-address-tests
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_socket_address.cjs")
    set_tests_properties(deneb-socket-address-tests PROPERTIES TIMEOUT 60)
    if(BUILD_HOST_STUB)
        add_executable(deneb-preview-api-fixture ${DENEB_API_SOURCES}
            src/api_admin.c src/upload_receipt.c src/history_queue.c
            ../common/print/admin_settings.c ../common/print/saved_job.c
            ../common/print/sd_card.c ../common/print/background_action.c)
        target_compile_definitions(deneb-preview-api-fixture PRIVATE
            BACKEND_ZMQ_STUB DENEB_RAM_PREVIEW DENEB_IMAGE_ADMIN DENEB_IMAGE_STORAGE
            DENEB_OS_RELEASE="openwrt_release"
            DENEB_ADMIN_ROOT="/dev/null" DENEB_SD_ROOT="/dev/null"
            DENEB_WEB_PAIR_PATH="pair" DENEB_API_SOCKET_PATH="preview.sock"
            DENEB_API_AUTH_CONFIG_PATH="web-auth.conf" DENEB_ACTIVITY_PATH="tmp/activity"
            DENEB_API_LOCALE_DIR="locales" DENEB_UPLOAD_TEMP_DIR="tmp")
        target_include_directories(deneb-preview-api-fixture PRIVATE ${DENEB_API_INCLUDE_DIRS})
        target_link_libraries(deneb-preview-api-fixture PRIVATE m pthread crypt)
        add_executable(deneb-preview-pages-fixture tests/admin_pages_fixture.c
            ../common/print/admin_settings.c ../common/print/background_action.c)
        target_include_directories(deneb-preview-pages-fixture PRIVATE ../common/print)
        target_compile_definitions(deneb-preview-pages-fixture PRIVATE DENEB_ADMIN_ROOT="." DENEB_RAM_PREVIEW)
        add_test(NAME deneb-preview-api-tests COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_ram_preview.cjs" $<TARGET_FILE:deneb-preview-api-fixture>
            $<TARGET_FILE:deneb-preview-pages-fixture>)
        set_tests_properties(deneb-preview-api-tests PROPERTIES TIMEOUT 20)

        # Use the normal API code with an isolated, per-test working directory.
        add_executable(deneb-api-upload-fixture ${DENEB_API_SOURCES} tests/small_send_buffer.c)
        target_sources(deneb-api-upload-fixture PRIVATE ../common/print/release_check.c src/upload_receipt.c)
        target_compile_definitions(deneb-api-upload-fixture PRIVATE DENEB_RELEASE_CHECK
            DENEB_RELEASE_CLIENT="./mock-release" DENEB_RELEASE_TIMEOUT_MS=1500)
        target_sources(deneb-api-upload-fixture PRIVATE src/api_admin.c src/admin_usb.c
            ../common/print/admin_settings.c ../common/print/background_action.c
            ../common/print/saved_job.c ../common/print/sd_card.c)
        target_compile_definitions(deneb-api-upload-fixture PRIVATE
            DENEB_WEB_RESTART
            DENEB_WEB_USB DENEB_USB_LIST_MS=1000 DENEB_USB_SAVE_MS=1200 DENEB_USB_UPDATES_MS=900
            DENEB_IMAGE_ADMIN DENEB_ADMIN_ROOT="." DENEB_SD_ROOT="."
            DENEB_ACTIVITY_PATH="./deneb-remote.activity")
        target_compile_definitions(deneb-api-upload-fixture PRIVATE DENEB_WIFI_PROFILE)
        target_include_directories(deneb-api-upload-fixture PRIVATE tests/fake-uci)
        target_link_options(deneb-api-upload-fixture PRIVATE
            -Wl,--wrap=pthread_create -Wl,--wrap=upload_finish -Wl,--wrap=getrandom -Wl,--wrap=clock_gettime
            -Wl,--wrap=deneb_print_job_file_metadata_load
            -Wl,--wrap=api_admin_restart -Wl,--wrap=deneb_reset_restart
            -Wl,--wrap=deneb_background_action_exclusive
            -Wl,--wrap=backend_zmq_send_command
            -Wl,--wrap=backend_zmq_get_state
            -Wl,--wrap=accept4 -Wl,--wrap=backend_zmq_get_status_event
            -Wl,--wrap=getifaddrs -Wl,--wrap=freeifaddrs
            -Wl,--wrap=deneb_pending_job_file_finish_locked
            -Wl,--wrap=fsync
            -Wl,--wrap=deneb_pending_job_file_clear_after_stop)
        target_include_directories(deneb-api-upload-fixture PRIVATE ${DENEB_API_INCLUDE_DIRS})
        target_compile_definitions(deneb-api-upload-fixture PRIVATE
            BACKEND_ZMQ_STUB DENEB_TEST_TRACE_PENDING
            DENEB_UPDATE_NOTICE_DIR="etc/deneb" DENEB_PRINT_RECORD_DIR="."
            HTTP_WAIT_TIMEOUT_MS=3000
            DENEB_API_SOCKET_PATH="api.sock"
            DENEB_API_AUTH_CONFIG_PATH="web-auth.conf"
            DENEB_WEB_PAIR_PATH="web-pair"
            DENEB_API_LOCALE_DIR="locales"
            DENEB_NET_CLASS_DIR="net"
            DENEB_CLUSTER_UCI_CONFIG_DIR="config"
            DENEB_SETTINGS_UCI="bin/uci"
            DENEB_CLUSTER_UCI_DELTA_DIR="delta"
            DENEB_CLUSTER_UCI_OVERRIDE_DIR="override"
            DENEB_UPLOAD_TEMP_DIR="tmp"
            DENEB_PRINT_JOB_SPOOL_DIR="spool"
            DENEB_PRINT_HISTORY_PATH="tmp/deneb-print-history.json"
            DENEB_MATERIAL_CATALOG_DIR="catalog"
            DENEB_PENDING_JOB_PATH="tmp/deneb-cluster-print-job.json"
            DENEB_ACTIVE_THUMB_PATH="deneb-active-thumb.rgb565")
        target_link_libraries(deneb-api-upload-fixture PRIVATE m pthread crypt)
        add_test(NAME deneb-cluster-configuration-tests COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_cluster_configuration.cjs"
            "$<TARGET_FILE:deneb-api-upload-fixture>")
        set_tests_properties(deneb-cluster-configuration-tests PROPERTIES TIMEOUT 20)

        find_program(LIGHTTPD_EXECUTABLE lighttpd)
        find_program(OPENSSL_EXECUTABLE openssl)
        if(OPENSSL_EXECUTABLE)
            add_test(NAME deneb-preview-client-tests COMMAND "${NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/test_preview_clients.cjs" "${OPENSSL_EXECUTABLE}")
            set_tests_properties(deneb-preview-client-tests PROPERTIES TIMEOUT 20)
        endif()
        add_test(NAME deneb-preview-dashboard-tests COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_ram_preview.cjs" $<TARGET_FILE:deneb-preview-api-fixture>
            $<TARGET_FILE:deneb-preview-pages-fixture> --dashboard "${LIGHTTPD_EXECUTABLE}" "${OPENSSL_EXECUTABLE}")
        set_tests_properties(deneb-preview-dashboard-tests PROPERTIES TIMEOUT 20)
        # Repeat it with fixture paths too long for a Unix socket address, so
        # that both Node and lighttpd must reach the API socket another way.
        set(long_tmpdir "${CMAKE_CURRENT_BINARY_DIR}/long-tmpdir")
        foreach(level RANGE 1 4)
            string(APPEND long_tmpdir "/nested-temporary-directory-${level}")
        endforeach()
        file(MAKE_DIRECTORY "${long_tmpdir}")
        add_test(NAME deneb-preview-dashboard-long-tmpdir-tests COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_ram_preview.cjs" $<TARGET_FILE:deneb-preview-api-fixture>
            $<TARGET_FILE:deneb-preview-pages-fixture> --dashboard "${LIGHTTPD_EXECUTABLE}" "${OPENSSL_EXECUTABLE}")
        set_tests_properties(deneb-preview-dashboard-long-tmpdir-tests PROPERTIES TIMEOUT 20
            ENVIRONMENT "TMPDIR=${long_tmpdir}")
        if(NOT LIGHTTPD_EXECUTABLE OR NOT OPENSSL_EXECUTABLE)
            message(STATUS "Preview dashboard test disabled (requires lighttpd and OpenSSL)")
            set_tests_properties(deneb-preview-dashboard-tests deneb-preview-dashboard-long-tmpdir-tests
                PROPERTIES DISABLED TRUE)
        endif()
        if(LIGHTTPD_EXECUTABLE AND OPENSSL_EXECUTABLE)
            add_executable(deneb-admin-pages-fixture tests/admin_pages_fixture.c
                ../common/print/admin_settings.c ../common/print/background_action.c
                ../ui/src/tls_fingerprint.c ../common/print/sha256.c)
            target_include_directories(deneb-admin-pages-fixture PRIVATE ../common/print ../ui/src)
            target_compile_definitions(deneb-admin-pages-fixture PRIVATE DENEB_ADMIN_ROOT="." TEST_PANEL_FINGERPRINT)
            add_test(NAME deneb-image-https-tests COMMAND "${NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/test_image_https.cjs"
                "$<TARGET_FILE:deneb-api-upload-fixture>" "${LIGHTTPD_EXECUTABLE}" "" "$<TARGET_FILE:deneb-admin-pages-fixture>"
                "$<BOOL:${DENEB_RELEASE_CHECK}>")
            set_tests_properties(deneb-image-https-tests PROPERTIES TIMEOUT 35)
            add_test(NAME deneb-image-routes-tests COMMAND "${NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/test_image_routes.cjs"
                "$<TARGET_FILE:deneb-api-upload-fixture>" "${LIGHTTPD_EXECUTABLE}")
            set_tests_properties(deneb-image-routes-tests PROPERTIES TIMEOUT 20)
        endif()
        find_program(UNZIP_EXECUTABLE unzip)
        if(LIGHTTPD_EXECUTABLE AND UNZIP_EXECUTABLE)
            add_test(NAME deneb-proxy-upload-tests COMMAND "${NODE_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/test_proxy_upload.cjs"
                "$<TARGET_FILE:deneb-api-upload-fixture>" "${LIGHTTPD_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/lighttpd.conf" "${CMAKE_COMMAND}" "${UNZIP_EXECUTABLE}")
            set_tests_properties(deneb-proxy-upload-tests PROPERTIES TIMEOUT 20)
        endif()

        add_executable(deneb-print-history-fixture tests/print_history_fixture.c
            ../common/print/print_history.c ../common/print/json_string.c)
        target_include_directories(deneb-print-history-fixture PRIVATE ../common/print)
        target_compile_definitions(deneb-print-history-fixture PRIVATE
            DENEB_PRINT_HISTORY_PATH="tmp/deneb-print-history.json")
        target_link_options(deneb-print-history-fixture PRIVATE -Wl,--wrap=rename)
        add_test(NAME deneb-print-history-tests COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_print_history.cjs"
            "$<TARGET_FILE:deneb-api-upload-fixture>" "$<TARGET_FILE:deneb-print-history-fixture>")
        set_tests_properties(deneb-print-history-tests PROPERTIES TIMEOUT 20)
    endif()
endif()

find_path(ZMQ_TEST_INCLUDE_DIR zmq.h)
find_library(ZMQ_TEST_LIBRARY zmq)
if(ZMQ_TEST_INCLUDE_DIR AND ZMQ_TEST_LIBRARY)
    # Exercise the actual subscriber's history decisions on startup and restart.
    target_compile_definitions(deneb-history-queue-tests PRIVATE TEST_HISTORY_STATUS)
    target_sources(deneb-history-queue-tests PRIVATE ../common/print/status_state.c
        ../common/print/print_state_rules.c ../common/print/print_timing_rules.c
        ../common/print/print_string.c)
    target_include_directories(deneb-history-queue-tests PRIVATE "${ZMQ_TEST_INCLUDE_DIR}")
    target_compile_options(deneb-history-queue-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-history-queue-tests PRIVATE -Wl,--gc-sections)
    target_link_libraries(deneb-history-queue-tests PRIVATE "${ZMQ_TEST_LIBRARY}")

    foreach(client ui web)
        add_executable(deneb-${client}-rpc-tests tests/test_backend_rpc.c
            ../common/print/command_format.c ../common/print/json_field.c
            ../common/print/json_string.c
            ../common/print/pending_job_dispatch.c
            ../common/print/pending_job_file.c
            ../common/print/sha256.c
            ../common/print/print_job_file.c
            ../common/print/print_state_rules.c
            ../common/print/print_string.c
            ../common/print/status_payload.c
            ../common/print/status_state.c)
        target_compile_definitions(deneb-${client}-rpc-tests PRIVATE
            DENEB_PENDING_JOB_PATH="pending.json")
        target_include_directories(deneb-${client}-rpc-tests PRIVATE
            src ../ui/src ../common/print ../common/lodepng "${ZMQ_TEST_INCLUDE_DIR}")
        target_compile_options(deneb-${client}-rpc-tests PRIVATE -UNDEBUG -ffunction-sections -fdata-sections)
        target_link_options(deneb-${client}-rpc-tests PRIVATE -Wl,--gc-sections)
        target_link_libraries(deneb-${client}-rpc-tests PRIVATE "${ZMQ_TEST_LIBRARY}" pthread)
        if(client STREQUAL "ui")
            # Count the panel's slow-command warning at the log socket.
            target_link_options(deneb-${client}-rpc-tests PRIVATE -Wl,--wrap=sendto)
        endif()
        if(client STREQUAL "web")
            target_compile_definitions(deneb-${client}-rpc-tests PRIVATE TEST_WEB_BACKEND
                DENEB_PRINT_HISTORY_PATH="fixture-history.json")
            # The status projection regression drives the real subscription path.
            target_sources(deneb-${client}-rpc-tests PRIVATE
                src/api_deneb.c src/api_printer.c src/json_writer.c
                ../common/print/gcode_command.c
                ../common/print/json_file.c
                ../common/print/manual_motion.c
                ../common/print/print_backend_route.c
                ../common/print/print_history.c
                ../common/print/print_job_summary.c
                ../common/print/print_timing_rules.c
                ../common/print/printer_status_response.c)
            target_include_directories(deneb-${client}-rpc-tests PRIVATE ../printsvc/src)
        endif()
        add_test(NAME deneb-${client}-rpc-tests COMMAND deneb-${client}-rpc-tests)
        set_tests_properties(deneb-${client}-rpc-tests PROPERTIES TIMEOUT 10)
    endforeach()
endif()
if(ZMQ_TEST_INCLUDE_DIR AND ZMQ_TEST_LIBRARY)
    foreach(df_test IN ITEMS deneb-df-bridge-tests deneb-image-df-bridge-tests)
        add_executable(${df_test} tests/test_df_bridge.c)
        target_include_directories(${df_test} PRIVATE src ../common/print "${ZMQ_TEST_INCLUDE_DIR}")
        target_compile_options(${df_test} PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(${df_test} PRIVATE -Wl,--gc-sections -Wl,--wrap=system)
        target_link_libraries(${df_test} PRIVATE "${ZMQ_TEST_LIBRARY}")
        add_test(NAME ${df_test} COMMAND ${df_test})
        set_tests_properties(${df_test} PROPERTIES TIMEOUT 10)
    endforeach()
    target_compile_definitions(deneb-image-df-bridge-tests PRIVATE DENEB_IMAGE_STORAGE DENEB_IMAGE_ADMIN)
endif()

endif()
