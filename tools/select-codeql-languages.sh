#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Select CodeQL languages from the changed files of a pull request so
# unrelated language builds and scans do not run on every PR. Push,
# schedule, and workflow_dispatch runs always scan all four languages.

set -euo pipefail

: "${EVENT_NAME:?EVENT_NAME must be set}"
: "${GITHUB_OUTPUT:?GITHUB_OUTPUT must be set}"
: "${GITHUB_STEP_SUMMARY:?GITHUB_STEP_SUMMARY must be set}"
: "${RUNNER_TEMP:?RUNNER_TEMP must be set}"

changed_files="${RUNNER_TEMP}/codeql-changed-files"
full_scan=false

if [[ "$EVENT_NAME" == "pull_request" ]]; then
    git diff --no-renames --name-only -z HEAD^1 HEAD > "$changed_files"
else
    full_scan=true
fi

c_cpp=false
javascript_typescript=false
python=false
actions=false

if [[ "$full_scan" == true ]]; then
    c_cpp=true
    javascript_typescript=true
    python=true
    actions=true
    : > "$changed_files"
else
    while IFS= read -r -d '' path; do
        [[ -n "$path" ]] || continue
        case "$path" in
            .github/workflows/codeql.yml|tools/select-codeql-languages.sh)
                c_cpp=true
                javascript_typescript=true
                python=true
                actions=true
                ;;
        esac
        # Sources compiled by CodeQL's manual C/C++ build step.
        case "$path" in
            common/*|.gitmodules|\
            ui/CMakeLists.txt|ui/cmake/*|ui/config/*|ui/src/*|ui/lib/lvgl|ui/lib/lvgl/*|\
            web/CMakeLists.txt|web/cmake/*|web/src/*|\
            printsvc/CMakeLists.txt|printsvc/cmake/*|printsvc/src/*|\
            dfsvc/CMakeLists.txt|dfsvc/cmake/*|dfsvc/src/*|\
            tools/png-to-rgb565.c|tools/build-get-started.sh|tools/setup-lvgl.sh|\
            tools/setup-mbedtls.sh|tools/native-dependency-pins.sh|tools/ci-apt-install.sh)
                c_cpp=true
                ;;
        esac
        # JavaScript/TypeScript sources and inline HTML script targets verified by CodeQL.
        case "$path" in
            *.js|*.jsx|*.ts|*.tsx|*.mjs|*.cjs|web/www/*.html|tools/eslint/*)
                javascript_typescript=true
                ;;
        esac
        case "$path" in
            *.py|cura/*)
                python=true
                ;;
        esac
        case "$path" in
            .github/workflows/*|.github/actions/*)
                actions=true
                ;;
        esac
    done < "$changed_files"
fi

lang_items=()
if [[ "$c_cpp" == true ]]; then
    lang_items+=('"c-cpp"')
fi
if [[ "$javascript_typescript" == true ]]; then
    lang_items+=('"javascript-typescript"')
fi
if [[ "$python" == true ]]; then
    lang_items+=('"python"')
fi
if [[ "$actions" == true ]]; then
    lang_items+=('"actions"')
fi

has_languages=false
languages='[]'
if [[ "${#lang_items[@]}" -gt 0 ]]; then
    has_languages=true
    IFS=,
    languages="[${lang_items[*]}]"
    unset IFS
fi

{
    printf 'has_languages=%s\n' "$has_languages"
    printf 'c_cpp=%s\n' "$c_cpp"
    printf 'javascript_typescript=%s\n' "$javascript_typescript"
    printf 'python=%s\n' "$python"
    printf 'actions=%s\n' "$actions"
    printf 'languages=%s\n' "$languages"
} >> "$GITHUB_OUTPUT"

printf '%s\n' '### CodeQL language selection' >> "$GITHUB_STEP_SUMMARY"
printf '%s\n' \
    "* C/C++: \`$c_cpp\`" \
    "* JavaScript/TypeScript: \`$javascript_typescript\`" \
    "* Python: \`$python\`" \
    "* Actions: \`$actions\`" >> "$GITHUB_STEP_SUMMARY"
if [[ "$full_scan" == true ]]; then
    printf '%s\n' '* Scope: full scan (all four languages)' >> "$GITHUB_STEP_SUMMARY"
fi
