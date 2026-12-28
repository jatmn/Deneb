# SPDX-License-Identifier: MPL-2.0
#
# Deneb native print service.

cmake_minimum_required(VERSION 3.12)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    message(FATAL_ERROR
        "Visual Studio/MSVC generators are not supported for deneb-printsvc. "
        "Use WSL/Linux with gcc or the MIPS musl toolchain instead."
    )
endif()

project(deneb-printsvc C)

if(MSVC)
    message(FATAL_ERROR
        "MSVC/Visual Studio builds are not supported for deneb-printsvc. "
        "Use WSL/Linux with gcc or the MIPS musl toolchain instead."
    )
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/../common/deneb_version.cmake)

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

option(BUILD_HOST_STUB "Build without libzmq or serial device dependencies" OFF)
option(DENEB_PRINTSVC_STATUS_ONLY "Build the RAM image's controller monitor" OFF)

set(DENEB_PRINTSVC_LIB_SOURCES
    ../common/print/background_action.c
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
    ../common/print/pending_job_file.c
    ../common/print/print_action_rules.c
    ../common/print/print_history.c
    ../common/print/print_record.c
    ../common/print/record_file.c
    ../common/print/settings_store.c
    ../common/print/print_action_dispatch.c
    ../common/print/print_job_file.c
    ../common/print/print_job_summary.c
    ../common/print/print_profile.c
    ../common/print/print_state_rules.c
    ../common/print/print_string.c
    ../common/print/print_timing_rules.c
    ../common/print/printer_status_response.c
    ../common/print/status_payload.c
    ../common/print/status_state.c
    ../common/print/system_language.c
    src/command.c
    src/command_audit.c
    src/command_dispatch.c
    src/command_reply.c
    src/crc.c
    src/diagnostics_log.c
    src/error_map.c
    src/flow_control.c
    src/gcode_control.c
    src/gcode_report.c
    src/gcode_rewrite.c
    src/gcode_stream.c
    src/heater_wait.c
    src/ipc_frame.c
    src/job_check.c
    src/plate.c
    src/job_control.c
    src/job_lifecycle.c
    src/job_streamer.c
    src/macro_control.c
    src/macro_registry.c
    src/macro_runner.c
    src/manual_position.c
    src/marlin_packet.c
    src/motion_firmware.c
    src/motion_observer.c
    src/motion_policy.c
    src/motion_runtime.c
    src/motion_send_error.c
    src/motion_sender.c
    src/pause_resume.c
    src/pause_resume_control.c
    src/pending_job.c
    src/pending_job_registration.c
    src/position_tracker.c
    src/print_control.c
    src/print_record_tracker.c
    src/runtime_diagnostics.c
    src/serial_transport.c
    ../common/print/print_job_review.c
    ../common/print/sha256.c
    src/service.c
    src/service_command.c
    src/service_context.c
    src/status.c
    src/status_parser.c
    ../common/lodepng/lodepng.c
)

set_source_files_properties(
    ../common/lodepng/lodepng.c
    PROPERTIES
    COMPILE_DEFINITIONS "LODEPNG_NO_COMPILE_PNG;LODEPNG_NO_COMPILE_ENCODER;LODEPNG_NO_COMPILE_DISK;LODEPNG_NO_COMPILE_ERROR_TEXT"
)

add_library(deneb-printsvc-core STATIC ${DENEB_PRINTSVC_LIB_SOURCES})
target_link_libraries(deneb-printsvc-core PUBLIC m pthread)
if(BUILD_HOST_STUB)
    # Host tests put their own uci in PATH.
    target_compile_definitions(deneb-printsvc-core PRIVATE DENEB_SETTINGS_UCI="uci")
endif()

option(DENEB_IMAGE_STORAGE "Require accepted microSD storage in the Deneb image" OFF)
option(DENEB_STORAGE_SESSION "Build a manual existing-card probe for supervised RAM use" OFF)
if(DENEB_STORAGE_SESSION)
    if(NOT DENEB_IMAGE_STORAGE OR NOT DENEB_PRINTSVC_STATUS_ONLY)
        message(FATAL_ERROR "The storage session requires the status-only RAM image and image storage")
    endif()
    add_executable(deneb-storage-session src/storage_session.c
        ../common/print/sd_card.c ../common/print/background_action.c
        src/diagnostics_log.c src/diagnostics_sd.c)
    target_include_directories(deneb-storage-session PRIVATE src ../common/print)
    target_link_libraries(deneb-storage-session PRIVATE pthread)
    target_compile_definitions(deneb-storage-session PRIVATE DENEB_IMAGE_BOOT
        DENEB_IMAGE_STORAGE DENEB_STORAGE_SESSION DENEB_PRINTSVC_SD_LOG)
    install(TARGETS deneb-storage-session DESTINATION /usr/bin)
