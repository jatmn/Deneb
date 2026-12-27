# SPDX-License-Identifier: MPL-2.0
#
# Deneb Touchscreen UI - CMake Build System (LVGL v9)

cmake_minimum_required(VERSION 3.12)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    message(FATAL_ERROR
        "Visual Studio/MSVC generators are not supported for deneb-ui. "
        "Use the WSL/Linux host build or the MIPS musl release build instead."
    )
endif()

project(deneb-ui C)

if(MSVC)
    message(FATAL_ERROR
        "MSVC/Visual Studio builds are not supported for deneb-ui. "
        "Use the WSL/Linux host build or the MIPS musl release build instead."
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

# LVGL source
set(LVGL_DIR "${CMAKE_SOURCE_DIR}/lib/lvgl" CACHE PATH "LVGL source directory")
get_filename_component(LVGL_DIR "${LVGL_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

if(NOT EXISTS "${LVGL_DIR}/src")
    message(FATAL_ERROR
        "LVGL not found at ${LVGL_DIR}\n"
        "Run: git submodule update --init ui/lib/lvgl\n"
        "Or set -DLVGL_DIR=/path/to/lvgl"
    )
endif()

set(LODEPNG_DIR "${CMAKE_SOURCE_DIR}/../common/lodepng")

# LVGL v9 sources. Keep this intentionally narrow: compiling the entire LVGL
# tree pulls in every optional backend, codec, driver, and widget even when
# lv_conf.h disables them at preprocessor time.
set(LVGL_SOURCE_GLOBS
    "${LVGL_DIR}/src/*.c"
    "${LVGL_DIR}/src/core/*.c"
    "${LVGL_DIR}/src/display/*.c"
    "${LVGL_DIR}/src/draw/*.c"
    "${LVGL_DIR}/src/draw/convert/*.c"
    "${LVGL_DIR}/src/draw/sw/*.c"
    "${LVGL_DIR}/src/draw/sw/blend/*.c"
    "${LVGL_DIR}/src/font/lv_font.c"
    "${LVGL_DIR}/src/font/lv_font_montserrat_12.c"
    "${LVGL_DIR}/src/font/lv_font_montserrat_14.c"
    "${LVGL_DIR}/src/font/lv_font_montserrat_16.c"
    "${LVGL_DIR}/src/font/fmt_txt/*.c"
    "${LVGL_DIR}/src/fs/lv_fs.c"
    "${LVGL_DIR}/src/fs/lv_fs_posix.c"
    "${LVGL_DIR}/src/image/lv_bin_decoder.c"
    "${LVGL_DIR}/src/image/lv_image_decoder.c"
    "${LVGL_DIR}/src/image/lv_lodepng.c"
    "${LVGL_DIR}/src/indev/lv_indev.c"
    "${LVGL_DIR}/src/indev/lv_indev_scroll.c"
    "${LVGL_DIR}/src/layouts/lv_layout.c"
    "${LVGL_DIR}/src/layouts/flex/*.c"
    "${LVGL_DIR}/src/libs/qrcode/qrcodegen.c"
    "${LVGL_DIR}/src/logging/lv_log.c"
    "${LVGL_DIR}/src/misc/*.c"
    "${LVGL_DIR}/src/misc/cache/*.c"
    "${LVGL_DIR}/src/misc/cache/class/lv_cache_lru_rb.c"
    "${LVGL_DIR}/src/misc/cache/class/lv_cache_lru_ll.c"
    "${LVGL_DIR}/src/misc/cache/instance/lv_image_cache.c"
    "${LVGL_DIR}/src/misc/cache/instance/lv_image_header_cache.c"
    "${LVGL_DIR}/src/osal/lv_os.c"
    "${LVGL_DIR}/src/osal/lv_os_none.c"
    "${LVGL_DIR}/src/stdlib/*.c"
    "${LVGL_DIR}/src/stdlib/clib/*.c"
    "${LVGL_DIR}/src/themes/lv_theme.c"
    "${LVGL_DIR}/src/themes/default/*.c"
    "${LVGL_DIR}/src/tick/*.c"
    "${LVGL_DIR}/src/widgets/bar/*.c"
    "${LVGL_DIR}/src/widgets/button/*.c"
    "${LVGL_DIR}/src/widgets/canvas/*.c"
    "${LVGL_DIR}/src/widgets/image/*.c"
    "${LVGL_DIR}/src/widgets/label/*.c"
    "${LVGL_DIR}/src/widgets/qrcode/*.c"
    "${LVGL_DIR}/src/widgets/slider/*.c"
    "${LVGL_DIR}/src/widgets/switch/*.c"
)

set(LVGL_SOURCES)
foreach(pattern IN LISTS LVGL_SOURCE_GLOBS)
    file(GLOB matched_sources "${pattern}")
    list(APPEND LVGL_SOURCES ${matched_sources})
endforeach()
list(REMOVE_DUPLICATES LVGL_SOURCES)

# Apply the v9.6 fixes to copies of the sources used by the pinned build.
# A custom LVGL checkout can target a different revision.
get_filename_component(LVGL_SELECTED_REAL "${LVGL_DIR}" REALPATH)
get_filename_component(LVGL_PINNED_REAL "${CMAKE_CURRENT_SOURCE_DIR}/lib/lvgl" REALPATH)
if(LVGL_SELECTED_REAL STREQUAL LVGL_PINNED_REAL)
    find_program(LVGL_PATCH_PROGRAM NAMES patch NO_CMAKE_FIND_ROOT_PATH)
    if(NOT LVGL_PATCH_PROGRAM)
        message(FATAL_ERROR "The host patch utility is required to build with Deneb's pinned LVGL sources.")
    endif()
    set(LVGL_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/lvgl-v9.6-code-scanning.patch")
    set(LVGL_PATCH_INPUT "${CMAKE_CURRENT_BINARY_DIR}/lvgl-patch-input")
    set(LVGL_PATCH_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lvgl-patched")
    set(LVGL_PATCH_SOURCES
        src/core/lv_refr.c
        src/draw/lv_draw_buf.c
        src/draw/sw/lv_draw_sw_arc.c
        src/draw/sw/lv_draw_sw_box_shadow.c
        src/draw/sw/lv_draw_sw_img.c
        src/fs/lv_fs.c
        src/misc/lv_array.c
        src/misc/lv_text.c
        src/stdlib/clib/lv_string_clib.c
        src/themes/default/lv_theme_default.c
    )
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LVGL_PATCH}")
    foreach(source IN LISTS LVGL_PATCH_SOURCES)
        set(original "${LVGL_DIR}/${source}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
        file(READ "${original}" contents)
        string(REPLACE "\r\n" "\n" contents "${contents}")
        file(WRITE "${LVGL_PATCH_INPUT}/${source}" "${contents}")
    endforeach()
    # Apply the patch to the staged files with exact context matching.
    execute_process(
        COMMAND "${LVGL_PATCH_PROGRAM}" -f -F 0 -p1 -i "${LVGL_PATCH}"
        WORKING_DIRECTORY "${LVGL_PATCH_INPUT}"
        RESULT_VARIABLE LVGL_PATCH_RESULT
        OUTPUT_VARIABLE LVGL_PATCH_LOG
        ERROR_VARIABLE LVGL_PATCH_LOG
    )
    if(NOT LVGL_PATCH_RESULT STREQUAL "0")
        message(FATAL_ERROR "Could not apply the Deneb LVGL patch: ${LVGL_PATCH_LOG}")
    endif()
    foreach(source IN LISTS LVGL_PATCH_SOURCES)
        set(original "${LVGL_DIR}/${source}")
        set(patched "${LVGL_PATCH_OUTPUT}/${source}")
        configure_file("${LVGL_PATCH_INPUT}/${source}" "${patched}" COPYONLY)
        get_filename_component(original_dir "${original}" DIRECTORY)
        set_source_files_properties("${patched}" PROPERTIES INCLUDE_DIRECTORIES "${original_dir}")
        list(REMOVE_ITEM LVGL_SOURCES "${original}")
        list(APPEND LVGL_SOURCES "${patched}")
    endforeach()
endif()

# Let a failed rounded-border mask allocation reach LVGL's recovery branch.
# Keep the pinned checkout clean and leave other assertions enabled.
set(LVGL_BORDER_SOURCE "${LVGL_DIR}/src/draw/sw/lv_draw_sw_border.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LVGL_BORDER_SOURCE}")
file(READ "${LVGL_BORDER_SOURCE}" LVGL_BORDER_TEXT)
string(REPLACE "\r\n" "\n" LVGL_BORDER_TEXT "${LVGL_BORDER_TEXT}")
string(REPLACE "    LV_ASSERT_MALLOC(mask_buf);\n    if(!mask_buf) {"
               "    if(!mask_buf) {"
       LVGL_BORDER_FIXED "${LVGL_BORDER_TEXT}")
if(NOT LVGL_BORDER_FIXED STREQUAL LVGL_BORDER_TEXT)
    set(LVGL_BORDER_COPY "${CMAKE_CURRENT_BINARY_DIR}/lv_draw_sw_border.c")
    file(GENERATE OUTPUT "${LVGL_BORDER_COPY}" CONTENT "${LVGL_BORDER_FIXED}")
    list(REMOVE_ITEM LVGL_SOURCES "${LVGL_BORDER_SOURCE}")
    list(APPEND LVGL_SOURCES "${LVGL_BORDER_COPY}")
    set_source_files_properties("${LVGL_BORDER_COPY}" PROPERTIES
        INCLUDE_DIRECTORIES "${LVGL_DIR}/src/draw/sw")
endif()

# The LVGL adapter includes its bundled header by relative path.
set_source_files_properties(
    "${LVGL_DIR}/src/image/lv_lodepng.c"
    PROPERTIES COMPILE_OPTIONS "-include;${LODEPNG_DIR}/lodepng.h"
)
set_source_files_properties(
    "${LODEPNG_DIR}/lodepng.c"
    PROPERTIES COMPILE_DEFINITIONS DENEB_LODEPNG_LVGL
)

list(REMOVE_ITEM LVGL_SOURCES
    "${LVGL_DIR}/src/core/lv_obj_id_builtin.c"
    "${LVGL_DIR}/src/core/lv_obj_property.c"
    "${LVGL_DIR}/src/draw/lv_draw_3d.c"
    "${LVGL_DIR}/src/draw/lv_draw_triangle.c"
    "${LVGL_DIR}/src/draw/lv_draw_vector.c"
)

if(NOT WIN32)
    # lv_conf.h enables LV_USE_EVDEV, and lv_init.c calls lv_evdev_deinit()
    # even when Deneb's own touch driver is stubbed for host testing.
    list(APPEND LVGL_SOURCES
        "${LVGL_DIR}/src/drivers/evdev/lv_evdev.c"
    )
endif()

list(LENGTH LVGL_SOURCES LVGL_SOURCE_COUNT)

# Option: use stub backend (no ZMQ dependency) for host/testing builds
option(BACKEND_COMM_STUB "Use stub backend (no ZMQ)" OFF)
option(DENEB_RAM_PREVIEW "Interactive RAM menus with status-only controller access" OFF)
option(DENEB_STATUS_ONLY "RAM bring-up: show live status without printer controls or command IPC" OFF)
option(DENEB_IMAGE_BOOT "Show the Deneb splash and interactive first-run setup" OFF)
option(DENEB_SD_EXT4 "Experimental microSD executor for isolated Linux images" OFF)

# Platform-specific driver selection
if(WIN32 OR MINGW OR MSYS OR BACKEND_COMM_STUB)
    if(DENEB_SD_EXT4)
        message(FATAL_ERROR "DENEB_SD_EXT4 requires a live controller backend")
    endif()
    set(DRIVER_SOURCES
        src/drivers/fb_driver_stub.c
        src/drivers/touch_driver_stub.c
    )
    add_definitions(-DBACKEND_COMM_STUB)
    message(STATUS "Using stub drivers and backend")
else()
    set(DRIVER_SOURCES
        src/drivers/fb_driver.c
        src/drivers/touch_driver.c
    )
    message(STATUS "Using real Linux drivers")
endif()

# Deneb UI sources
set(DENEB_SOURCES
    src/main.c
    src/app_fonts.c
    src/locale.c
    src/screen_mgr.c
    src/backend_comm.c
    src/net_utils.c
    src/wifi_setup.c
    src/eth_setup.c
    src/tls_fingerprint.c
    src/screens/screen_home.c
    src/screens/screen_status.c
    src/assets/deneb_logo_116.c
    src/assets/ic_nozzle_16.c
    src/assets/ic_bed_16.c
    src/screens/screen_print.c
    src/screens/screen_print_conflict.c
    src/screens/screen_notice.c
    src/screens/screen_plate.c
    src/screens/screen_maintenance.c
    src/screens/screen_material.c
    src/screens/screen_set_material.c
    src/screens/screen_settings.c
    src/screens/screen_language.c
    ../common/print/settings_store.c
    src/screens/screen_network.c
    src/screens/screen_diagnostics.c
    src/screens/screen_level.c
    src/screens/screen_frame_lighting.c
    src/screens/screen_nozzle_size.c
    src/screens/screen_digital_factory.c
    src/screens/screen_about.c
    src/screens/screen_jog.c
    src/screens/screen_temp.c
    src/screens/screen_error.c
    src/fonts/deneb_font_i18n_12.c
    src/fonts/deneb_font_i18n_14.c
    src/fonts/deneb_font_i18n_16.c
    ../common/print/background_action.c
    ../common/print/buildplate_level.c
    ../common/print/command_format.c
    ../common/print/print_job_review.c
    ../common/print/sha256.c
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
    ../common/print/printer_name_watch.c
    ../common/print/print_backend_route.c
    ../common/print/pending_job_dispatch.c
    ../common/print/pending_job_file.c
    ../common/print/print_action_rules.c
    ../common/print/print_history.c
    ../common/print/print_record.c
    ../common/print/record_file.c
    ../common/print/update_notice.c
    ../common/print/print_action_dispatch.c
    ../common/print/print_job_file.c
    ../common/print/print_profile.c
    ../common/print/print_state_rules.c
    ../common/print/print_string.c
    ../common/print/print_timing_rules.c
    ../common/print/status_payload.c
    ../common/print/status_state.c
    ../common/print/system_language.c
    ${DRIVER_SOURCES}
)

set(DENEB_UI_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/config       # lv_conf.h
    ${CMAKE_SOURCE_DIR}/src          # project headers
    ${CMAKE_SOURCE_DIR}/../common/print
    ${LVGL_DIR}/src                  # LVGL internal headers
    ${LODEPNG_DIR}
    ${LVGL_DIR}/include              # LVGL v9 public headers
    ${LVGL_DIR}                      # lvgl.h
)

add_library(deneb-lvgl OBJECT ${LVGL_SOURCES} "${LODEPNG_DIR}/lodepng.c")
target_compile_definitions(deneb-lvgl PUBLIC LV_DISABLE_API_MAPPING LODEPNG_NO_COMPILE_ENCODER LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS)
target_include_directories(deneb-lvgl PRIVATE ${DENEB_UI_INCLUDE_DIRS})

option(DENEB_IMAGE_STORAGE "Require accepted microSD storage in the Deneb image" OFF)
if(DENEB_IMAGE_STORAGE)
    if(DENEB_STATUS_ONLY AND NOT DENEB_RAM_PREVIEW)
        list(APPEND DENEB_SOURCES src/screens/screen_image_maintenance.c)
    else()
        list(APPEND DENEB_SOURCES src/screens/screen_image_update.c src/screens/screen_image_reset.c
            ../common/print/install_file.c ../common/print/install_file_verify.c
            ../common/print/install_file_usign.c)
        # The installed image offers installation from a private copy. No
        # image defines DENEB_IMAGE_INSTALL, so none has the executor.
        if(NOT DENEB_RAM_PREVIEW)
            list(APPEND DENEB_SOURCES src/screens/screen_image_install.c ../common/print/image_install.c)
        endif()
    endif()
else()
    list(APPEND DENEB_SOURCES src/screens/screen_update.c src/screens/screen_factory_reset.c)
endif()

add_executable(deneb-ui ${DENEB_SOURCES})
if(BACKEND_COMM_STUB)
    # Never use a print thumbnail from the host for a catalog example.
    target_compile_definitions(deneb-ui PRIVATE DENEB_ACTIVE_THUMB_PATH="/dev/null/thumbnail")
endif()
if(DENEB_STATUS_ONLY)
    target_compile_definitions(deneb-ui PRIVATE DENEB_STATUS_ONLY)
    target_sources(deneb-ui PRIVATE src/ram_checks.c src/screens/screen_ram_checks.c)
endif()
target_include_directories(deneb-ui PRIVATE ${DENEB_UI_INCLUDE_DIRS})
target_link_libraries(deneb-ui PRIVATE deneb-lvgl m pthread)
# A call to a function the build leaves out, such as the USB export in the
# RAM preview, must fail to compile on older compilers too.
target_compile_options(deneb-ui PRIVATE -Werror=implicit-function-declaration)

if(DENEB_IMAGE_STORAGE)
    target_sources(deneb-ui PRIVATE ../common/print/sd_card.c)
    target_compile_definitions(deneb-ui PRIVATE DENEB_IMAGE_STORAGE)
endif()


option(DENEB_IMAGE_ADMIN "Installed image administration" OFF)
if(DENEB_SD_EXT4)
    if(NOT CMAKE_CROSSCOMPILING OR NOT DENEB_IMAGE_ADMIN OR DENEB_RAM_PREVIEW OR DENEB_STATUS_ONLY)
        message(FATAL_ERROR "The microSD executor requires a full cross-built administration image")
    endif()
    target_compile_definitions(deneb-ui PRIVATE DENEB_SD_EXT4)
endif()
# The owner has not named the release source or how its answer is trusted
# for public builds. Installed developer builds can opt in with --release-check.
option(DENEB_RELEASE_CHECK "Check for update button in Settings" OFF)
if(DENEB_RAM_PREVIEW)
    if(NOT DENEB_STATUS_ONLY OR NOT DENEB_IMAGE_ADMIN)
        message(FATAL_ERROR "RAM preview requires the monitor and interactive image settings")
    endif()
    target_compile_definitions(deneb-ui PRIVATE DENEB_RAM_PREVIEW)
else()
    target_sources(deneb-ui PRIVATE src/print_controls.c src/screens/screen_stop.c)
endif()
# The touchscreen owns USB mounting wherever it scans for image updates:
# the RAM preview and the installed image.
if(DENEB_IMAGE_STORAGE AND (NOT DENEB_STATUS_ONLY OR DENEB_RAM_PREVIEW))
    target_compile_definitions(deneb-ui PRIVATE DENEB_USB_MEDIA)
    target_sources(deneb-ui PRIVATE src/usb_media.c)
    # Network and material imports read through their own short read-only
    # mounts. The RAM preview has neither import.
    if(NOT DENEB_RAM_PREVIEW)
        target_sources(deneb-ui PRIVATE src/usb_import.c src/print_import.c ../common/print/saved_job.c)
    endif()
endif()
if(DENEB_IMAGE_ADMIN AND NOT DENEB_RAM_PREVIEW)
    target_sources(deneb-ui PRIVATE src/wifi_keyboard.c)
endif()
if(DENEB_IMAGE_ADMIN)
    if((DENEB_STATUS_ONLY AND NOT DENEB_RAM_PREVIEW) OR NOT DENEB_IMAGE_STORAGE OR NOT DENEB_IMAGE_BOOT)
        message(FATAL_ERROR "Administration requires the interactive image")
    endif()
    if(NOT DENEB_RAM_PREVIEW)
        target_sources(deneb-ui PRIVATE src/idle_display.c)
    endif()
    target_compile_definitions(deneb-ui PRIVATE DENEB_IMAGE_ADMIN)
    target_sources(deneb-ui PRIVATE src/screens/screen_admin.c ../common/print/admin_settings.c)
    if(NOT DENEB_RAM_PREVIEW)
        target_sources(deneb-ui PRIVATE src/screens/screen_sd_format.c src/screens/screen_web_pair.c
            src/usb_jobs.c ../common/print/web_pairing.c)
    endif()
    if(NOT CMAKE_CROSSCOMPILING)
        target_compile_definitions(deneb-ui PRIVATE DENEB_ADMIN_ROOT="/dev/null"
            DENEB_WEB_PAIR_PATH="/dev/null/web-pair")
    elseif(NOT DENEB_RAM_PREVIEW)
        target_compile_definitions(deneb-ui PRIVATE DENEB_WIFI_PROFILE)
        target_link_libraries(deneb-ui PRIVATE uci)
    endif()
endif()
if(DENEB_IMAGE_ADMIN AND NOT DENEB_STATUS_ONLY AND NOT BACKEND_COMM_STUB AND CMAKE_CROSSCOMPILING)
    target_sources(deneb-ui PRIVATE src/drivers/touch_sound.c)
    target_compile_definitions(deneb-ui PRIVATE DENEB_TOUCH_SOUND)
endif()
if(DENEB_RELEASE_CHECK)
    if(NOT DENEB_IMAGE_ADMIN OR DENEB_RAM_PREVIEW)
        message(FATAL_ERROR "The release check requires installed image administration")
    endif()
    target_compile_definitions(deneb-ui PRIVATE DENEB_RELEASE_CHECK)
    target_sources(deneb-ui PRIVATE ../common/print/release_check.c)
    if(NOT CMAKE_CROSSCOMPILING)
        target_compile_definitions(deneb-ui PRIVATE DENEB_RELEASE_CLIENT="/dev/null")
    endif()
endif()

if(DENEB_IMAGE_ADMIN AND NOT DENEB_STATUS_ONLY AND NOT BACKEND_COMM_STUB AND NOT WIN32)
    target_sources(deneb-ui PRIVATE src/ui_watchdog.c)
    target_compile_definitions(deneb-ui PRIVATE DENEB_UI_WATCHDOG)
endif()

if(DENEB_IMAGE_BOOT)
    target_compile_definitions(deneb-ui PRIVATE DENEB_IMAGE_BOOT)
    if(NOT DENEB_STATUS_ONLY OR DENEB_RAM_PREVIEW)
        if(NOT DENEB_IMAGE_STORAGE)
            message(FATAL_ERROR "Interactive setup requires DENEB_IMAGE_STORAGE")
        endif()
        target_sources(deneb-ui PRIVATE src/screens/screen_setup.c)
    endif()
endif()

if(BACKEND_COMM_STUB AND NOT WIN32 AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(deneb-touch-sound-tests tests/test_touch_sound.c)
        target_include_directories(deneb-touch-sound-tests PRIVATE src ../common/print)
        target_compile_options(deneb-touch-sound-tests PRIVATE -UNDEBUG)
        target_link_libraries(deneb-touch-sound-tests PRIVATE pthread)
        add_test(NAME deneb-touch-sound-tests COMMAND deneb-touch-sound-tests)
        set_tests_properties(deneb-touch-sound-tests PROPERTIES TIMEOUT 5)

        # Real touch driver and evdev reader; a pipe replaces the input device.
        add_executable(deneb-touch-dispatch-tests tests/test_touch_dispatch.c src/drivers/touch_driver.c)
        target_include_directories(deneb-touch-dispatch-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_compile_definitions(deneb-touch-dispatch-tests PRIVATE DENEB_TOUCH_SOUND)
        target_link_libraries(deneb-touch-dispatch-tests PRIVATE deneb-lvgl m pthread)
        target_link_options(deneb-touch-dispatch-tests PRIVATE -Wl,--wrap=open -Wl,--wrap=open64)
        add_test(NAME deneb-touch-dispatch-tests COMMAND deneb-touch-dispatch-tests)
        set_tests_properties(deneb-touch-dispatch-tests PROPERTIES TIMEOUT 5)
    endif()
    add_executable(deneb-material-browser-tests
        ../common/print/settings_store.c
        ../common/print/print_job_review.c ../common/print/sha256.c
        tests/test_material_browser.c ../common/print/material_catalog.c ../common/print/print_job_file.c
        ../common/print/print_profile.c ../common/print/print_state_rules.c)
    target_include_directories(deneb-material-browser-tests PRIVATE src ../common/print ../common/lodepng)
    target_compile_definitions(deneb-material-browser-tests PRIVATE
        DENEB_IMAGE_STORAGE DENEB_MATERIAL_CATALOG_DIR="profiles"
        DENEB_MATERIAL_CATALOG_NAME="profiles" DENEB_SETTINGS_UCI="./uci")
    target_compile_options(deneb-material-browser-tests PRIVATE -UNDEBUG -ffunction-sections -fno-builtin-realloc)
    target_link_options(deneb-material-browser-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=readdir
        -Wl,--wrap=realloc)
    add_test(NAME deneb-material-browser-tests COMMAND deneb-material-browser-tests)

    # The second build swaps the recorded UltiMaker identity for a synthetic
    # one, so the stock match path runs without any stock content.
    set(DENEB_SYNTHETIC_STOCK
        STOCK_ARCHIVE_SIZE=4096ULL
        STOCK_ARCHIVE_SHA256="12f953df3fbbe1355c804a2bb3ac1d9d22130138568b34d5385d4a5c26994036"
        STOCK_PAYLOAD_SIZE=4160ULL
        STOCK_PAYLOAD_SHA256="37526eae73ce4e99b2bde9d03debce8f82e5c456b341815fb9c322c15ea95f29")
    # The tests include install_file_verify.c and install_file_usign.c.
    foreach(install_test IN ITEMS deneb-install-file-tests deneb-install-file-stock-tests)
        add_executable(${install_test} tests/test_install_file.c ../common/print/sha256.c)
        target_include_directories(${install_test} PRIVATE ../common/print)
        add_test(NAME ${install_test} COMMAND ${install_test})
        set_tests_properties(${install_test} PROPERTIES TIMEOUT 30)
    endforeach()
    target_compile_definitions(deneb-install-file-stock-tests PRIVATE SYNTHETIC_STOCK ${DENEB_SYNTHETIC_STOCK})

    add_executable(deneb-touchscreen-motion-tests
        tests/test_motion_workflows.c
        ../common/print/buildplate_level.c
        ../common/print/gcode_command.c
        ../common/print/manual_motion.c
        ../common/print/material_workflow.c
        ../common/print/print_state_rules.c
        ../common/print/status_state.c)
    target_include_directories(deneb-touchscreen-motion-tests PRIVATE
        $<TARGET_PROPERTY:deneb-ui,INCLUDE_DIRECTORIES>)
    target_compile_definitions(deneb-touchscreen-motion-tests PRIVATE LV_DISABLE_API_MAPPING)
    target_compile_options(deneb-touchscreen-motion-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-touchscreen-motion-tests PRIVATE -Wl,--gc-sections)
    target_link_libraries(deneb-touchscreen-motion-tests PRIVATE m)
    add_test(NAME deneb-touchscreen-motion-tests COMMAND deneb-touchscreen-motion-tests)

    add_executable(deneb-storage-prompt-tests tests/test_storage_prompt.c src/locale.c
        tests/no_material_card.c ../common/print/print_job_review.c
        ../common/print/print_job_file.c ../common/print/print_state_rules.c ../common/print/print_string.c)
    target_include_directories(deneb-storage-prompt-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-storage-prompt-tests PRIVATE
        DENEB_IMAGE_STORAGE LV_DISABLE_API_MAPPING LOCALE_DIR="."
        DENEB_PRINT_JOB_USB_SCAN_DIR="usb" DENEB_PRINT_JOB_LOCAL_SCAN_DIR="local")
    target_compile_options(deneb-storage-prompt-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_libraries(deneb-storage-prompt-tests PRIVATE pthread)
    target_link_options(deneb-storage-prompt-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=readdir -Wl,--wrap=fstatat)
    add_test(NAME deneb-storage-prompt-tests COMMAND deneb-storage-prompt-tests)

    add_executable(deneb-notice-tests tests/test_notice.c src/screens/screen_notice.c
        src/screens/screen_plate.c
        ../common/print/print_record.c ../common/print/record_file.c
        ../common/print/update_notice.c ../common/print/status_state.c
        ../common/print/print_state_rules.c ../common/print/print_string.c
        src/app_fonts.c src/locale.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c
        src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-notice-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-notice-tests PRIVATE DENEB_IMAGE_BOOT
        DENEB_UPDATE_NOTICE_DIR="etc" DENEB_PRINT_RECORD_DIR="." LOCALE_DIR=".")
    target_compile_options(deneb-notice-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-notice-tests PRIVATE -Wl,--gc-sections)
    target_link_libraries(deneb-notice-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-notice-tests COMMAND deneb-notice-tests)

    add_executable(deneb-ui-loop-tests tests/test_main_loop.c)
    target_include_directories(deneb-ui-loop-tests PRIVATE
        $<TARGET_PROPERTY:deneb-ui,INCLUDE_DIRECTORIES>)
    target_compile_definitions(deneb-ui-loop-tests PRIVATE LV_DISABLE_API_MAPPING
        DENEB_IMAGE_BOOT DENEB_UI_WATCHDOG)
    target_compile_options(deneb-ui-loop-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-ui-loop-tests PRIVATE -Wl,--gc-sections)
    add_test(NAME deneb-ui-loop-tests COMMAND deneb-ui-loop-tests)
    set_tests_properties(deneb-ui-loop-tests PROPERTIES TIMEOUT 15)

    add_executable(deneb-ui-watchdog-tests tests/test_ui_watchdog.c)
    target_compile_definitions(deneb-ui-watchdog-tests PRIVATE DENEB_UI_WATCHDOG)
    target_link_libraries(deneb-ui-watchdog-tests PRIVATE pthread)
    add_test(NAME deneb-ui-watchdog-tests COMMAND deneb-ui-watchdog-tests)
    set_tests_properties(deneb-ui-watchdog-tests PROPERTIES TIMEOUT 15)

    add_executable(deneb-about-tests tests/test_about.c src/screens/screen_about.c
        ../common/print/printer_identity.c
        ../common/print/print_state_rules.c ../common/print/print_string.c
        src/app_fonts.c src/locale.c src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-about-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-about-tests PRIVATE DENEB_IMAGE_BOOT DENEB_IMAGE_ADMIN DENEB_RAM_PREVIEW
        DENEB_OS_RELEASE="openwrt_release" LOCALE_DIR="locales"
        DENEB_CLUSTER_UCI_CONFIG_DIR="." DENEB_CLUSTER_UCI_DELTA_DIR="."
        DENEB_CLUSTER_UCI_OVERRIDE_DIR=".")
    target_link_libraries(deneb-about-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-about-tests PRIVATE -Wl,--wrap=read,--wrap=popen,--wrap=pclose)
    add_test(NAME deneb-about-tests COMMAND deneb-about-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    add_executable(deneb-touch-settings-tests tests/test_touch_settings.c
        src/screens/screen_settings.c src/screen_mgr.c src/locale.c src/app_fonts.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        ../common/print/admin_settings.c ../common/print/background_action.c ../common/print/record_file.c)
    target_include_directories(deneb-touch-settings-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-touch-settings-tests PRIVATE DENEB_IMAGE_ADMIN DENEB_ADMIN_ROOT="."
        LOCALE_DIR="locales")
    target_link_libraries(deneb-touch-settings-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-touch-settings-tests PRIVATE -Wl,--wrap=deneb_touch_sound_set)
    add_test(NAME deneb-touch-settings-tests COMMAND deneb-touch-settings-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    set_tests_properties(deneb-touch-settings-tests PROPERTIES TIMEOUT 15)

    # The screens and the code that the Web API checks, in a private directory.
    add_executable(deneb-web-pair-tests tests/test_web_pair.c
        src/screens/screen_admin.c src/screens/screen_web_pair.c ../common/print/web_pairing.c
        src/screen_mgr.c src/locale.c src/app_fonts.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-web-pair-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-web-pair-tests PRIVATE DENEB_IMAGE_ADMIN DENEB_IMAGE_STORAGE
        DENEB_WEB_PAIR_PATH="web-pair" LOCALE_DIR="locales")
    target_link_libraries(deneb-web-pair-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-web-pair-tests PRIVATE -Wl,--wrap=clock_gettime -Wl,--wrap=getrandom)
    add_test(NAME deneb-web-pair-tests COMMAND deneb-web-pair-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    set_tests_properties(deneb-web-pair-tests PROPERTIES TIMEOUT 15)

    # The test includes locale.c to size its capacity fixture from the compiled table.
    add_executable(deneb-locale-tests tests/test_locale.c)
    target_include_directories(deneb-locale-tests PRIVATE src)
    target_compile_definitions(deneb-locale-tests PRIVATE LOCALE_DIR=".")
    add_test(NAME deneb-locale-tests
        COMMAND deneb-locale-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    # English written into the UI sources cannot be translated.
    add_executable(deneb-display-text-tests tests/test_display_text.c)
    target_include_directories(deneb-display-text-tests PRIVATE src)
    add_test(NAME deneb-display-text-tests
        COMMAND deneb-display-text-tests "${CMAKE_CURRENT_SOURCE_DIR}/src")

    add_executable(deneb-font-tests tests/test_fonts.c src/app_fonts.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c
        src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-font-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-font-tests PRIVATE LOCALE_DIR=".")
    target_link_libraries(deneb-font-tests PRIVATE deneb-lvgl m pthread)
    file(GLOB catalogs RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/locales"
        CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/locales/*.json")
    # locale_init uses embedded English. The font test checks every default directly.
    list(REMOVE_ITEM catalogs "en.json")
    # Glyphs that tools/render-touch-fonts.sh adds ahead of the catalogs.
    add_test(NAME deneb-font-tests COMMAND deneb-font-tests ${catalogs} --staged ../tests/font_staged_labels.json
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    # Fixture certificates in a temporary directory. No network and no
    # printer path is read.
    add_executable(deneb-tls-fingerprint-tests tests/test_tls_fingerprint.c
        src/tls_fingerprint.c ../common/print/sha256.c)
    target_include_directories(deneb-tls-fingerprint-tests PRIVATE src ../common/print)
    target_link_options(deneb-tls-fingerprint-tests PRIVATE -Wl,--wrap=read -Wl,--wrap=close)
    add_test(NAME deneb-tls-fingerprint-tests COMMAND deneb-tls-fingerprint-tests)
    set_tests_properties(deneb-tls-fingerprint-tests PROPERTIES TIMEOUT 10)

    foreach(network_test IN ITEMS deneb-network-locale-tests deneb-image-network-locale-tests
            deneb-installed-network-locale-tests)
        add_executable(${network_test}
            tests/test_network_locale.c src/locale.c src/wifi_setup.c src/eth_setup.c
            src/net_utils.c ../common/print/print_string.c src/usb_import.c
            ../common/print/printer_identity.c ../common/print/print_state_rules.c
            src/tls_fingerprint.c ../common/print/sha256.c)
        target_include_directories(${network_test} PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_compile_definitions(${network_test} PRIVATE LV_DISABLE_API_MAPPING LOCALE_DIR="."
            ETH_STAGE_DIR="."
            DENEB_CLUSTER_UCI_CONFIG_DIR="config"
            NETWORK_EXAMPLES="${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_options(${network_test} PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(${network_test} PRIVATE -Wl,--gc-sections
            -Wl,--wrap=system -Wl,--wrap=popen -Wl,--wrap=net_find_usb_config -Wl,--wrap=net_read_usb_config
            -Wl,--wrap=net_read_command -Wl,--wrap=gethostname -Wl,--wrap=sethostname
            -Wl,--wrap=locale_get -Wl,--wrap=locale_format_s -Wl,--wrap=locale_format_ss)
        target_link_libraries(${network_test} PRIVATE pthread)
        add_test(NAME ${network_test} COMMAND ${network_test})
        set_tests_properties(${network_test} PROPERTIES TIMEOUT 10)
    endforeach()
    target_compile_definitions(deneb-image-network-locale-tests PRIVATE DENEB_IMAGE_BOOT)
    target_compile_definitions(deneb-installed-network-locale-tests PRIVATE DENEB_IMAGE_BOOT DENEB_USB_MEDIA)

    add_executable(deneb-forget-wifi-tests tests/test_forget_wifi.c src/drivers/fb_driver_stub.c src/wifi_keyboard.c
        src/screen_mgr.c src/locale.c src/app_fonts.c src/screens/screen_network.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        src/net_utils.c src/wifi_setup.c src/eth_setup.c src/tls_fingerprint.c
        ../common/print/sha256.c ../common/print/print_string.c
        ../common/print/printer_identity.c ../common/print/print_state_rules.c
        ../common/print/admin_settings.c ../common/print/background_action.c ../common/print/record_file.c)
    target_include_directories(deneb-forget-wifi-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS} ../web/tests/fake-uci)
    target_compile_definitions(deneb-forget-wifi-tests PRIVATE DENEB_IMAGE_BOOT DENEB_IMAGE_ADMIN
        DENEB_WIFI_PROFILE DENEB_ADMIN_ROOT="." DENEB_WEB_TLS_DIR="." LOCALE_DIR=".")
    target_link_options(deneb-forget-wifi-tests PRIVATE -Wl,--wrap=net_read_command -Wl,--wrap=system
        -Wl,--wrap=deneb_wifi_client -Wl,--wrap=getifaddrs -Wl,--wrap=freeifaddrs)
    target_link_libraries(deneb-forget-wifi-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-forget-wifi-tests
        COMMAND deneb-forget-wifi-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    set_tests_properties(deneb-forget-wifi-tests PROPERTIES TIMEOUT 10)

    if(NOT DENEB_RAM_PREVIEW)
        add_executable(deneb-wifi-keyboard-tests tests/test_wifi_keyboard.c
            src/wifi_keyboard.c src/drivers/fb_driver_stub.c src/app_fonts.c
            src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c)
        target_include_directories(deneb-wifi-keyboard-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_link_options(deneb-wifi-keyboard-tests PRIVATE -Wl,--wrap=free -Wl,--wrap=lv_label_set_text)
        target_link_libraries(deneb-wifi-keyboard-tests PRIVATE deneb-lvgl m pthread)
        add_test(NAME deneb-wifi-keyboard-tests COMMAND deneb-wifi-keyboard-tests)
    endif()

    foreach(df_test IN ITEMS deneb-digital-factory-status-tests deneb-image-digital-factory-status-tests)
        add_executable(${df_test} tests/test_digital_factory_status.c src/locale.c)
        target_include_directories(${df_test} PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_link_libraries(${df_test} PRIVATE deneb-lvgl m pthread)
        target_link_options(${df_test} PRIVATE -Wl,--wrap=system)
        add_test(NAME ${df_test} COMMAND ${df_test})
        set_tests_properties(${df_test} PROPERTIES TIMEOUT 10)
    endforeach()
    target_compile_definitions(deneb-image-digital-factory-status-tests PRIVATE
        DENEB_IMAGE_BOOT DENEB_IMAGE_STORAGE DENEB_IMAGE_ADMIN)

    # Catalog examples on the screenshot renderer. The setup examples link no
    # microSD, wizard or marker owner: the test doubles abort if called.
    add_executable(deneb-home-status-tests tests/test_home_status.c
        src/screens/screen_digital_factory.c src/screens/screen_setup.c
        src/screen_mgr.c src/locale.c src/app_fonts.c
        src/drivers/fb_driver_stub.c src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        ../common/print/printer_name_watch.c)
    target_include_directories(deneb-home-status-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-home-status-tests PRIVATE DENEB_IMAGE_BOOT DENEB_IMAGE_STORAGE
        DENEB_IMAGE_ADMIN DENEB_PRINTER_NAME_CONFIG="ultimaker" DF_STATUS_FILE="report" DF_LOCK_DIR="lock"
        DENEB_SETUP_DIR="settings" DENEB_SETUP_LOCK="setup.lock" LOCALE_DIR=".")
    target_link_libraries(deneb-home-status-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-home-status-tests COMMAND deneb-home-status-tests)
    set_tests_properties(deneb-home-status-tests PROPERTIES TIMEOUT 10)

    add_executable(deneb-lvgl-png-tests tests/test_lodepng.c)
    target_include_directories(deneb-lvgl-png-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_link_libraries(deneb-lvgl-png-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-lvgl-png-tests COMMAND deneb-lvgl-png-tests)

    add_executable(deneb-transfer-header-tests tests/test_transfer_header.c
        src/app_fonts.c src/screen_mgr.c src/locale.c src/drivers/fb_driver_stub.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-transfer-header-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-transfer-header-tests PRIVATE DENEB_IMAGE_ADMIN LOCALE_DIR="."
        DENEB_DF_TRANSFER_FILE="${CMAKE_CURRENT_BINARY_DIR}/transfer-fixture")
    target_link_libraries(deneb-transfer-header-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-transfer-header-tests
        COMMAND deneb-transfer-header-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    add_executable(deneb-lvgl-compatibility-tests tests/test_lvgl_compatibility.c)
    target_include_directories(deneb-lvgl-compatibility-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_link_libraries(deneb-lvgl-compatibility-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-lvgl-compatibility-tests COMMAND deneb-lvgl-compatibility-tests)

    add_executable(deneb-lvgl-border-tests tests/test_border_allocation.c)
    target_include_directories(deneb-lvgl-border-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_link_libraries(deneb-lvgl-border-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-lvgl-border-tests PRIVATE -Wl,--wrap=lv_malloc)
    add_test(NAME deneb-lvgl-border-tests COMMAND deneb-lvgl-border-tests)
    set_tests_properties(deneb-lvgl-border-tests PROPERTIES TIMEOUT 5)

    add_executable(deneb-idle-display-tests tests/test_idle_display.c src/idle_display.c)
    target_include_directories(deneb-idle-display-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_link_libraries(deneb-idle-display-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-idle-display-tests COMMAND deneb-idle-display-tests)

    add_executable(deneb-framebuffer-tests tests/test_framebuffer.c src/drivers/fb_driver.c)
    target_compile_definitions(deneb-framebuffer-tests PRIVATE DENEB_IMAGE_BOOT)
    target_include_directories(deneb-framebuffer-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_link_libraries(deneb-framebuffer-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-framebuffer-tests PRIVATE
        -Wl,--wrap=open -Wl,--wrap=open64 -Wl,--wrap=ioctl
        -Wl,--wrap=mmap -Wl,--wrap=mmap64 -Wl,--wrap=msync -Wl,--wrap=munmap -Wl,--wrap=close)
    add_test(NAME deneb-framebuffer-tests COMMAND deneb-framebuffer-tests)

    add_executable(deneb-setup-tests
        tests/test_setup.c
        tests/test_image_maintenance.c
        src/screens/screen_image_install.c
        ../common/print/image_install.c
        ../common/print/install_file.c
        ../common/print/install_file_verify.c
        ../common/print/install_file_usign.c
        ../common/print/sha256.c
        ../common/print/settings_store.c
        ../common/print/release_check.c
        src/screens/screen_language.c
        src/screens/screen_nozzle_size.c
        src/screens/screen_frame_lighting.c
        ../common/print/frame_light.c
        ../common/print/gcode_command.c
        ../common/print/print_string.c
        ../common/print/print_profile.c
        ../common/print/print_state_rules.c
        ../common/print/system_language.c
        src/app_fonts.c
        src/screen_mgr.c
        src/locale.c
        src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c
        src/fonts/deneb_font_i18n_16.c
        ../common/print/background_action.c)
    target_include_directories(deneb-setup-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    # Keep the production save deadline. A frame-light save runs four uci
    # children, and a shorter deadline expires on a loaded CI runner.
    target_compile_definitions(deneb-setup-tests PRIVATE
        DENEB_IMAGE_BOOT DENEB_IMAGE_STORAGE DENEB_IMAGE_ADMIN DENEB_SETTINGS_UCI="./uci"
        DENEB_SETTINGS_TMPDIR="."
        DENEB_RESET_INPUT="reset-input"
        DENEB_RELEASE_CLIENT="./mock-release" DENEB_RELEASE_TIMEOUT_MS=500
        DENEB_SETUP_DIR="settings" DENEB_SETUP_LOCK="maintenance.lock" LOCALE_DIR="."
        DENEB_USIGN="./usign" DENEB_UPDATE_KEY="update-key.pub"
        ${DENEB_SYNTHETIC_STOCK})
    target_compile_options(deneb-setup-tests PRIVATE -ffunction-sections)
    target_link_options(deneb-setup-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=system
        -Wl,--wrap=fsync -Wl,--wrap=kill -Wl,--wrap=waitpid -Wl,--wrap=pread)
    target_link_libraries(deneb-setup-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-setup-tests COMMAND deneb-setup-tests)

    # Check for update: fixture replies only, no client and no network.
    add_executable(deneb-release-check-tests tests/test_release_check.c ../common/print/release_check.c)
    target_include_directories(deneb-release-check-tests PRIVATE ../common/print)
    add_test(NAME deneb-release-check-tests COMMAND deneb-release-check-tests)
    set_tests_properties(deneb-release-check-tests PROPERTIES TIMEOUT 5)

    # Both targets compile the steps and call them directly. Only the first
    # links them to the prompt and adds a controller fixture. The disabled
    # target compiles the prompt without an executor, as every image does.
    foreach(reset_test deneb-factory-reset-tests deneb-factory-reset-disabled-tests)
        add_executable(${reset_test} tests/test_factory_reset.c
            ../common/print/factory_reset.c ../common/print/admin_settings.c
            ../common/print/background_action.c
            src/app_fonts.c src/screen_mgr.c src/locale.c
            src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c
            src/fonts/deneb_font_i18n_16.c)
        target_include_directories(${reset_test} PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_compile_definitions(${reset_test} PRIVATE
            DENEB_IMAGE_STORAGE DENEB_ADMIN_ROOT="." DENEB_SD_ROOT="."
            DENEB_RESET_INPUT="reset-input" DENEB_SETUP_LOCK="./tmp/deneb-maintenance.lock"
            LOCALE_DIR=".")
        target_link_libraries(${reset_test} PRIVATE deneb-lvgl m pthread)
        target_link_options(${reset_test} PRIVATE -Wl,--wrap=fstatat)
        add_test(NAME ${reset_test} COMMAND ${reset_test})
    endforeach()
    target_compile_definitions(deneb-factory-reset-tests PRIVATE DENEB_RESET_CONTROLLER_FIXTURE)

    # The reformat prompt against a stub of the sd_card.c owner and a real
    # lock in a temporary directory. No card or block device is touched.
    add_executable(deneb-sd-format-tests tests/test_sd_format.c
        ../common/print/background_action.c
        src/app_fonts.c src/screen_mgr.c src/locale.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c
        src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-sd-format-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-sd-format-tests PRIVATE DENEB_IMAGE_STORAGE DENEB_IMAGE_ADMIN LOCALE_DIR=".")
    target_link_libraries(deneb-sd-format-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-sd-format-tests COMMAND deneb-sd-format-tests)
    set_tests_properties(deneb-sd-format-tests PROPERTIES TIMEOUT 30)
    add_test(NAME deneb-sd-format-rejects-stub
        COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}" -B sd-format-stub
            -DCMAKE_SYSTEM_NAME=Linux "-DLVGL_DIR=${LVGL_DIR}" -DBACKEND_COMM_STUB=ON
            -DDENEB_IMAGE_BOOT=ON -DDENEB_IMAGE_STORAGE=ON -DDENEB_IMAGE_ADMIN=ON -DDENEB_SD_EXT4=ON)
    set_tests_properties(deneb-sd-format-rejects-stub PROPERTIES
        PASS_REGULAR_EXPRESSION "CMake Error.*DENEB_SD_EXT4 requires a live controller backend")

    # The install flow on a simulated stick, with private storage in the
    # test directory. The test includes the scan and install screens and
    # image_install.c. Only the two recorder targets link the executor.
    # The disabled target builds the screen as every image does.
    foreach(install_test deneb-image-install-tests deneb-image-install-recovery-tests
                         deneb-image-install-disabled-tests)
        add_executable(${install_test} tests/test_image_install.c
            ../common/print/install_file.c ../common/print/install_file_verify.c
            ../common/print/install_file_usign.c ../common/print/sha256.c
            ../common/print/background_action.c
            src/app_fonts.c src/screen_mgr.c src/locale.c
            src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c
            src/fonts/deneb_font_i18n_16.c)
        target_include_directories(${install_test} PRIVATE ${DENEB_UI_INCLUDE_DIRS})
        target_compile_definitions(${install_test} PRIVATE
            DENEB_IMAGE_STORAGE DENEB_INSTALL_DIR="install" DENEB_INSTALL_MEMINFO="meminfo"
            DENEB_SETUP_LOCK="maintenance.lock" DENEB_VERSION_FILE="version"
            DENEB_USIGN="./usign" DENEB_UPDATE_KEY="update-key.pub" LOCALE_DIR="."
            ${DENEB_SYNTHETIC_STOCK})
        target_link_libraries(${install_test} PRIVATE deneb-lvgl m pthread)
        add_test(NAME ${install_test} COMMAND ${install_test} "${CMAKE_CURRENT_SOURCE_DIR}/locales")
        set_tests_properties(${install_test} PROPERTIES TIMEOUT 60)
    endforeach()
    foreach(recorder deneb-image-install-tests deneb-image-install-recovery-tests)
        target_compile_definitions(${recorder} PRIVATE DENEB_IMAGE_INSTALL DENEB_SYSUPGRADE="./sysupgrade")
    endforeach()
    target_compile_definitions(deneb-image-install-recovery-tests PRIVATE DENEB_IMAGE_INSTALL_RECOVERY)
    # Exercise the installed image's scan and copy subprocesses, including
    # the transfer of the drive ID and the private file identity.
    target_compile_definitions(deneb-image-install-disabled-tests PRIVATE DENEB_USB_MEDIA DENEB_IMAGE_ADMIN)

    add_executable(deneb-usb-tests tests/test_usb_media.c ../common/print/diagnostics_export.c
        ../common/print/diagnostics_log_extract.c ../common/print/material_catalog.c
        ../common/print/print_job_file.c ../common/print/print_profile.c
        ../common/print/print_state_rules.c)
    target_include_directories(deneb-usb-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-usb-tests PRIVATE DENEB_TEST_CMAKE="${CMAKE_COMMAND}")
    target_compile_options(deneb-usb-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-usb-tests PRIVATE -Wl,--gc-sections)
    target_link_libraries(deneb-usb-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-usb-tests COMMAND deneb-usb-tests)

    add_executable(deneb-usb-jobs-tests tests/test_usb_jobs.c src/usb_jobs.c src/print_import.c
        ../common/print/print_job_file.c ../common/print/print_job_review.c
        ../common/print/sha256.c ../common/print/print_state_rules.c
        ../common/print/print_string.c ../common/print/json_string.c ../common/print/json_field.c
        ../common/print/pending_job_file.c)
    target_include_directories(deneb-usb-jobs-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-usb-jobs-tests PRIVATE DENEB_IMAGE_ADMIN DENEB_TEST_CMAKE="${CMAKE_COMMAND}"
        DENEB_PRINT_JOB_LOCAL_SCAN_DIR="local" DENEB_PENDING_JOB_PATH="pending.json")
    target_compile_options(deneb-usb-jobs-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-usb-jobs-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=fstatvfs
        -Wl,--wrap=write -Wl,--wrap=fstatat)
    add_test(NAME deneb-usb-jobs-tests COMMAND deneb-usb-jobs-tests)
    set_tests_properties(deneb-usb-jobs-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-preview-tests tests/test_ram_preview.c src/screens/screen_admin.c
        src/screens/screen_set_material.c
        src/wifi_setup.c src/eth_setup.c src/tls_fingerprint.c
        src/screens/screen_home.c src/screens/screen_settings.c src/screens/screen_maintenance.c
        src/screens/screen_material.c src/screens/screen_network.c src/screens/screen_temp.c
        src/screens/screen_image_reset.c ../common/print/install_file.c
        ../common/print/install_file_verify.c ../common/print/install_file_usign.c
        src/assets/ic_nozzle_16.c src/assets/ic_bed_16.c
        ../common/print/print_job_file.c ../common/print/print_job_review.c
        ../common/print/sha256.c ../common/print/print_profile.c
        ../common/print/material_catalog.c ../common/print/print_state_rules.c
        ../common/print/print_string.c ../common/print/json_field.c
        src/app_fonts.c src/screen_mgr.c src/locale.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        ../common/print/background_action.c)
    target_include_directories(deneb-preview-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-preview-tests PRIVATE DENEB_RAM_PREVIEW DENEB_USB_MEDIA DENEB_STATUS_ONLY
        DENEB_IMAGE_ADMIN DENEB_IMAGE_BOOT DENEB_IMAGE_STORAGE
        DENEB_PRINT_JOB_USB_SCAN_DIR="usb"
        DENEB_MATERIAL_CATALOG_DIR="profiles" DENEB_MATERIAL_CATALOG_NAME="profiles"
        DENEB_SETUP_DIR="settings" DENEB_SETUP_LOCK="maintenance.lock" LOCALE_DIR="."
        DENEB_USIGN="./usign" DENEB_UPDATE_KEY="update-key.pub"
        DENEB_WEB_TLS_DIR="tls")
    target_compile_options(deneb-preview-tests PRIVATE -ffunction-sections -fdata-sections -fno-builtin-realloc)
    target_link_options(deneb-preview-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=readdir
        -Wl,--wrap=realloc
        -Wl,--wrap=pthread_create -Wl,--wrap=clock_gettime -Wl,--wrap=waitpid)
    target_link_libraries(deneb-preview-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-preview-tests
        COMMAND deneb-preview-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    add_executable(deneb-status-screen-tests
        tests/test_status_screen.c
        src/print_controls.c src/screens/screen_stop.c
        src/app_fonts.c
        src/screen_mgr.c
        src/locale.c
        src/assets/deneb_logo_116.c
        src/assets/ic_nozzle_16.c
        src/assets/ic_bed_16.c
        src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c
        src/fonts/deneb_font_i18n_16.c
        ../common/print/print_state_rules.c
        ../common/print/print_string.c)
    target_include_directories(deneb-status-screen-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-status-screen-tests PRIVATE
        DENEB_IMAGE_ADMIN DENEB_ACTIVITY_PATH="${CMAKE_CURRENT_BINARY_DIR}/status-activity"
        DENEB_ACTIVE_THUMB_PATH="${CMAKE_CURRENT_BINARY_DIR}/status-test-thumbnail.rgb565")
    target_link_libraries(deneb-status-screen-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-status-screen-tests COMMAND deneb-status-screen-tests)

    add_executable(deneb-status-only-tests $<TARGET_PROPERTY:deneb-status-screen-tests,SOURCES>)
    target_sources(deneb-status-only-tests PRIVATE src/ram_checks.c src/screens/screen_ram_checks.c)
    target_include_directories(deneb-status-only-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-status-only-tests PRIVATE DENEB_STATUS_ONLY
        DENEB_ACTIVE_THUMB_PATH="${CMAKE_CURRENT_BINARY_DIR}/status-only-thumbnail.rgb565")
    target_compile_options(deneb-status-only-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-status-only-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-status-only-tests COMMAND deneb-status-only-tests)

    foreach(status_test IN ITEMS deneb-status-screen-tests deneb-status-only-tests)
        target_compile_definitions(${status_test} PRIVATE LOCALE_DIR=".")
        target_link_options(${status_test} PRIVATE -Wl,--wrap=sendto)
        set_tests_properties(${status_test} PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    endforeach()

    add_executable(deneb-ram-check-tests
        tests/test_ram_checks.c src/ram_checks.c src/drivers/fb_driver_stub.c
        src/app_fonts.c src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c)
    target_include_directories(deneb-ram-check-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_options(deneb-ram-check-tests PRIVATE -UNDEBUG)
    target_link_libraries(deneb-ram-check-tests PRIVATE deneb-lvgl m pthread)
    target_link_options(deneb-ram-check-tests PRIVATE
        -Wl,--wrap=open -Wl,--wrap=open64 -Wl,--wrap=ioctl)
    target_compile_definitions(deneb-ram-check-tests PRIVATE LOCALE_DIR=".")
    add_test(NAME deneb-ram-check-tests
        COMMAND deneb-ram-check-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")

    target_sources(deneb-ram-check-tests PRIVATE
        ../common/print/print_state_rules.c ../common/print/print_string.c)
    foreach(test IN ITEMS deneb-status-only-tests deneb-ram-check-tests)
        target_sources(${test} PRIVATE ../common/print/status_state.c)
        target_compile_options(${test} PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(${test} PRIVATE -Wl,--gc-sections)
    endforeach()

    # The installed Set Material import, with the USB child replaced.
    add_executable(deneb-set-material-import-tests tests/test_set_material_import.c
        src/locale.c ../common/print/settings_store.c src/screen_mgr.c ../common/print/background_action.c
        ../common/print/material_catalog.c ../common/print/print_profile.c
        ../common/print/print_job_file.c ../common/print/print_job_review.c
        ../common/print/print_state_rules.c ../common/print/sha256.c)
    target_include_directories(deneb-set-material-import-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-set-material-import-tests PRIVATE
        DENEB_IMAGE_BOOT DENEB_IMAGE_STORAGE DENEB_USB_MEDIA LOCALE_DIR="."
        DENEB_SETUP_LOCK="maintenance.lock" DENEB_SETTINGS_TMPDIR="."
        DENEB_MATERIAL_CATALOG_DIR="profiles" DENEB_MATERIAL_CATALOG_NAME="profiles"
        DENEB_SETTINGS_UCI="./uci")
    target_compile_options(deneb-set-material-import-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-set-material-import-tests PRIVATE -Wl,--gc-sections)
    target_link_libraries(deneb-set-material-import-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-set-material-import-tests COMMAND deneb-set-material-import-tests)
    set_tests_properties(deneb-set-material-import-tests PROPERTIES TIMEOUT 20)

    add_executable(deneb-screen-presentation-tests
        ../common/print/print_job_review.c ../common/print/sha256.c
        ../common/print/diagnostics_export.c ../common/print/diagnostics_log_extract.c
        src/screens/screen_diagnostics.c src/usb_media.c
        src/print_import.c ../common/print/saved_job.c
        tests/test_screen_presentation.c tests/no_material_card.c
        src/print_controls.c src/screens/screen_stop.c
        src/locale.c
        src/screen_mgr.c
        src/screens/screen_language.c
        src/screens/screen_material.c src/screens/screen_set_material.c
        src/screens/screen_print.c
        src/screens/screen_print_conflict.c
        src/screens/screen_temp.c
        src/app_fonts.c src/fonts/deneb_font_i18n_12.c
        src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        src/assets/ic_nozzle_16.c src/assets/ic_bed_16.c
        ../common/print/print_profile.c
        ../common/print/material_catalog.c
        ../common/print/gcode_command.c
        ../common/print/json_field.c
        ../common/print/material_workflow.c
        ../common/print/pending_job_dispatch.c
        ../common/print/pending_job_file.c
        ../common/print/print_job_file.c
        ../common/print/print_state_rules.c
        ../common/print/print_string.c
        ../common/print/status_state.c
        ../common/print/system_language.c)
    target_compile_definitions(deneb-screen-presentation-tests PRIVATE DENEB_IMAGE_STORAGE DENEB_IMAGE_ADMIN DENEB_USB_MEDIA)
    target_include_directories(deneb-screen-presentation-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-screen-presentation-tests PRIVATE LOCALE_DIR="."
        DENEB_IMAGE_ADMIN DENEB_ACTIVITY_PATH="${CMAKE_CURRENT_BINARY_DIR}/presentation-activity"
        DENEB_PENDING_JOB_PATH="${CMAKE_CURRENT_BINARY_DIR}/presentation-pending.json")
    target_compile_options(deneb-screen-presentation-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-screen-presentation-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=system
        -Wl,--wrap=deneb_print_profile_read_loaded_material_guid
        -Wl,--wrap=deneb_print_profile_read_materials
        -Wl,--wrap=deneb_pending_job_file_finish_locked -Wl,--wrap=pthread_create
        -Wl,--wrap=deneb_print_profile_material_print_temp -Wl,--wrap=deneb_print_profile_material_full_name
        -Wl,--wrap=usb_media_publish -Wl,--wrap=usb_media_unpublish)
    target_link_libraries(deneb-screen-presentation-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-screen-presentation-tests
        COMMAND deneb-screen-presentation-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    # It waits a few seconds for lookups by real threads.
    set_tests_properties(deneb-screen-presentation-tests PROPERTIES TIMEOUT 30)

    add_executable(deneb-print-review-tests tests/test_print_review.c ../common/print/settings_store.c
        src/print_import.c src/app_fonts.c
        src/fonts/deneb_font_i18n_12.c src/fonts/deneb_font_i18n_14.c src/fonts/deneb_font_i18n_16.c
        src/locale.c src/screen_mgr.c src/screens/screen_print_conflict.c
        src/print_controls.c src/screens/screen_stop.c
        ../common/print/print_job_file.c ../common/print/print_job_review.c
        ../common/print/sha256.c ../common/print/print_profile.c
        ../common/print/material_catalog.c ../common/print/print_state_rules.c
        ../common/print/print_string.c ../common/print/json_field.c
        ../common/print/command_format.c ../common/print/pending_job_dispatch.c
        ../common/print/pending_job_file.c ../common/print/saved_job.c)
    target_include_directories(deneb-print-review-tests PRIVATE ${DENEB_UI_INCLUDE_DIRS})
    target_compile_definitions(deneb-print-review-tests PRIVATE LOCALE_DIR="." DENEB_IMAGE_STORAGE DENEB_USB_MEDIA
        DENEB_TEST_CMAKE="${CMAKE_COMMAND}"
        DENEB_PRINT_JOB_USB_SCAN_DIR="usb" DENEB_PRINT_JOB_LOCAL_SCAN_DIR="local"
        DENEB_MATERIAL_CATALOG_DIR="profiles" DENEB_MATERIAL_CATALOG_NAME="profiles"
        DENEB_SETTINGS_UCI="./uci" DENEB_SETTINGS_TMPDIR="."
        DENEB_PENDING_JOB_PATH="${CMAKE_CURRENT_BINARY_DIR}/print-review-pending.json")
    target_compile_options(deneb-print-review-tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(deneb-print-review-tests PRIVATE -Wl,--gc-sections -Wl,--wrap=fstatvfs
        -Wl,--wrap=fsync -Wl,--wrap=flock)
    target_link_libraries(deneb-print-review-tests PRIVATE deneb-lvgl m pthread)
    add_test(NAME deneb-print-review-tests COMMAND deneb-print-review-tests "${CMAKE_CURRENT_SOURCE_DIR}/locales")
    set_tests_properties(deneb-print-review-tests PROPERTIES TIMEOUT 60)
endif()

# Link ZMQ when not using stub
if(NOT BACKEND_COMM_STUB AND NOT WIN32)
    # Allow explicit ZMQ path (for cross-compilation)
    set(ZMQ_LIBRARY "" CACHE PATH "Path to libzmq.a")
    if(ZMQ_LIBRARY AND EXISTS "${ZMQ_LIBRARY}")
        target_link_libraries(deneb-ui PRIVATE ${ZMQ_LIBRARY} stdc++)
        # Also add include dir if specified
        set(ZMQ_INCLUDE_DIR "" CACHE PATH "Path to zmq.h")
        if(ZMQ_INCLUDE_DIR)
            target_include_directories(deneb-ui PRIVATE ${ZMQ_INCLUDE_DIR})
        endif()
        message(STATUS "Using explicit libzmq: ${ZMQ_LIBRARY}")
    else()
        find_library(ZMQ_LIB zmq)
        if(ZMQ_LIB)
            target_link_libraries(deneb-ui PRIVATE ${ZMQ_LIB})
            message(STATUS "Found libzmq: ${ZMQ_LIB}")
        else()
            find_library(ZMQ_LIB_STATIC libzmq.a PATHS /usr/lib /usr/local/lib /usr/lib/mipsel-linux-gnu)
            if(ZMQ_LIB_STATIC)
                target_link_libraries(deneb-ui PRIVATE ${ZMQ_LIB_STATIC})
                message(STATUS "Found static libzmq: ${ZMQ_LIB_STATIC}")
            else()
                message(WARNING "libzmq not found. Install libzmq-dev or pass -DZMQ_LIBRARY=/path/to/libzmq.a")
            endif()
        endif()
    endif()
endif()

# The catalog renderer as built above, run for each setup capture from its
# startup on. Calls into microSD, wizard or marker owners abort. CI runs
# these in the interactive build, which has the setup examples.
if(BACKEND_COMM_STUB AND DENEB_IMAGE_ADMIN AND NOT DENEB_STATUS_ONLY
        AND NOT WIN32 AND NOT CMAKE_CROSSCOMPILING)
    foreach(property SOURCES COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES LINK_LIBRARIES)
        get_target_property(ui_${property} deneb-ui ${property})
    endforeach()
    add_executable(deneb-setup-capture-tests ${ui_SOURCES} tests/setup_capture_guard.c)
    target_compile_definitions(deneb-setup-capture-tests PRIVATE ${ui_COMPILE_DEFINITIONS})
    target_compile_options(deneb-setup-capture-tests PRIVATE ${ui_COMPILE_OPTIONS})
    target_include_directories(deneb-setup-capture-tests PRIVATE ${ui_INCLUDE_DIRECTORIES})
    target_link_libraries(deneb-setup-capture-tests PRIVATE ${ui_LINK_LIBRARIES})
    target_link_options(deneb-setup-capture-tests PRIVATE
        -Wl,--wrap=deneb_sd_prepare -Wl,--wrap=deneb_sd_inspect
        -Wl,--wrap=deneb_sd_replacement_choices -Wl,--wrap=deneb_sd_offer_replacement
        -Wl,--wrap=deneb_sd_accept_replacement -Wl,--wrap=deneb_setup_begin
        -Wl,--wrap=deneb_reset_button_init -Wl,--wrap=deneb_background_action_share)
    foreach(capture setup-welcome setup-ready setup-card replace-card setup-network setup-unsaved)
        add_test(NAME deneb-setup-capture-${capture}
            COMMAND deneb-setup-capture-tests --lang en
                --screenshot-dir "${CMAKE_CURRENT_BINARY_DIR}/setup-captures"
                --screenshot-screen ${capture})
        set_tests_properties(deneb-setup-capture-${capture} PROPERTIES TIMEOUT 20)
    endforeach()
endif()

# The whole catalog of this build. A page that leaves height unused fails.
if(BACKEND_COMM_STUB AND NOT WIN32 AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME deneb-catalog-height
        COMMAND deneb-ui --lang en --screenshot-dir "${CMAKE_CURRENT_BINARY_DIR}/catalog-captures")
    set_tests_properties(deneb-catalog-height PROPERTIES TIMEOUT 60)
endif()

install(TARGETS deneb-ui DESTINATION /usr/bin)

message(STATUS "Deneb UI build configuration:")
message(STATUS "  Version:    ${GIT_VERSION}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  LVGL dir:   ${LVGL_DIR}")
message(STATUS "  LVGL srcs:  ${LVGL_SOURCE_COUNT}")
message(STATUS "  Platform:   ${CMAKE_SYSTEM_NAME}")
message(STATUS "  Compiler:   ${CMAKE_C_COMPILER}")
message(STATUS "  Stub mode:  ${BACKEND_COMM_STUB}")
