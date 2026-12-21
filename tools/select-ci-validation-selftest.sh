#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
SELECTOR="${SCRIPT_DIR}/select-ci-validation.sh"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

repo="${TMP_DIR}/repo"
git init -q "$repo"
git -C "$repo" config user.email ci-selftest@example.invalid
git -C "$repo" config user.name "CI self-test"

mkdir -p "$repo/.github/workflows" "$repo/common" "$repo/docs" "$repo/packages/ssh-bootstrap" "$repo/tools" "$repo/ui"
printf 'int original;\n' > "$repo/common/original.c"
git -C "$repo" add .
git -C "$repo" commit -qm base

run_selector() {
    local event_name="$1"
    local base_ref="${2:-}"
    local output="${TMP_DIR}/output"
    local summary="${TMP_DIR}/summary"
    : > "$output"
    : > "$summary"
    (
        cd "$repo"
        EVENT_NAME="$event_name" \
        BASE_REF="$base_ref" \
        GITHUB_OUTPUT="$output" \
        GITHUB_STEP_SUMMARY="$summary" \
        RUNNER_TEMP="$TMP_DIR" \
        bash "$SELECTOR"
    ) || return $?
    cat "$output"
}

assert_lanes() {
    local expected_native="$1"
    local expected_shell="$2"
    local expected_bootstrap="$3"
    local actual="$4"
    grep -qx "native=${expected_native}" <<< "$actual"
    grep -qx "shell=${expected_shell}" <<< "$actual"
    grep -qx "bootstrap=${expected_bootstrap}" <<< "$actual"
}

assert_native_scope() {
    local expected_matrix="$1"
    local expected_web="$2"
    local expected_dfsvc="$3"
    local expected_selftests="$4"
    local actual="$5"
    grep -Fxq "native_builds_matrix=${expected_matrix}" <<< "$actual"
    grep -Fxq "native_web=${expected_web}" <<< "$actual"
    grep -Fxq "native_dfsvc=${expected_dfsvc}" <<< "$actual"
    grep -Fxq "native_selftests=${expected_selftests}" <<< "$actual"
}

printf 'documentation\n' > "$repo/docs/guide.md"
git -C "$repo" add .
git -C "$repo" commit -qm docs
assert_lanes false false false "$(run_selector pull_request)"
assert_lanes true true true "$(run_selector merge_group)"
assert_lanes true true true "$(run_selector push "$(git -C "$repo" rev-parse HEAD^)")"
assert_lanes true true true "$(run_selector workflow_dispatch)"

printf '# Getting started\n' > "$repo/docs/GETTING_STARTED.md"
git -C "$repo" add .
git -C "$repo" commit -qm getting-started-docs
assert_lanes false true false "$(run_selector pull_request)"

printf '# Root readme\n' > "$repo/README.md"
git -C "$repo" add .
git -C "$repo" commit -qm root-readme
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/packages/ssh-bootstrap/update.sh"
git -C "$repo" add .
git -C "$repo" commit -qm shell
assert_lanes false true true "$(run_selector pull_request)"

printf '# UI notes\n' > "$repo/ui/README.md"
git -C "$repo" add .
git -C "$repo" commit -qm ui-docs
assert_lanes false false false "$(run_selector pull_request)"

# Printer profiles are checked by the print-service preflight tests.
mkdir -p "$repo/slicer-profiles/orcaslicer"
printf '{}\n' > "$repo/slicer-profiles/orcaslicer/profile.json"
git -C "$repo" add .
git -C "$repo" commit -qm slicer-profile
assert_lanes true false false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/build-get-started.sh"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-builder
assert_lanes false true true "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/ssh-bootstrap-patch-selftest.sh"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-patch-selftest
assert_lanes false true false "$(run_selector pull_request)"

printf '/* converter */\n' > "$repo/tools/png-to-rgb565.c"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-converter
assert_lanes true false true "$(run_selector pull_request)"

printf '#!/bin/bash\n' > "$repo/tools/render-deneb-mark.sh"
git -C "$repo" add .
git -C "$repo" commit -qm home-logo-exporter
assert_lanes true true true "$(run_selector pull_request)"

