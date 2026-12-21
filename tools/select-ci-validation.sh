#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

: "${EVENT_NAME:?EVENT_NAME must be set}"
: "${GITHUB_OUTPUT:?GITHUB_OUTPUT must be set}"
: "${GITHUB_STEP_SUMMARY:?GITHUB_STEP_SUMMARY must be set}"
: "${RUNNER_TEMP:?RUNNER_TEMP must be set}"

changed_files="${RUNNER_TEMP}/changed-files"
full_validation=false
diff_base=""

resolve_base_ref() {
    local ref=$1
    local commit=""
    if [[ -z "$ref" || "$ref" == -* || "$ref" == *[[:space:]]* ]]; then
        printf 'Invalid base_ref: %s\n' "$ref" >&2
        exit 1
    fi
    if ! git check-ref-format --allow-onelevel "$ref" >/dev/null 2>&1; then
        printf 'Invalid base_ref format: %s\n' "$ref" >&2
        exit 1
    fi
    if commit=$(git rev-parse --verify --quiet "${ref}^{commit}" 2>/dev/null); then
        :
    elif commit=$(git rev-parse --verify --quiet "refs/remotes/origin/${ref}^{commit}" 2>/dev/null); then
        :
    else
        git fetch --no-tags --filter=blob:none origin -- "${ref#origin/}" >/dev/null
        commit=$(git rev-parse --verify "FETCH_HEAD^{commit}")
    fi
    git merge-base "$commit" HEAD
}

if [[ "$EVENT_NAME" == "pull_request" ]]; then
    git diff --no-renames --name-only -z HEAD^1 HEAD > "$changed_files"
elif [[ "$EVENT_NAME" == "workflow_dispatch" && -n "${BASE_REF:-}" ]]; then
    diff_base=$(resolve_base_ref "$BASE_REF")
    git diff --no-renames --name-only -z "$diff_base" HEAD > "$changed_files"
else
    full_validation=true
fi

native_printsvc=false
native_ui=false
native_web=false
native_dfsvc=false
native_selftests=false
shell=false
bootstrap=false

script_dir=$(cd "$(dirname -- "$0")" && pwd)
get_started_paths_file=$script_dir/get-started-source-paths.txt
[ -f "$get_started_paths_file" ]
[ -s "$get_started_paths_file" ]