endif()
if(DENEB_IMAGE_STORAGE)
    target_sources(deneb-printsvc-core PRIVATE ../common/print/sd_card.c)
    target_compile_definitions(deneb-printsvc-core PUBLIC DENEB_IMAGE_STORAGE)
    if(NOT DENEB_PRINTSVC_STATUS_ONLY)
        target_sources(deneb-printsvc-core PRIVATE src/diagnostics_sd.c)
        target_compile_definitions(deneb-printsvc-core PRIVATE DENEB_PRINTSVC_SD_LOG)
        if(BUILD_HOST_STUB AND NOT CMAKE_CROSSCOMPILING)
            target_compile_definitions(deneb-printsvc-core PRIVATE
                DENEB_MAINTENANCE_LOCK="${CMAKE_BINARY_DIR}/deneb-maintenance.lock")
        else()
            target_compile_definitions(deneb-printsvc-core PRIVATE
                DENEB_MAINTENANCE_LOCK="/tmp/deneb-maintenance.lock")
        endif()
    endif()
    add_executable(deneb-storage-status src/storage_status.c)
    target_link_libraries(deneb-storage-status PRIVATE deneb-printsvc-core)
    install(TARGETS deneb-storage-status DESTINATION /usr/bin)
endif()

target_include_directories(deneb-printsvc-core PUBLIC
    src
    ../common/print
    ../common/lodepng
)
target_compile_definitions(deneb-printsvc-core PUBLIC
    DENEB_VERSION="${GIT_VERSION}")

if(DENEB_PRINTSVC_STATUS_ONLY)
    # Do not link the programmer entry point or accept control commands.
    target_compile_definitions(deneb-printsvc-core PUBLIC
        DENEB_PRINTSVC_STATUS_ONLY
        DENEB_PRINTSVC_DIAGNOSTIC_LOG="/var/log/deneb-printsvc.log")
    add_executable(deneb-printsvc src/status_only_main.c src/status_monitor.c src/ipc_zmq.c)
else()
    add_executable(deneb-printsvc src/main.c src/ipc_zmq.c)
endif()
target_link_libraries(deneb-printsvc PRIVATE deneb-printsvc-core)

if(BUILD_HOST_STUB)
    target_compile_definitions(deneb-printsvc PRIVATE DENEB_PRINTSVC_HOST_STUB)
else()
    set(ZMQ_STATIC_PATH "" CACHE PATH "Path to static libzmq.a")
    set(ZMQ_INCLUDE_DIR "" CACHE PATH "Path to directory containing zmq.h")
    if(ZMQ_STATIC_PATH AND EXISTS "${ZMQ_STATIC_PATH}")
        target_link_libraries(deneb-printsvc PRIVATE ${ZMQ_STATIC_PATH} stdc++)
        if(ZMQ_INCLUDE_DIR)
            target_include_directories(deneb-printsvc PRIVATE ${ZMQ_INCLUDE_DIR})
        endif()
    else()
        find_library(ZMQ_LIB zmq)
        if(ZMQ_LIB)
            target_link_libraries(deneb-printsvc PRIVATE ${ZMQ_LIB})
        else()
            message(WARNING "libzmq not found. Configure with -DBUILD_HOST_STUB=ON for host tests or provide libzmq for target builds.")
        endif()
    endif()
endif()

target_link_libraries(deneb-printsvc PRIVATE m pthread)

install(TARGETS deneb-printsvc DESTINATION /usr/bin)
if(DENEB_PRINTSVC_STATUS_ONLY)
    return()
endif()

add_executable(deneb-printsvc-tests
    tests/test_printsvc.c
    src/pending_job.c
    ../common/print/pending_job_file.c
    ../common/print/pending_job_dispatch.c
)
# The status test watches every queue open, including reads by other suites.
target_compile_definitions(deneb-printsvc-tests PRIVATE DENEB_PENDING_JOB_PATH="pending.json")
# Test setup as well as checks use assert(), even in a Release host build.
target_compile_options(deneb-printsvc-tests PRIVATE -UNDEBUG)
target_link_libraries(deneb-printsvc-tests PRIVATE
    deneb-printsvc-core
    "-Wl,--wrap=deneb_gcode_stream_close"
    "-Wl,--wrap=deneb_job_check_begin"
    "-Wl,--wrap=deneb_service_context_monotonic_ms"
)