mkdir -p "$repo/common/lodepng"
printf '/* decoder */\n' > "$repo/common/lodepng/lodepng.c"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-converter-decoder
assert_lanes true false true "$(run_selector pull_request)"

mkdir -p "$repo/common/print"
printf '/* rules */\n' > "$repo/common/print/install_file_verify.c"
git -C "$repo" add .
git -C "$repo" commit -qm install-file-rules
assert_lanes true true false "$(run_selector pull_request)"

printf '/* driver */\n' > "$repo/tools/install-file-check.c"
git -C "$repo" add .
git -C "$repo" commit -qm install-file-driver
assert_lanes true true false "$(run_selector pull_request)"

printf '# version\n' > "$repo/common/deneb_version.cmake"
git -C "$repo" add .
git -C "$repo" commit -qm host-version-name
assert_lanes true true false "$(run_selector pull_request)"

printf '/* executor */\n' > "$repo/common/print/image_install.c"
git -C "$repo" add .
git -C "$repo" commit -qm image-install-executor
assert_lanes true true false "$(run_selector pull_request)"

mkdir -p "$repo/assets/branding"
printf 'branding\n' > "$repo/assets/branding/splash.png"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-branding
assert_lanes false false true "$(run_selector pull_request)"

printf 'manifest\n' > "$repo/packages/ssh-bootstrap/manifest.txt"
git -C "$repo" add .
git -C "$repo" commit -qm bootstrap-payload
assert_lanes false false true "$(run_selector pull_request)"

printf '#!/usr/bin/env bash\n' > "$repo/tools/check-publication-boundary.sh"
git -C "$repo" add .
git -C "$repo" commit -qm policy-tool
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/select-ci-validation.sh"
git -C "$repo" add .
git -C "$repo" commit -qm selector
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/deneb-compile-all-selftest.sh"
git -C "$repo" add .
git -C "$repo" commit -qm native-tool
assert_lanes true true false "$(run_selector pull_request)"

printf 'int ui;\n' > "$repo/ui/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm ui-source
assert_lanes true false false "$(run_selector pull_request)"

printf 'name: CI\n' > "$repo/.github/workflows/ci.yml"
git -C "$repo" add .
git -C "$repo" commit -qm workflow
assert_lanes true true true "$(run_selector pull_request)"

printf 'assets/branding\n' > "$repo/tools/get-started-source-paths.txt"
git -C "$repo" add .
git -C "$repo" commit -qm get-started-paths
assert_lanes false false true "$(run_selector pull_request)"

git -C "$repo" mv common/original.c docs/original.md
git -C "$repo" commit -qm rename
assert_lanes true false false "$(run_selector pull_request)"

mkdir -p "$repo/website/scripts"
printf '#!/bin/sh\necho site\n' > "$repo/website/scripts/prepare-assets.sh"
git -C "$repo" add .
git -C "$repo" commit -qm website
assert_lanes false true false "$(run_selector pull_request)"

mkdir -p "$repo/website/content/docs"
printf '# Installing Deneb\n' > "$repo/website/content/docs/quick-start.md"
git -C "$repo" add .
git -C "$repo" commit -qm website-content
assert_lanes false false false "$(run_selector pull_request)"

printf 'name: cura-plugin\n' > "$repo/.github/workflows/cura-plugin.yml"
git -C "$repo" add .
git -C "$repo" commit -qm cura-plugin-workflow
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/inspect-cura-plugin-package.sh"
git -C "$repo" add .
git -C "$repo" commit -qm cura-inspect
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/usr/bin/env bash\n' > "$repo/tools/inspect-cura-plugin-package-selftest.sh"
git -C "$repo" add .
git -C "$repo" commit -qm cura-inspect-selftest
assert_lanes false true false "$(run_selector pull_request)"

mkdir -p "$repo/tools/eslint"
printf '{}\n' > "$repo/tools/eslint/package.json"
git -C "$repo" add .
git -C "$repo" commit -qm eslint-host-pin
assert_lanes false false false "$(run_selector pull_request)"

