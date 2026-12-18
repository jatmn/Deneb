#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

: "${EVENT_NAME:?EVENT_NAME must be set}"
: "${GITHUB_OUTPUT:?GITHUB_OUTPUT must be set}"
: "${GITHUB_STEP_SUMMARY:?GITHUB_STEP_SUMMARY must be set}"
: "${RUNNER_TEMP:?RUNNER_TEMP must be set}"

changed_files="${RUNNER_TEMP}/changed-files"
full_validation=false

if [[ "$EVENT_NAME" == "pull_request" ]]; then
    git diff --no-renames --name-only -z HEAD^1 HEAD > "$changed_files"
else
    full_validation=true
fi

native=false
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
    native=true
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
            .github/workflows/cura-plugin.yml|.github/workflows/image.yml|image/*)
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
        # Native cmake/fixture work is for firmware trees and the tools those
        # steps execute. Operator docs, UI markdown, policy scripts, the lane
        # selector, and USB/bootstrap packaging do not need that lane.
        case "$path" in
            .github/workflows/ci.yml|.gitmodules|common/*|dfsvc/*|printsvc/*|slicer-profiles/*|web/*|UM2C_MODDING_CHECKLIST.md|docs/PRINTSVC_EVIDENCE_LEDGER.md|docs/PRINTSVC_INTEGRATION_AUDIT.md)
                native=true
                ;;
            ui/*.md)
                ;;
            ui/*)
                native=true
                ;;
            tools/ci-setup-bun.sh|tools/install-host-js.sh|tools/install-host-js-selftest.sh|tools/check-upstream-pins.sh)
                ;;
            tools/eslint/*|tools/eslint-web-selftest.sh|tools/check-shell-scripts.sh|tools/select-ci-validation.sh|tools/select-ci-validation-selftest.sh|tools/check-publication-boundary.sh|tools/check-markdown-links.sh|tools/build-get-started.sh|tools/ssh-bootstrap-patch-selftest.sh|tools/build-cura-plugin.sh|tools/inspect-cura-plugin-package.sh|tools/inspect-cura-plugin-package-selftest.sh|tools/get-started-source-paths.txt)
                ;;
            tools/*)
                native=true
                ;;
        esac
    done < "$changed_files"
fi

{
    printf 'native=%s\n' "$native"
    printf 'shell=%s\n' "$shell"
    printf 'bootstrap=%s\n' "$bootstrap"
} >> "$GITHUB_OUTPUT"
printf '%s\n' '### Validation selection' >> "$GITHUB_STEP_SUMMARY"
printf '%s\n' "* Native lane: \`$native\`" "* Shell lane: \`$shell\`" "* Bootstrap lane: \`$bootstrap\`" >> "$GITHUB_STEP_SUMMARY"
if [[ "$full_validation" == true ]]; then
    printf '%s\n' '* Changed files: full-validation fallback' >> "$GITHUB_STEP_SUMMARY"
else
    printf '%s\n' '* Changed files:' >> "$GITHUB_STEP_SUMMARY"
    while IFS= read -r -d '' path; do
        printf "%s\n" "  * \`${path//\`/\\\`}\`" >> "$GITHUB_STEP_SUMMARY"
    done < "$changed_files"
fi
