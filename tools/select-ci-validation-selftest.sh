#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
SELECTOR="${SCRIPT_DIR}/select-ci-validation.sh"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

commit() {
    git -C "$1" add .
    git -C "$1" commit -qm "$2"
}

commit_file() {
    local file="$1/$3"
    [[ -d ${file%/*} ]] || mkdir -p "${file%/*}"
    printf '%s\n' "$4" > "$file"
    commit "$1" "$2"
}

repo="${TMP_DIR}/repo"
git init -q "$repo"
git -C "$repo" config user.email ci-selftest@example.invalid
git -C "$repo" config user.name "CI self-test"
commit_file "$repo" base common/original.c 'int original;'

output="$TMP_DIR/output"
summary="$TMP_DIR/summary"
run_selector() (
    cd "$repo" || exit 1
    : > "$output"
    : > "$summary"
    EVENT_NAME="$1" \
    BASE_REF="${2:-}" \
    GITHUB_OUTPUT="$output" \
    GITHUB_STEP_SUMMARY="$summary" \
    RUNNER_TEMP="$TMP_DIR" \
    bash "$SELECTOR"
)

assert_output() {
    local dir=$1 expected line
    local -a lines
    shift
    mapfile -t lines < "$output"
    for expected; do
        for line in "${lines[@]}"; do
            if [[ $line == "$expected" ]]; then
                continue 2  # Found the entire line. Check the next field.
            fi
        done
        git -C "$dir" log -1 --oneline >&2
        printf 'Missing selector output %s\n' "$expected" >&2
        cat "$output" >&2
        exit 1
    done
}

# Check all three lanes, including an explicit false for every omitted lane.
assert_lanes() {
    local native=false shell=false bootstrap=false lane
    for lane; do
        case "$lane" in
            native) native=true ;;
            shell) shell=true ;;
            bootstrap) bootstrap=true ;;
            *) printf 'Unknown lane %s\n' "$lane" >&2; exit 1 ;;
        esac
    done
    assert_output "$repo" "native=$native" "shell=$shell" "bootstrap=$bootstrap"
}

assert_native_scope() {
    assert_output "$repo" "native_builds_matrix=$1" "native_web=$2" \
        "native_dfsvc=$3" "native_selftests=$4"
}

# pr_change NAME PATH CONTENT [LANE ...] checks one real HEAD^1..HEAD diff.
pr_change() {
    commit_file "$repo" "$1" "$2" "$3"
    shift 3
    run_selector pull_request
    assert_lanes "$@"
}

pr_change docs docs/guide.md documentation
run_selector merge_group
assert_lanes native shell bootstrap
run_selector push "$(git -C "$repo" rev-parse HEAD^)"
assert_lanes native shell bootstrap
run_selector workflow_dispatch
assert_lanes native shell bootstrap

pr_change getting-started-docs docs/GETTING_STARTED.md '# Getting started' shell
pr_change root-readme README.md '# Root readme' shell
pr_change shell packages/ssh-bootstrap/update.sh '#!/bin/sh' shell bootstrap
pr_change ui-docs ui/README.md '# UI notes'

# Printer profiles are checked by the print-service preflight tests.
pr_change slicer-profile slicer-profiles/orcaslicer/profile.json '{}' native

pr_change bootstrap-builder tools/build-get-started.sh '#!/bin/sh' shell bootstrap
pr_change bootstrap-patch-selftest tools/ssh-bootstrap-patch-selftest.sh '#!/bin/sh' shell
pr_change bootstrap-converter tools/png-to-rgb565.c '/* converter */' native bootstrap
pr_change home-logo-exporter tools/render-deneb-mark.sh '#!/bin/bash' native shell bootstrap
pr_change bootstrap-converter-decoder common/lodepng/lodepng.c '/* decoder */' native bootstrap
pr_change install-file-rules common/print/install_file_verify.c '/* rules */' native shell
pr_change install-file-driver tools/install-file-check.c '/* driver */' native shell
pr_change host-version-name common/deneb_version.cmake '# version' native shell
pr_change image-install-executor common/print/image_install.c '/* executor */' native shell
pr_change bootstrap-branding assets/branding/splash.png branding bootstrap
pr_change bootstrap-payload packages/ssh-bootstrap/manifest.txt manifest bootstrap

pr_change policy-tool tools/check-publication-boundary.sh '#!/usr/bin/env bash' shell
pr_change selector tools/select-ci-validation.sh '#!/bin/sh' shell
pr_change native-tool tools/deneb-compile-all-selftest.sh '#!/bin/sh' native shell
pr_change ui-source ui/main.c 'int ui;' native
pr_change workflow .github/workflows/ci.yml 'name: CI' native shell bootstrap
pr_change get-started-paths tools/get-started-source-paths.txt assets/branding bootstrap

git -C "$repo" mv common/original.c docs/original.md
git -C "$repo" commit -qm rename
run_selector pull_request
assert_lanes native

pr_change website website/scripts/prepare-assets.sh $'#!/bin/sh\necho site' shell
pr_change website-content website/content/docs/quick-start.md '# Installing Deneb'
pr_change cura-plugin-workflow .github/workflows/cura-plugin.yml 'name: cura-plugin' shell
pr_change cura-inspect tools/inspect-cura-plugin-package.sh '#!/bin/sh' shell
pr_change cura-inspect-selftest tools/inspect-cura-plugin-package-selftest.sh '#!/usr/bin/env bash' shell
pr_change eslint-host-pin tools/eslint/package.json '{}'
pr_change eslint-web-selftest tools/eslint-web-selftest.sh '#!/bin/sh' shell
for script in ci-setup-bun install-host-js install-host-js-selftest check-upstream-pins; do
    pr_change "$script" "tools/$script.sh" '#!/usr/bin/env bash' shell
done
pr_change shell-script-check tools/check-shell-scripts.sh '#!/usr/bin/env bash' shell

pr_change init-script web/init/deneb-api.init '#!/bin/sh /etc/rc.common' native shell
pr_change extensionless-bash scripts/helper '#!/usr/bin/env bash' shell
pr_change extensionless-env-split scripts/split-helper '#!/usr/bin/env -S "bash" -e' shell
pr_change extensionless-env-long-split scripts/long-split-helper '#!/usr/bin/env --split-string=/bin/bash -e' shell
pr_change extensionless-env-escape scripts/escape-helper '#!/usr/bin/env -S\_bash -e' shell
# An escape in a non-shell interpreter's own arguments is not shell.
pr_change extensionless-awk scripts/awk-helper "#!/usr/bin/env -S awk -v 'FS=\\t' -f"
pr_change extensionless-text scripts/notes 'not a script'

pr_change image-script image/build.sh '#!/usr/bin/env bash' shell
pr_change image-dts image/dts/mt7628an_ultimaker_um2-connect.dts '/ { model = "UltiMaker 2+ Connect"; };' shell
pr_change image-seed image/config.seed CONFIG_TARGET_ramips=y shell
pr_change image-rootfs-file image/files/etc/config/network "config interface 'lan'" shell
pr_change image-workflow .github/workflows/image.yml 'name: Deneb image' shell
# The retarget caller is checked by this self-test, which runs in the shell lane.
pr_change image-retarget-workflow .github/workflows/image-retarget.yml 'name: Deneb image (base retarget)' shell

# CodeQL workflow and selector run shell checks without triggering native builds.
pr_change codeql-workflow .github/workflows/codeql.yml 'name: CodeQL' shell
pr_change codeql-selector tools/select-codeql-languages.sh '#!/usr/bin/env bash' shell

# Per-component native dependency closures.
pr_change printsvc-test-only printsvc/tests/test_only.c '/* printsvc test */' native
assert_native_scope '["printsvc"]' false false false

pr_change printsvc-src printsvc/src/print_control.c '/* printsvc src */' native
assert_native_scope '["printsvc","web-dfsvc"]' true false false

pr_change ui-screen-only ui/src/screen_home.c '/* ui screen */' native
assert_native_scope '["ui"]' false false false

pr_change ui-backend-comm ui/src/backend_comm.c '/* shared backend rpc */' native
assert_native_scope '["ui","web-dfsvc"]' true false false

pr_change ui-watch-header ui/src/ui_watch.h '/* panel log format */' native
assert_native_scope '["ui","web-dfsvc"]' true false false

pr_change web-src-only web/src/main.c '/* web api */' native
assert_native_scope '["web-dfsvc"]' true false false

pr_change web-www-only web/www/js/app.js '/* web js */' native
assert_native_scope '["web-dfsvc"]' true false false

pr_change image-web-conf image/packages/deneb-web/files/preview.conf '/* image web conf */' native shell
assert_native_scope '["web-dfsvc"]' true false false

pr_change dfsvc-only dfsvc/src/main.c '/* dfsvc */' native
assert_native_scope '["web-dfsvc"]' false true false

pr_change common-print common/print/status.c '/* common print */' native
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true false

printf '/* lodepng */\n' >> "$repo/common/lodepng/lodepng.c"
commit "$repo" common-lodepng
run_selector pull_request
assert_lanes native bootstrap
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true true

pr_change selftest-only-tool tools/deneb-compile-all-selftest.sh $'#!/bin/sh\necho selftest' native shell
assert_native_scope '[]' false false true

# Optional workflow_dispatch base_ref diff selection vs default full validation.
git -C "$repo" branch dispatch-base HEAD
printf '/* web dispatch change */\n' >> "$repo/web/src/main.c"
commit "$repo" web-dispatch-change
run_selector workflow_dispatch dispatch-base
assert_lanes native
assert_native_scope '["web-dfsvc"]' true false false
run_selector workflow_dispatch
assert_lanes native shell bootstrap
assert_native_scope '["printsvc","ui","web-dfsvc"]' true true true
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
commit_file "$policy_repo" base docs/guide.md base
default_branch=$(git -C "$policy_repo" branch --show-current)
git -C "$policy_repo" checkout -qb pr-branch
printf 'pr docs\n' >> "$policy_repo/docs/guide.md"
commit "$policy_repo" pr-docs
git -C "$policy_repo" checkout -q "$default_branch"
commit_file "$policy_repo" base-site website/content/base.md 'base-only site'
# Simulate GitHub's PR merge commit (HEAD^1 = base, HEAD^2 = PR head).
git -C "$policy_repo" merge --no-ff --no-edit -q pr-branch

assert_scope() {
    local scope=$1
    shift
    : > "$output"
    (cd "$policy_repo" && EVENT_NAME=pull_request GITHUB_OUTPUT="$output" bash "$scope" >/dev/null)
    assert_output "$policy_repo" "$@"
}

assert_scope "$policy_scope" needs_site_build=false needs_printsvc_audits=false
commit_file "$policy_repo" tool-wrapper tools/build-update-release.sh '#!/bin/sh'
assert_scope "$policy_scope" needs_printsvc_audits=true
printf 'Policy scope tool audit and base-only delta checks: PASS\n'

# Verify image audit selftest scope covers direct non-image fixture inputs.
image_scope="$TMP_DIR/image-scope.sh"
extract_step_from build 'Detect image audit selftest scope' \
    "$SCRIPT_DIR/../.github/workflows/image.yml" "$image_scope"
commit_file "$policy_repo" verifier-only printsvc/src/motion_firmware_verify.c '/* verifier */'
assert_scope "$image_scope" run=true
commit_file "$policy_repo" sample-services-only tools/sample-image-services.sh '#!/bin/sh'
assert_scope "$image_scope" run=true
commit_file "$policy_repo" stock-recovery-only tools/check-stock-recovery.sh '#!/bin/sh'
assert_scope "$image_scope" run=true
commit_file "$policy_repo" ui-screen-only ui/src/screen_home.c '/* ui screen */'
assert_scope "$image_scope" run=false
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