printf '#!/bin/sh\n' > "$repo/tools/eslint-web-selftest.sh"
git -C "$repo" add .
git -C "$repo" commit -qm eslint-web-selftest
assert_lanes false true false "$(run_selector pull_request)"

for script in ci-setup-bun install-host-js install-host-js-selftest check-upstream-pins; do
    printf '#!/usr/bin/env bash\n' > "$repo/tools/$script.sh"
    git -C "$repo" add .
    git -C "$repo" commit -qm "$script"
    assert_lanes false true false "$(run_selector pull_request)"
done

printf '#!/usr/bin/env bash\n' > "$repo/tools/check-shell-scripts.sh"
git -C "$repo" add .
git -C "$repo" commit -qm shell-script-check
assert_lanes false true false "$(run_selector pull_request)"

mkdir -p "$repo/web/init"
printf '#!/bin/sh /etc/rc.common\n' > "$repo/web/init/deneb-api.init"
git -C "$repo" add .
git -C "$repo" commit -qm init-script
assert_lanes true true false "$(run_selector pull_request)"

mkdir -p "$repo/scripts"
printf '#!/usr/bin/env bash\n' > "$repo/scripts/helper"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-bash
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/usr/bin/env -S "bash" -e\n' > "$repo/scripts/split-helper"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-env-split
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/usr/bin/env --split-string=/bin/bash -e\n' > "$repo/scripts/long-split-helper"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-env-long-split
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/usr/bin/env -S\\_bash -e\n' > "$repo/scripts/escape-helper"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-env-escape
assert_lanes false true false "$(run_selector pull_request)"

# An escape in a non-shell interpreter's own arguments is not shell.
printf '%s\n' "#!/usr/bin/env -S awk -v 'FS=\\t' -f" > "$repo/scripts/awk-helper"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-awk
assert_lanes false false false "$(run_selector pull_request)"

printf 'not a script\n' > "$repo/scripts/notes"
git -C "$repo" add .
git -C "$repo" commit -qm extensionless-text
assert_lanes false false false "$(run_selector pull_request)"

mkdir -p "$repo/image/dts" "$repo/image/files/etc/config"
printf '#!/usr/bin/env bash\n' > "$repo/image/build.sh"
git -C "$repo" add .
git -C "$repo" commit -qm image-script
assert_lanes false true false "$(run_selector pull_request)"

printf '/ { model = "UltiMaker 2+ Connect"; };\n' > "$repo/image/dts/mt7628an_ultimaker_um2-connect.dts"
git -C "$repo" add .
git -C "$repo" commit -qm image-dts
assert_lanes false true false "$(run_selector pull_request)"

printf 'CONFIG_TARGET_ramips=y\n' > "$repo/image/config.seed"
git -C "$repo" add .
git -C "$repo" commit -qm image-seed
assert_lanes false true false "$(run_selector pull_request)"

printf "config interface 'lan'\n" > "$repo/image/files/etc/config/network"
git -C "$repo" add .
git -C "$repo" commit -qm image-rootfs-file
assert_lanes false true false "$(run_selector pull_request)"

printf 'name: Deneb image\n' > "$repo/.github/workflows/image.yml"
git -C "$repo" add .
git -C "$repo" commit -qm image-workflow
assert_lanes false true false "$(run_selector pull_request)"

# The retarget caller is checked by this self-test, which runs in the shell lane.
printf 'name: Deneb image (base retarget)\n' > "$repo/.github/workflows/image-retarget.yml"
git -C "$repo" add .
git -C "$repo" commit -qm image-retarget-workflow
assert_lanes false true false "$(run_selector pull_request)"

# CodeQL workflow and selector run shell checks without triggering native builds.
printf 'name: CodeQL\n' > "$repo/.github/workflows/codeql.yml"
git -C "$repo" add .
git -C "$repo" commit -qm codeql-workflow
assert_lanes false true false "$(run_selector pull_request)"

printf '#!/usr/bin/env bash\n' > "$repo/tools/select-codeql-languages.sh"
git -C "$repo" add .
git -C "$repo" commit -qm codeql-selector
assert_lanes false true false "$(run_selector pull_request)"