is_get_started_source() {
    local path=$1
    local spec
    while IFS= read -r spec || [ -n "$spec" ]; do
        case "$spec" in
            ''|'#'*)
                continue
                ;;
        esac
        case "$path" in
            "$spec"|"$spec"/*)
                return 0
                ;;
        esac
    done < "$get_started_paths_file"
    return 1
}

if [[ "$full_validation" == true ]]; then
    native_printsvc=true
    native_ui=true
    native_web=true
    native_dfsvc=true
    native_selftests=true
    shell=true
    bootstrap=true
    : > "$changed_files"
else
    while IFS= read -r -d '' path; do
        case "$path" in
            # Bootstrap host-package contract.
            docs/GETTING_STARTED.md|README.md) shell=true ;;
            # Site scripts are shellchecked by tools/check-shell-scripts.sh.
            website/*.sh) shell=true ;;
            website/*)
                ;;
            *.sh) shell=true ;;
            .github/workflows/ci.yml) shell=true; bootstrap=true ;;
            # The shell install checkers build and run these C rules, and the
            # image policy self-test compiles the install executor.
            common/print/install_file*|common/print/image_install*|common/print/sha256.[ch]|tools/install-file-check.c) shell=true ;;
            # tools/image-version-selftest.sh checks the host build name.
            common/deneb_version.cmake) shell=true ;;
            .github/workflows/cura-plugin.yml|.github/workflows/image.yml|.github/workflows/image-retarget.yml|.github/workflows/codeql.yml|image/*)
                shell=true
                ;;
        esac
        # Extensionless scripts such as init files are shell when their shebang is.
        if [[ "$shell" != true && -f "$path" ]] &&
           [[ -n "$(bash "$script_dir/check-shell-scripts.sh" --classify "$path")" ]]; then
            shell=true
        fi
        if is_get_started_source "$path"; then
            bootstrap=true
        fi
        # Native cmake/fixture work is selected per affected component closure.
        # Operator docs, UI markdown, policy scripts, the lane selectors, and
        # USB/bootstrap packaging do not need native builds.
        case "$path" in
            .github/workflows/ci.yml|common/lodepng/*|tools/ci-apt-install.sh|tools/native-dependency-pins.sh)
                native_printsvc=true
                native_ui=true
                native_web=true
                native_dfsvc=true
                native_selftests=true
                ;;
            common/*)
                native_printsvc=true
                native_ui=true
                native_web=true
                native_dfsvc=true
                ;;
            .gitmodules)
                native_ui=true
                native_selftests=true
                ;;
            printsvc/src/*)
                # web/CMakeLists.txt compiles printsvc/src pending-job and
                # print-control sources and includes printsvc/src headers.
                native_printsvc=true
                native_web=true
                ;;
            printsvc/init/*|printsvc/macros/*)
                native_printsvc=true
                native_selftests=true
                ;;
            printsvc/*)
                native_printsvc=true
                ;;
            slicer-profiles/*|motion-controller/stock/*|docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md)
                native_printsvc=true
                ;;
            ui/*.md)
                ;;
            ui/src/tls_fingerprint.[ch]|ui/src/backend_comm.[ch]|ui/src/ui_watch.h)
                # web/CMakeLists.txt compiles ui/src/tls_fingerprint.c and
                # web/tests/test_backend_rpc.c includes ui/src/backend_comm.c,
                # whose slow-command warning format comes from ui_watch.h.
                native_ui=true
                native_web=true
                ;;
            ui/src/drivers/touch_driver.h|ui/build-package.sh|ui/installer/*|ui/init/*|ui/lib/lvgl|ui/lib/lvgl/*)
                native_ui=true
                native_selftests=true
                ;;
            ui/*)
                native_ui=true
                ;;
            web/lighttpd.conf|web/init/*)
                native_web=true
                native_selftests=true
                ;;
            web/*)
                native_web=true
                ;;
            image/packages/deneb-web/files/*)
                # web/tests/test_image_{https,routes}.cjs and test_ram_preview.cjs read these files.
                native_web=true
                ;;
            dfsvc/init/*)
                native_dfsvc=true
                native_selftests=true
                ;;
            dfsvc/*)
                native_dfsvc=true
                ;;
            tools/ci-setup-bun.sh|tools/install-host-js.sh|tools/install-host-js-selftest.sh|tools/check-upstream-pins.sh)
                ;;
            tools/eslint/*|tools/eslint-web-selftest.sh|tools/check-shell-scripts.sh|tools/select-ci-validation.sh|tools/select-ci-validation-selftest.sh|tools/select-codeql-languages.sh|tools/select-codeql-languages-selftest.sh|tools/check-publication-boundary.sh|tools/check-markdown-links.sh|tools/build-get-started.sh|tools/ssh-bootstrap-patch-selftest.sh|tools/build-cura-plugin.sh|tools/inspect-cura-plugin-package.sh|tools/inspect-cura-plugin-package-selftest.sh|tools/get-started-source-paths.txt)
                ;;
            tools/setup-lvgl.sh)
                native_ui=true
                native_selftests=true
                ;;
            tools/setup-mbedtls.sh)
                native_dfsvc=true
                native_selftests=true
                ;;
            tools/deneb-printsvc-*)
                native_printsvc=true
                native_selftests=true
                ;;
            tools/*)
                native_selftests=true
                ;;
        esac
    done < "$changed_files"
fi

matrix_items=()
if [[ "$native_printsvc" == true ]]; then
    matrix_items+=('"printsvc"')
fi
if [[ "$native_ui" == true ]]; then
    matrix_items+=('"ui"')
fi
if [[ "$native_web" == true || "$native_dfsvc" == true ]]; then
    matrix_items+=('"web-dfsvc"')
fi

native_builds=false
native_builds_matrix='[]'
if [[ "${#matrix_items[@]}" -gt 0 ]]; then
    native_builds=true
    IFS=,
    native_builds_matrix="[${matrix_items[*]}]"
    unset IFS
fi

native=false
if [[ "$native_builds" == true || "$native_selftests" == true ]]; then
    native=true
fi

{
    printf 'native=%s\n' "$native"
    printf 'native_builds=%s\n' "$native_builds"
    printf 'native_builds_matrix=%s\n' "$native_builds_matrix"
    printf 'native_printsvc=%s\n' "$native_printsvc"
    printf 'native_ui=%s\n' "$native_ui"
    printf 'native_web=%s\n' "$native_web"
    printf 'native_dfsvc=%s\n' "$native_dfsvc"
    printf 'native_selftests=%s\n' "$native_selftests"
    printf 'shell=%s\n' "$shell"
    printf 'bootstrap=%s\n' "$bootstrap"
    printf 'diff_base=%s\n' "$diff_base"
} >> "$GITHUB_OUTPUT"
printf '%s\n' '### Validation selection' >> "$GITHUB_STEP_SUMMARY"
printf '%s\n' \
    "* Native lane: \`$native\` (builds: \`$native_builds_matrix\`, web: \`$native_web\`, dfsvc: \`$native_dfsvc\`, selftests: \`$native_selftests\`)" \
    "* Shell lane: \`$shell\`" \
    "* Bootstrap lane: \`$bootstrap\`" >> "$GITHUB_STEP_SUMMARY"
if [[ "$full_validation" == true ]]; then
    printf '%s\n' '* Changed files: full-validation fallback' >> "$GITHUB_STEP_SUMMARY"
else
    if [[ -n "$diff_base" ]]; then
        printf '%s\n' "* Diff base: \`$diff_base\` (from \`${BASE_REF}\`)" >> "$GITHUB_STEP_SUMMARY"
    fi
    printf '%s\n' '* Changed files:' >> "$GITHUB_STEP_SUMMARY"
    while IFS= read -r -d '' path; do
        printf "%s\n" "  * \`${path//\`/\\\`}\`" >> "$GITHUB_STEP_SUMMARY"
    done < "$changed_files"
fi
