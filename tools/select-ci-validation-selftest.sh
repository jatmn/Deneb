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
    local before_sha="${2:-}"
    local output="${TMP_DIR}/output"
    local summary="${TMP_DIR}/summary"
    : > "$output"
    : > "$summary"
    (
        cd "$repo"
        EVENT_NAME="$event_name" \
        BEFORE_SHA="$before_sha" \
        GITHUB_OUTPUT="$output" \
        GITHUB_STEP_SUMMARY="$summary" \
        RUNNER_TEMP="$TMP_DIR" \
        bash "$SELECTOR"
    )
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

# Exercise the shell blocks from the workflow so the tests track the real gates.
extract_step() {
    awk -v job_name="$1" -v step_name="$2" '
        $0 == "  " job_name ":" { job = 1; next }
        /^  [^ ]/ { job = 0 }
        body && /^          / { print substr($0, 11); next }
        body && NF { exit }
        /^      - / { step = job && $0 == "      - name: " step_name; next }
        step && /^        run: \|$/ { body = 1; next }
    ' "$SCRIPT_DIR/../.github/workflows/ci.yml" > "$3"
    test -s "$3"
}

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
for fixtures in "${results[@]}"; do
    for builds in "${results[@]}"; do
        expected=fail
        if [[ $fixtures == success && $builds == success ]]; then expected=pass; fi
        actual=fail
        if SELFTESTS="$fixtures" BUILDS="$builds" bash -e "$gate" > /dev/null; then actual=pass; fi
        if [[ $actual != "$expected" ]]; then
            printf 'native-validation: fixtures=%s builds=%s expected %s, got %s\n' \
                "$fixtures" "$builds" "$expected" "$actual" >&2
            exit 1
        fi
    done
done
printf 'Native validation result combinations: PASS\n'

printf 'CI validation selector self-test: PASS\n'