# Per-component native dependency closures.
mkdir -p "$repo/printsvc/tests" "$repo/printsvc/src" "$repo/ui/src" "$repo/web/src" "$repo/web/www/js" \
    "$repo/dfsvc/src" "$repo/image/packages/deneb-web/files"

printf '/* printsvc test */\n' > "$repo/printsvc/tests/test_only.c"
git -C "$repo" add .
git -C "$repo" commit -qm printsvc-test-only
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["printsvc"]' false false false "$out"

printf '/* printsvc src */\n' > "$repo/printsvc/src/print_control.c"
git -C "$repo" add .
git -C "$repo" commit -qm printsvc-src
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["printsvc","web-dfsvc"]' true false false "$out"

printf '/* ui screen */\n' > "$repo/ui/src/screen_home.c"
git -C "$repo" add .
git -C "$repo" commit -qm ui-screen-only
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["ui"]' false false false "$out"

printf '/* shared backend rpc */\n' > "$repo/ui/src/backend_comm.c"
git -C "$repo" add .
git -C "$repo" commit -qm ui-backend-comm
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["ui","web-dfsvc"]' true false false "$out"

printf '/* panel log format */\n' > "$repo/ui/src/ui_watch.h"
git -C "$repo" add .
git -C "$repo" commit -qm ui-watch-header
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["ui","web-dfsvc"]' true false false "$out"

printf '/* web api */\n' > "$repo/web/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm web-src-only
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["web-dfsvc"]' true false false "$out"

printf '/* web js */\n' > "$repo/web/www/js/app.js"
git -C "$repo" add .
git -C "$repo" commit -qm web-www-only
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["web-dfsvc"]' true false false "$out"

printf '/* image web conf */\n' > "$repo/image/packages/deneb-web/files/preview.conf"
git -C "$repo" add .
git -C "$repo" commit -qm image-web-conf
out=$(run_selector pull_request)
assert_lanes true true false "$out"
assert_native_scope '["web-dfsvc"]' true false false "$out"

printf '/* dfsvc */\n' > "$repo/dfsvc/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm dfsvc-only
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["web-dfsvc"]' false true false "$out"

printf '/* common print */\n' > "$repo/common/print/status.c"
git -C "$repo" add .
git -C "$repo" commit -qm common-print
out=$(run_selector pull_request)
assert_lanes true false false "$out"
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true false "$out"

printf '/* lodepng */\n' >> "$repo/common/lodepng/lodepng.c"
git -C "$repo" add .
git -C "$repo" commit -qm common-lodepng
out=$(run_selector pull_request)
assert_lanes true false true "$out"
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true true "$out"

printf '#!/bin/sh\necho selftest\n' > "$repo/tools/deneb-compile-all-selftest.sh"
git -C "$repo" add .
git -C "$repo" commit -qm selftest-only-tool
out=$(run_selector pull_request)
assert_lanes true true false "$out"
assert_native_scope '[]' false false true "$out"

# Optional workflow_dispatch base_ref diff selection vs default full validation.
git -C "$repo" branch dispatch-base HEAD
printf '/* web dispatch change */\n' >> "$repo/web/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm web-dispatch-change
out=$(run_selector workflow_dispatch dispatch-base)
assert_lanes true false false "$out"
assert_native_scope '["web-dfsvc"]' true false false "$out"
out=$(run_selector workflow_dispatch)
assert_lanes true true true "$out"
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true true "$out"
if run_selector workflow_dispatch '--bad-ref' >/dev/null 2>&1; then
    printf 'Accepted invalid BASE_REF starting with dash\n' >&2
    exit 1
fi
if run_selector workflow_dispatch 'bad ref' >/dev/null 2>&1; then
    printf 'Accepted invalid BASE_REF with whitespace\n' >&2
    exit 1
fi

# Exercise the shell blocks from the workflow so the tests track the real gates.
extract_step_from() {
    awk -v job_name="$1" -v step_name="$2" '
        $0 == "  " job_name ":" { job = 1; next }
        /^  [^ ]/ { job = 0 }
        body && /^          / { print substr($0, 11); next }
        body && NF { exit }
        /^      - / { step = job && $0 == "      - name: " step_name; next }
        step && /^        run: \|$/ { body = 1; next }
    ' "$3" > "$4"
    test -s "$4"
}

