# SPDX-License-Identifier: MPL-2.0
# The version every Deneb program reports as DENEB_VERSION. Image builds
# pass -DGIT_VERSION with the image version from image/version.sh, which
# owns the grammar. Other builds are test builds: 0.0.0-test+COMMIT12, with
# .dirty when the checkout has changes. A release version never comes from
# Git here, so a host build cannot look like a release.
if(NOT GIT_VERSION)
    set(_deneb_commit unknown)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
        execute_process(
            COMMAND git describe --always --abbrev=12 --dirty=.dirty --exclude=*
            WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/..
            OUTPUT_VARIABLE _deneb_describe
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_deneb_describe MATCHES "^[0-9a-f]+(\\.dirty)?$")
            string(SUBSTRING "${_deneb_describe}" 0 12 _deneb_commit)
            if(_deneb_describe MATCHES "\\.dirty$")
                string(APPEND _deneb_commit ".dirty")
            endif()
        endif()
    endif()
    set(GIT_VERSION "0.0.0-test+${_deneb_commit}")
endif()
# The version is a C string literal. Refuse anything that could break it.
if(NOT GIT_VERSION MATCHES "^[0-9A-Za-z.+-]+$")
    message(FATAL_ERROR "GIT_VERSION must contain only letters, digits, '.', '+' and '-'")
endif()