enable_testing()
add_test(NAME deneb-printsvc-tests COMMAND deneb-printsvc-tests)

add_executable(deneb-motion-firmware-verify src/motion_firmware_verify.c)

if(BUILD_HOST_STUB)
    # Compile the same IPC and sender restrictions as the RAM image against
    # the normal core, so the host suite exercises both service variants.
    add_executable(deneb-status-only-tests
        tests/test_status_only.c src/status_monitor.c src/ipc_frame.c src/marlin_packet.c)
    target_compile_definitions(deneb-status-only-tests PRIVATE DENEB_PRINTSVC_STATUS_ONLY)
    target_compile_options(deneb-status-only-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-status-only-tests PRIVATE deneb-printsvc-core
        "-Wl,--wrap=deneb_serial_open")
    add_test(NAME deneb-status-only-tests COMMAND deneb-status-only-tests)
    set_tests_properties(deneb-status-only-tests PROPERTIES TIMEOUT 5)

    add_executable(deneb-level-control-tests tests/test_level_control.c)
    target_compile_options(deneb-level-control-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-level-control-tests PRIVATE deneb-printsvc-core
        "-Wl,--wrap=deneb_macro_resolve")
    add_test(NAME deneb-level-control-tests COMMAND deneb-level-control-tests)
    set_tests_properties(deneb-level-control-tests PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/macros" TIMEOUT 5)

    add_executable(deneb-pause-park-tests tests/test_pause_park.c)
    target_compile_options(deneb-pause-park-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-pause-park-tests PRIVATE deneb-printsvc-core
        "-Wl,--wrap=deneb_service_context_monotonic_ms"
        "-Wl,--wrap=deneb_print_profile_nozzle_ratio"
        "-Wl,--wrap=deneb_print_job_file_clear_active_thumbnail")
    add_test(NAME deneb-pause-park-tests COMMAND deneb-pause-park-tests)
    set_tests_properties(deneb-pause-park-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-pause-material-tests tests/test_pause_material.c)
    target_compile_options(deneb-pause-material-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-pause-material-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-pause-material-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-pause-material-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-pause-material-tests COMMAND deneb-pause-material-tests)
    set_tests_properties(deneb-pause-material-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-position-tracker-tests tests/test_position_tracker.c)
    target_compile_options(deneb-position-tracker-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-position-tracker-tests PRIVATE deneb-printsvc-core m)
    add_test(NAME deneb-position-tracker-tests COMMAND deneb-position-tracker-tests)
    set_tests_properties(deneb-position-tracker-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-reviewed-job-tests tests/test_reviewed_job.c
        src/pending_job.c ../common/print/pending_job_file.c ../common/print/admin_settings.c)
    target_compile_definitions(deneb-reviewed-job-tests PRIVATE DENEB_PENDING_JOB_PATH="pending.json"
        DENEB_IMAGE_ADMIN DENEB_ADMIN_ROOT=".")
    target_compile_options(deneb-reviewed-job-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-reviewed-job-tests PRIVATE deneb-printsvc-core
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=pthread_create"
        "-Wl,--wrap=deneb_gcode_stream_lease"
        "-Wl,--wrap=deneb_print_job_file_extract_ufp_thumbnail_fd"
        "-Wl,--wrap=deneb_print_job_file_clear_active_thumbnail" "-Wl,--wrap=rename"
        "-Wl,--wrap=fstat" "-Wl,--wrap=pread" "-Wl,--wrap=pwrite"
        "-Wl,--wrap=deneb_gcode_rewrite_special")
    add_test(NAME deneb-reviewed-job-tests COMMAND deneb-reviewed-job-tests)
    set_tests_properties(deneb-reviewed-job-tests PROPERTIES TIMEOUT 5)

    add_executable(deneb-print-record-tests tests/test_print_record.c)
    target_compile_options(deneb-print-record-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-print-record-tests PRIVATE deneb-printsvc-core)
    target_link_options(deneb-print-record-tests PRIVATE
        -Wl,--wrap=fsync -Wl,--wrap=pthread_create -Wl,--wrap=nanosleep)
    if(DENEB_IMAGE_STORAGE)
        target_link_options(deneb-print-record-tests PRIVATE
            -Wl,--wrap=deneb_sd_acquire_ready -Wl,--wrap=deneb_sd_lease_current)
    endif()
    add_test(NAME deneb-print-record-tests COMMAND deneb-print-record-tests)
    set_tests_properties(deneb-print-record-tests PROPERTIES TIMEOUT 10)

    # Recovery takes the pending-job lock. Use each fixture's private working
    # directory so it cannot contend with concurrent registration tests.
    foreach(target IN ITEMS deneb-print-record-tests deneb-pause-material-tests)
        target_sources(${target} PRIVATE ../common/print/pending_job_file.c)
        target_compile_definitions(${target} PRIVATE DENEB_PENDING_JOB_PATH="pending.json")
    endforeach()

    add_executable(deneb-finish-tests tests/test_finish.c)
    target_compile_options(deneb-finish-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-finish-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-finish-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-finish-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-finish-tests COMMAND deneb-finish-tests)
    set_tests_properties(deneb-finish-tests PROPERTIES TIMEOUT 10)

    add_executable(deneb-manual-range-tests tests/test_manual_range.c)
    target_compile_options(deneb-manual-range-tests PRIVATE -UNDEBUG)
    target_compile_definitions(deneb-manual-range-tests PRIVATE
        DENEB_MACRO_SOURCE="${CMAKE_SOURCE_DIR}/macros")
    target_link_libraries(deneb-manual-range-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=deneb_macro_resolve")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-manual-range-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-manual-range-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-manual-range-tests COMMAND deneb-manual-range-tests)
    set_tests_properties(deneb-manual-range-tests PROPERTIES TIMEOUT 10)

    add_executable(deneb-material-flow-tests tests/test_material_flow.c)
    target_compile_options(deneb-material-flow-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-material-flow-tests PRIVATE deneb-printsvc-core)
    add_test(NAME deneb-material-flow-tests COMMAND deneb-material-flow-tests
        "${CMAKE_SOURCE_DIR}/macros")
    set_tests_properties(deneb-material-flow-tests PROPERTIES TIMEOUT 5)

    add_executable(deneb-heat-limit-tests tests/test_heat_limit.c)
    target_compile_options(deneb-heat-limit-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-heat-limit-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-heat-limit-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-heat-limit-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-heat-limit-tests COMMAND deneb-heat-limit-tests)
    set_tests_properties(deneb-heat-limit-tests PROPERTIES TIMEOUT 10)

    add_executable(deneb-startup-heat-tests tests/test_startup_heat.c)
    target_compile_options(deneb-startup-heat-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-startup-heat-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=deneb_pending_job_file_state_default")
    add_test(NAME deneb-startup-heat-tests COMMAND deneb-startup-heat-tests)
    set_tests_properties(deneb-startup-heat-tests PROPERTIES TIMEOUT 10)

    add_executable(deneb-lost-packet-tests tests/test_lost_packets.c)
    target_compile_options(deneb-lost-packet-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-lost-packet-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=deneb_pending_job_file_state_default")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-lost-packet-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-lost-packet-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-lost-packet-tests COMMAND deneb-lost-packet-tests)
    set_tests_properties(deneb-lost-packet-tests PROPERTIES TIMEOUT 120)

    add_executable(deneb-controller-stopped-tests tests/test_controller_stopped.c)
    target_compile_options(deneb-controller-stopped-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-controller-stopped-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=deneb_pending_job_file_state_default")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-controller-stopped-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-controller-stopped-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-controller-stopped-tests COMMAND deneb-controller-stopped-tests)
    set_tests_properties(deneb-controller-stopped-tests PROPERTIES TIMEOUT 120)

    add_executable(deneb-restart-guard-tests tests/test_restart_guard.c src/command_dispatch.c)
    target_compile_definitions(deneb-restart-guard-tests PRIVATE DENEB_MAINTENANCE_LOCK="maintenance.lock")
    target_compile_options(deneb-restart-guard-tests PRIVATE -UNDEBUG)
    target_link_options(deneb-restart-guard-tests PRIVATE -Wl,--wrap=deneb_pending_job_file_state_default)
    target_link_libraries(deneb-restart-guard-tests PRIVATE deneb-printsvc-core)
    add_test(NAME deneb-restart-guard-tests COMMAND deneb-restart-guard-tests)
    set_tests_properties(deneb-restart-guard-tests PROPERTIES TIMEOUT 5)

    add_executable(deneb-manual-heat-tests tests/test_manual_heat.c)
    target_compile_options(deneb-manual-heat-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-manual-heat-tests PRIVATE deneb-printsvc-core m
        "-Wl,--wrap=clock_gettime" "-Wl,--wrap=deneb_serial_write_all")
    if(DENEB_IMAGE_STORAGE)
        target_sources(deneb-manual-heat-tests PRIVATE tests/job_storage_fixture.c)
        target_link_options(deneb-manual-heat-tests PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endif()
    add_test(NAME deneb-manual-heat-tests COMMAND deneb-manual-heat-tests)
    # Hours of simulated time take 4 to 7 seconds of processor time.
    set_tests_properties(deneb-manual-heat-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-connect-contract-tests tests/test_connect_contract.c)
    target_link_libraries(deneb-connect-contract-tests PRIVATE deneb-printsvc-core)
    add_test(NAME deneb-connect-contract-tests COMMAND deneb-connect-contract-tests)
    add_test(NAME deneb-connect-inventory
        COMMAND awk -f check-inventory.awk
            "${CMAKE_SOURCE_DIR}/../docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md"
            commands.tsv responses.tsv packets.tsv)
    add_test(NAME deneb-connect-mutations
        COMMAND sh check-mutations.sh "$<TARGET_FILE:deneb-connect-contract-tests>"
            "${CMAKE_SOURCE_DIR}/../docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md")
    set_tests_properties(deneb-connect-contract-tests deneb-connect-inventory
        deneb-connect-mutations
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/connect-v1")

    add_executable(deneb-diagnostics-rotation-tests
        tests/test_diagnostics_rotation.c
        src/diagnostics_log.c
    )
    target_compile_definitions(deneb-diagnostics-rotation-tests PRIVATE
        DENEB_PRINTSVC_DIAGNOSTIC_LOG="primary/printsvc.log"
        DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK="fallback/printsvc.log"
    )
    target_link_libraries(deneb-diagnostics-rotation-tests PRIVATE
        deneb-printsvc-core -Wl,--wrap=clock_gettime -Wl,--wrap=pread -Wl,--wrap=pwrite)
    add_test(NAME deneb-diagnostics-rotation-tests COMMAND deneb-diagnostics-rotation-tests)

    foreach(t deneb-diagnostics-sd-tests deneb-storage-session-tests)
        add_executable(${t} tests/test_diagnostics_sd.c src/diagnostics_sd.c src/diagnostics_log.c)
        target_compile_definitions(${t} PRIVATE DENEB_IMAGE_STORAGE DENEB_PRINTSVC_SD_LOG
            DENEB_PRINTSVC_DIAGNOSTIC_LOG="internal.log"
            DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK="fallback.log")
        target_include_directories(${t} PRIVATE src ../common/print)
        target_compile_options(${t} PRIVATE -UNDEBUG)
        target_link_libraries(${t} PRIVATE -Wl,--wrap=deneb_sd_acquire_action
            -Wl,--wrap=deneb_sd_lease_current -Wl,--wrap=deneb_sd_log_partition_current
            -Wl,--wrap=deneb_sd_release)
        add_test(NAME ${t} COMMAND ${t})
        set_tests_properties(${t} PROPERTIES TIMEOUT 10)
    endforeach()
    target_compile_definitions(deneb-diagnostics-sd-tests PRIVATE
        TEST_STOCK_HEX="${CMAKE_CURRENT_SOURCE_DIR}/../motion-controller/stock/cygnus-marlin.hex")
    # The exporter with the storage part that the image compiles.
    target_sources(deneb-diagnostics-sd-tests PRIVATE ../common/print/diagnostics_export.c)
    target_link_libraries(deneb-diagnostics-sd-tests PRIVATE deneb-printsvc-core pthread
        -Wl,--wrap=deneb_sd_pin_approval -Wl,--wrap=deneb_sd_approval_current
        -Wl,--wrap=clock_gettime -Wl,--wrap=sendmsg -Wl,--wrap=recvmsg -Wl,--wrap=nanosleep
        -Wl,--wrap=socketpair -Wl,--wrap=pthread_create -Wl,--wrap=deneb_motion_firmware_check_cache
        -Wl,--wrap=deneb_print_service_open_motion -Wl,--wrap=deneb_plate_restore)
    set_tests_properties(deneb-diagnostics-sd-tests PROPERTIES TIMEOUT 30)
    target_compile_definitions(deneb-storage-session-tests PRIVATE DENEB_STORAGE_SESSION)
    target_link_libraries(deneb-storage-session-tests PRIVATE
        -Wl,--wrap=fsync -Wl,--wrap=write -Wl,--wrap=pread -Wl,--wrap=pwrite
        -Wl,--wrap=renameat2)

    add_executable(deneb-storage-tests tests/test_sd_card.c
        src/job_check.c src/job_control.c src/service.c src/service_context.c)
    target_compile_definitions(deneb-storage-tests PRIVATE DENEB_IMAGE_STORAGE)
    target_compile_options(deneb-storage-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-storage-tests PRIVATE deneb-printsvc-core
        -Wl,--wrap=deneb_print_job_file_clear_active_thumbnail -Wl,--wrap=pread)
    add_test(NAME deneb-storage-tests COMMAND deneb-storage-tests)
    set_tests_properties(deneb-storage-tests PROPERTIES TIMEOUT 60)

    add_executable(deneb-motion-firmware-verify-fsync-probe
        src/motion_firmware_verify.c
        tests/wrap_fsync.c
    )
    target_compile_definitions(deneb-motion-firmware-verify-fsync-probe PRIVATE
        DENEB_MOTION_FW_CACHE="./receipt-dir/motion-controller-firmware.sha256"
    )
    target_link_libraries(deneb-motion-firmware-verify-fsync-probe PRIVATE -Wl,--wrap=fsync)

    add_executable(deneb-avr-probe src/motion_firmware_verify.c)
    target_compile_definitions(deneb-avr-probe PRIVATE DENEB_AVR_PROBE_ONLY)
    # Test only. Bind the reset and serial device checks to the inherited
    # pipe and pseudo-terminal, without opening a physical port.
    add_executable(deneb-avr-program-test-peer src/motion_firmware_verify.c
        ../common/print/sha256.c tests/wrap_avr_ioctl.c)
    target_link_libraries(deneb-avr-program-test-peer PRIVATE -Wl,--wrap=ioctl)
    target_include_directories(deneb-avr-program-test-peer PRIVATE ../common/print)
    target_compile_definitions(deneb-avr-program-test-peer PRIVATE DENEB_AVR_PROGRAM_STOCK
        DENEB_AVR_UART_PATH="/proc/self/fd/0" DENEB_AVR_RESET_PATH="/proc/self/fd/4")
    add_executable(deneb-avr-installed-test-peer src/motion_firmware_verify.c
        ../common/print/sha256.c tests/wrap_avr_ioctl.c tests/wrap_fsync.c)
    target_link_libraries(deneb-avr-installed-test-peer PRIVATE
        -Wl,--wrap=ioctl -Wl,--wrap=fsync -Wl,--wrap=geteuid)
    target_include_directories(deneb-avr-installed-test-peer PRIVATE ../common/print)
    target_compile_definitions(deneb-avr-installed-test-peer PRIVATE DENEB_AVR_VERIFY_INSTALLED
        DENEB_IMAGE_STORAGE DENEB_MOTION_FW_DIR="receipt-dir"
        DENEB_AVR_IMAGE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../motion-controller/stock/cygnus-marlin.hex"
        DENEB_AVR_UART_PATH="/proc/self/fd/0" DENEB_AVR_RESET_PATH="/proc/self/fd/4")
    # The same peer with the option that only --controller-repair images set.
    add_executable(deneb-avr-repair-test-peer src/motion_firmware_verify.c
        ../common/print/sha256.c tests/wrap_avr_ioctl.c tests/wrap_fsync.c)
    target_link_libraries(deneb-avr-repair-test-peer PRIVATE
        -Wl,--wrap=ioctl -Wl,--wrap=fsync -Wl,--wrap=geteuid
        -Wl,--wrap=write -Wl,--wrap=renameat2)
    target_include_directories(deneb-avr-repair-test-peer PRIVATE ../common/print)
    target_compile_definitions(deneb-avr-repair-test-peer PRIVATE DENEB_CONTROLLER_REPAIR
        $<TARGET_PROPERTY:deneb-avr-installed-test-peer,COMPILE_DEFINITIONS>)
    add_executable(deneb-motion-firmware-verify-tests tests/test_motion_firmware_verify.c)
    target_link_libraries(deneb-motion-firmware-verify-tests PRIVATE deneb-printsvc-core)
    add_dependencies(deneb-motion-firmware-verify-tests
        deneb-motion-firmware-verify
        deneb-motion-firmware-verify-fsync-probe deneb-avr-probe deneb-avr-program-test-peer
        deneb-avr-installed-test-peer deneb-avr-repair-test-peer)
    add_test(NAME deneb-motion-firmware-verify-tests
        COMMAND deneb-motion-firmware-verify-tests
                "$<TARGET_FILE:deneb-motion-firmware-verify>"
                "$<TARGET_FILE:deneb-motion-firmware-verify-fsync-probe>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../motion-controller/stock/cygnus-marlin.hex"
                "$<TARGET_FILE:deneb-avr-probe>"
                "$<TARGET_FILE:deneb-avr-program-test-peer>"
                "$<TARGET_FILE:deneb-avr-installed-test-peer>")
    set_tests_properties(deneb-motion-firmware-verify-tests PROPERTIES TIMEOUT 45)
    add_test(NAME deneb-controller-repair-tests
        COMMAND deneb-motion-firmware-verify-tests --repair
                "$<TARGET_FILE:deneb-motion-firmware-verify>"
                "$<TARGET_FILE:deneb-avr-installed-test-peer>"
                "$<TARGET_FILE:deneb-avr-repair-test-peer>"
                "${CMAKE_CURRENT_SOURCE_DIR}/../motion-controller/stock/cygnus-marlin.hex")
    set_tests_properties(deneb-controller-repair-tests PROPERTIES TIMEOUT 120)
endif()

set(cli_test_binary deneb-printsvc)
if(DENEB_IMAGE_STORAGE AND BUILD_HOST_STUB AND NOT CMAKE_CROSSCOMPILING)
    # The legacy suite writes to arbitrary scratch paths. Keep that behavior
    # confined to fixtures. Card-bound records have dedicated image tests.
    # The job record follows the history file into the fixture build.
    add_library(deneb-path-fixtures OBJECT src/diagnostics_log.c
        ../common/print/print_history.c ../common/print/material_catalog.c
        ../common/print/print_record.c src/print_record_tracker.c)
    target_include_directories(deneb-path-fixtures PRIVATE src ../common/print)
    target_sources(deneb-printsvc-tests PRIVATE $<TARGET_OBJECTS:deneb-path-fixtures>)
    add_executable(deneb-cli-fixture src/main.c src/ipc_zmq.c)
    target_compile_definitions(deneb-cli-fixture PRIVATE DENEB_PRINTSVC_HOST_STUB)
    target_link_libraries(deneb-cli-fixture PRIVATE deneb-printsvc-core m pthread)
    set(cli_test_binary deneb-cli-fixture)
    target_link_options(deneb-reviewed-job-tests PRIVATE
        -Wl,--wrap=deneb_sd_acquire_ready -Wl,--wrap=deneb_sd_lease_current)
    foreach(fixture IN ITEMS deneb-printsvc-tests deneb-pause-park-tests
            deneb-reviewed-job-tests deneb-cli-fixture)
        target_sources(${fixture} PRIVATE tests/job_storage_fixture.c)
        target_link_options(${fixture} PRIVATE -Wl,--wrap=deneb_sd_acquire_action)
    endforeach()
endif()

find_program(SH_EXECUTABLE sh)
if(BUILD_HOST_STUB AND NOT CMAKE_CROSSCOMPILING)
    # Modern queue observations are for offline conformance only.
    add_executable(deneb-marlin-reply-tests tests/test_marlin_reply.c tools/marlin_reply.c)
    target_include_directories(deneb-marlin-reply-tests PRIVATE tools)
    target_compile_options(deneb-marlin-reply-tests PRIVATE -UNDEBUG)
    add_test(NAME deneb-marlin-reply-tests COMMAND deneb-marlin-reply-tests)

    add_executable(deneb-marlin-window-tests tests/test_marlin_window.c
        tools/marlin_window.c tools/marlin_reply.c)
    target_include_directories(deneb-marlin-window-tests PRIVATE tools)
    target_compile_options(deneb-marlin-window-tests PRIVATE -UNDEBUG)
    add_test(NAME deneb-marlin-window-tests COMMAND deneb-marlin-window-tests)

    # Keep this offline diagnostic out of the image and controller service.
    add_executable(deneb-slicer-preflight tools/slicer_preflight.c src/gcode_report.c
        src/gcode_rewrite.c)
    target_include_directories(deneb-slicer-preflight PRIVATE src ../common/print)
    add_executable(deneb-slicer-replay-tests tests/test_slicer_replay.c)
    target_compile_options(deneb-slicer-replay-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-slicer-replay-tests PRIVATE deneb-printsvc-core)
    add_test(NAME deneb-slicer-replay-tests COMMAND deneb-slicer-replay-tests)
    set_tests_properties(deneb-slicer-replay-tests PROPERTIES TIMEOUT 10)
    if(SH_EXECUTABLE)
        add_test(NAME deneb-slicer-preflight-tests COMMAND "${SH_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_slicer_preflight.sh"
            "$<TARGET_FILE:deneb-slicer-preflight>")
        set_tests_properties(deneb-slicer-preflight-tests PROPERTIES TIMEOUT 10)
        add_executable(deneb-slicer-preview-test tests/test_slicer_preview.c)
        target_link_libraries(deneb-slicer-preview-test PRIVATE deneb-printsvc-core)
        add_test(NAME deneb-slicer-profile-tests COMMAND "${SH_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_slicer_profiles.sh"
            "$<TARGET_FILE:deneb-slicer-preflight>"
            "${CMAKE_CURRENT_SOURCE_DIR}/../slicer-profiles"
            "$<TARGET_FILE:deneb-slicer-preview-test>")
        set_tests_properties(deneb-slicer-profile-tests PROPERTIES TIMEOUT 120)
    endif()
endif()
if(SH_EXECUTABLE)
    add_test(
        NAME deneb-printsvc-smoke-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-smoke-selftest.sh"
    )
    add_test(
        NAME deneb-printsvc-stability-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-stability.sh"
                --selftest
    )
    add_test(
        NAME deneb-printsvc-cli-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-cli-selftest.sh"
                "$<TARGET_FILE:${cli_test_binary}>"
    )
    # The job path must not depend on TMPDIR depth. Run the CLI selftest
    # under a TMPDIR longer than the 128-byte status file name. Each run
    # gets its own directory, so overlapping CTest runs do not collide.
    add_test(
        NAME deneb-printsvc-cli-selftest-deep-tmpdir
        COMMAND "${SH_EXECUTABLE}" -c
                "b=$(mktemp -d \"$3/cli-selftest-deep-tmpdir.XXXXXX\") || exit 1; d=\"$b/$(printf 'nested-%0130d' 0)\"; mkdir \"$d\" && TMPDIR=\"$d\" \"$0\" \"$1\" \"$2\"; rc=$?; rm -rf \"$b\"; exit $rc"
                "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-cli-selftest.sh"
                "$<TARGET_FILE:${cli_test_binary}>"
                "${CMAKE_CURRENT_BINARY_DIR}"
    )
    # Both binaries exercise the lifecycle code that clears the active
    # thumbnail in /tmp.
    set_tests_properties(deneb-printsvc-tests deneb-printsvc-cli-selftest
        deneb-printsvc-cli-selftest-deep-tmpdir
        PROPERTIES RESOURCE_LOCK deneb-active-thumbnail)
    # The stability selftest samples RSS by process name and can pick up
    # the CLI selftest's deneb-printsvc process.
    set_property(TEST deneb-printsvc-stability-selftest deneb-printsvc-cli-selftest
        deneb-printsvc-cli-selftest-deep-tmpdir
        APPEND PROPERTY RESOURCE_LOCK deneb-printsvc-rss)
    add_test(
        NAME deneb-printsvc-staged-install-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-staged-install-selftest.sh"
                "$<TARGET_FILE:${cli_test_binary}>"
    )
    set_tests_properties(deneb-printsvc-staged-install-selftest
        PROPERTIES RESOURCE_LOCK "deneb-active-thumbnail;deneb-printsvc-rss")
    add_test(
        NAME deneb-printsvc-init-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-init-selftest.sh"
    )
    add_test(
        NAME deneb-printsvc-depython-audit
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-native-audit.sh"
                --source
                "${CMAKE_SOURCE_DIR}/.."
    )
    add_test(
        NAME deneb-printsvc-native-audit-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-native-audit-selftest.sh"
    )
    add_test(
        NAME deneb-printsvc-integration-audit
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-integration-audit.sh"
                --source
                "${CMAKE_SOURCE_DIR}/.."
    )
    add_test(
        NAME deneb-printsvc-integration-audit-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-integration-audit-selftest.sh"
    )
    add_test(
        NAME deneb-printsvc-release-gate-selftest
        COMMAND "${SH_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/../tools/deneb-printsvc-release-gate-selftest.sh"
    )
else()
    message(WARNING "sh not found; deneb-printsvc shell selftests will not be registered with CTest.")
endif()