extract_step() {
    extract_step_from "$1" "$2" "$SCRIPT_DIR/../.github/workflows/ci.yml" "$3"
}

# Scoped workflow_dispatch must pass string '0' (truthy in Actions expressions),
# never numeric 0 (which is falsy and falls back to depth 2).
grep -Fq "fetch-depth: \${{ github.event_name == 'workflow_dispatch' && inputs.base_ref != '' && '0' || 2 }}" \
    "$SCRIPT_DIR/../.github/workflows/ci.yml"
printf 'Scoped dispatch checkout depth expression: PASS\n'

# Verify policy-validation scope covers tool inputs to printsvc source audits
# and ignores base-only commits on the target branch during PR checks.
policy_scope="$TMP_DIR/policy-scope.sh"
extract_step policy-validation 'Detect policy-validation scope' "$policy_scope"
policy_repo="$TMP_DIR/policy-repo"
git init -q "$policy_repo"
git -C "$policy_repo" config user.email ci-selftest@example.invalid
git -C "$policy_repo" config user.name "Policy scope self-test"
mkdir -p "$policy_repo/docs" "$policy_repo/tools" "$policy_repo/website/content"
printf 'base\n' > "$policy_repo/docs/guide.md"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm base
default_branch=$(git -C "$policy_repo" branch --show-current)
git -C "$policy_repo" checkout -qb pr-branch
printf 'pr docs\n' >> "$policy_repo/docs/guide.md"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm pr-docs
git -C "$policy_repo" checkout -q "$default_branch"
printf 'base-only site\n' > "$policy_repo/website/content/base.md"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm base-site
# Simulate GitHub's PR merge commit (HEAD^1 = base, HEAD^2 = PR head).
git -C "$policy_repo" merge --no-ff --no-edit -q pr-branch
policy_out="$TMP_DIR/policy-out"
: > "$policy_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$policy_out" bash "$policy_scope" >/dev/null)
grep -Fxq 'needs_site_build=false' "$policy_out"
grep -Fxq 'needs_printsvc_audits=false' "$policy_out"
printf '#!/bin/sh\n' > "$policy_repo/tools/build-update-release.sh"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm tool-wrapper
: > "$policy_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$policy_out" bash "$policy_scope" >/dev/null)
grep -Fxq 'needs_printsvc_audits=true' "$policy_out"
printf 'Policy scope tool audit and base-only delta checks: PASS\n'

# Verify image audit selftest scope covers direct non-image fixture inputs.
image_scope="$TMP_DIR/image-scope.sh"
extract_step_from build 'Detect image audit selftest scope' \
    "$SCRIPT_DIR/../.github/workflows/image.yml" "$image_scope"
image_out="$TMP_DIR/image-out"
mkdir -p "$policy_repo/printsvc/src" "$policy_repo/ui/src"
printf '/* verifier */\n' > "$policy_repo/printsvc/src/motion_firmware_verify.c"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm verifier-only
: > "$image_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$image_out" bash "$image_scope" >/dev/null)
grep -Fxq 'run=true' "$image_out"
printf '#!/bin/sh\n' > "$policy_repo/tools/sample-image-services.sh"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm sample-services-only
: > "$image_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$image_out" bash "$image_scope" >/dev/null)
grep -Fxq 'run=true' "$image_out"
printf '#!/bin/sh\n' > "$policy_repo/tools/check-stock-recovery.sh"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm stock-recovery-only
: > "$image_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$image_out" bash "$image_scope" >/dev/null)
grep -Fxq 'run=true' "$image_out"
printf '/* ui screen */\n' > "$policy_repo/ui/src/screen_home.c"
git -C "$policy_repo" add .
git -C "$policy_repo" commit -qm ui-screen-only
: > "$image_out"
(cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$image_out" bash "$image_scope" >/dev/null)
grep -Fxq 'run=false' "$image_out"
printf 'Image audit selftest scope checks: PASS\n'

# Verify image.yml does not subscribe to edited (so title/body edits cannot
# shadow Deneb image / build), while image-retarget.yml subscribes to edited
# (the only event a base retarget sends), keeps the same PR path filters and
# guards on changes.base != null.
extract_pr_paths() {
    awk '
        /^  [a-z_]+:/ { selected = ($1 == "pull_request:"); paths = 0 }
        selected && /^    paths:/ { paths = 1; next }
        paths && /^      - "/ { split($0, field, "\""); print field[2] }
    ' "$1"
}
# Print the pull_request activity types, one per line, from a scalar, a flow
# list (types: [a, b], which may span lines) or a block list ("- a" items).
# Spaces, tabs, quotes and comments around the names are dropped. Without a
# list, GitHub sends its default types: opened, synchronize and reopened.
extract_pr_types() {
    awk '
        function emit(text,    count, i, item) {
            sub(/#.*/, "", text)
            gsub(/[][ \t"\047]/, "", text)
            count = split(text, item, ",")
            for (i = 1; i <= count; i++) if (item[i] != "") print item[i]
        }
        flow { emit($0); if ($0 ~ /\]/) flow = 0; next }
        /^[^ \t#]/ || /^  [a-z_]+:/ { selected = ($1 == "pull_request:"); types = 0 }
        selected { seen = 1 }
        selected && /^    [a-z_]+:/ { types = 0 }
        selected && /^    types:/ {
            listed = 1
            line = $0
            sub(/^    types:/, "", line)
            sub(/#.*/, "", line)
            if (line ~ /^[ \t]*$/) { types = 1; next }
            flow = (line ~ /\[/ && line !~ /\]/)
            emit(line)
            next
        }
        types && /^    +-[ \t]/ { line = $0; sub(/^ *-/, "", line); emit(line) }
        END { if (seen && !listed) print "opened\nsynchronize\nreopened" }
    ' "$1"
}
check_retarget_edited() {
    local types shown
    types=$(extract_pr_types "$1")
    shown=${types//$'\n'/, }
    if ! grep -Fxq edited <<< "$types"; then
        printf '%s must subscribe to pull_request edited events (types: %s)\n' \
            "$1" "${shown:-none}" >&2
        return 1
    fi
}
reject_edited() {
    if grep -Fxq edited <<< "$(extract_pr_types "$1")"; then
        printf '%s must not subscribe to edited events\n' "$1" >&2
        return 1
    fi
}
image_workflow="$SCRIPT_DIR/../.github/workflows/image.yml"
retarget_workflow="$SCRIPT_DIR/../.github/workflows/image-retarget.yml"
reject_edited "$image_workflow"
check_retarget_edited "$retarget_workflow"
# Write a copy of $1 whose pull_request types are replaced by $2 (empty to
# remove them) to $3. awk -v expands \n and \t in the replacement. A block
# list is dropped up to its last item, across comments and blank lines.
write_pr_types() {
    if ! awk -v types="$2" '
        flow { if ($0 ~ /\]/) flow = 0; next }
        /^[^ \t#]/ || /^  [a-z_]+:/ { selected = ($1 == "pull_request:") }
        selected && /^    types:/ {
            if (types != "") print types
            found = 1
            line = $0
            sub(/^    types:/, "", line)
            sub(/#.*/, "", line)
            block = (line ~ /^[ \t]*$/)
            flow = (line ~ /\[/ && line !~ /\]/)
            next
        }
        # Hold comments and blank lines until the next line shows whether
        # they are inside the list (dropped) or after it (kept).
        block && /^    +-[ \t]/ { held = ""; next }
        block && /^[ \t]*(#|$)/ { held = held $0 "\n"; next }
        block { printf "%s", held; held = ""; block = 0 }
        { print }
        END { printf "%s", held; exit !found }
    ' "$1" > "$3"; then
        printf 'No pull_request types to replace in %s\n' "$1" >&2
        exit 1
    fi
}
# Copies whose activity list is removed or omits edited must fail, also when
# the original is a block list with a comment in it.
types_mutant="$TMP_DIR/types-mutant.yml"
commented_retarget="$TMP_DIR/commented-retarget.yml"
write_pr_types "$retarget_workflow" '    types:\n      # base retarget\n\n      - edited' "$commented_retarget"
check_retarget_edited "$commented_retarget"
for source in "$retarget_workflow" "$commented_retarget"; do
    for types in '' '    types: [opened, synchronize]' '    types:\n      - opened'; do
        write_pr_types "$source" "$types" "$types_mutant"
        if check_retarget_edited "$types_mutant" 2>/dev/null; then
            printf 'Retarget edited check accepted %s from %s\n' "${types:-no types}" "$source" >&2
            exit 1
        fi
    done
done
# Every spelling of a list with edited must pass the retarget check and fail
# the image.yml check. A copy without a list reads as the defaults.
write_pr_types "$retarget_workflow" '' "$types_mutant"
reject_edited "$types_mutant"
if [[ "$(extract_pr_types "$types_mutant")" != $'opened\nsynchronize\nreopened' ]]; then
    printf 'A pull_request trigger without types did not read as the defaults\n' >&2
    exit 1
fi
for types in '    types:\n      - opened\n      - "edited"' '    types:\n    - edited  # same indent' \
    '    types: [opened,\n      edited]' '    types: [opened,\tedited]' "    types: [ 'edited' ]"; do
    write_pr_types "$retarget_workflow" "$types" "$types_mutant"
    check_retarget_edited "$types_mutant"
    if reject_edited "$types_mutant" 2>/dev/null; then
        printf 'No-edits check accepted %s\n' "$types" >&2
        exit 1
    fi
done
grep -Fq 'if: github.event.changes.base != null' "$retarget_workflow"
grep -Fq 'uses: ./.github/workflows/image.yml' "$retarget_workflow"
diff -u \
    <(extract_pr_paths "$image_workflow") \
    <(extract_pr_paths "$retarget_workflow")
printf 'Image retarget workflow separation and path sync: PASS\n'

component_gate="$TMP_DIR/native-component.sh"
extract_step native-builds 'Validate native component' "$component_gate"
for component in printsvc ui web-dfsvc; do
    COMPONENT="$component" bash -e "$component_gate"
done
for component in printsvcc web ''; do
    if COMPONENT="$component" bash -e "$component_gate" 2>/dev/null; then
        printf 'Accepted unsupported native component "%s"\n' "$component" >&2
        exit 1
    fi
done
printf 'Native build component validation: PASS\n'

# A missing result is an empty string in a workflow expression.
gate="$TMP_DIR/native-result.sh"
extract_step native-validation 'Enforce native results' "$gate"
results=(success failure cancelled skipped '')
bools=(true false '')
for sel_res in success failure ''; do
    for fix_sel in "${bools[@]}"; do
        for bld_sel in "${bools[@]}"; do
            for fixtures in "${results[@]}"; do
                for builds in "${results[@]}"; do
                    expected=fail
                    if [[ $sel_res == success && ($fix_sel == true || $bld_sel == true) ]]; then
                        exp_fix=skipped
                        if [[ $fix_sel == true ]]; then exp_fix=success; fi
                        exp_bld=skipped
                        if [[ $bld_sel == true ]]; then exp_bld=success; fi
                        if [[ $fixtures == "$exp_fix" && $builds == "$exp_bld" ]]; then
                            expected=pass
                        fi
                    fi
                    actual=fail
                    if SELECT_RESULT="$sel_res" SELFTESTS_SELECTED="$fix_sel" SELFTESTS="$fixtures" \
                       BUILDS_SELECTED="$bld_sel" BUILDS="$builds" bash -e "$gate" > /dev/null 2>&1; then
                        actual=pass
                    fi
                    if [[ $actual != "$expected" ]]; then
                        printf 'native-validation: sel=%s fix_sel=%s fix=%s bld_sel=%s bld=%s expected %s, got %s\n' \
                            "$sel_res" "$fix_sel" "$fixtures" "$bld_sel" "$builds" "$expected" "$actual" >&2
                        exit 1
                    fi
                done
            done
        done
    done
done
printf 'Native validation result combinations: PASS\n'

printf 'CI validation selector self-test: PASS\n'
