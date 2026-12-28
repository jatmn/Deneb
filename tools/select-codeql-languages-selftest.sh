#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
SELECTOR="${SCRIPT_DIR}/select-codeql-languages.sh"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

repo="${TMP_DIR}/repo"
git init -q "$repo"
git -C "$repo" config user.email ci-selftest@example.invalid
git -C "$repo" config user.name "CodeQL selector self-test"

mkdir -p "$repo/.github/workflows" "$repo/common/print" "$repo/cura/plugins/DenebUM2CNetworkPrinting" \
    "$repo/dfsvc/src" "$repo/docs" "$repo/printsvc/src" "$repo/scripts" \
    "$repo/tools/eslint" "$repo/ui/locales" "$repo/ui/src" "$repo/web/src" \
    "$repo/web/tests" "$repo/web/www/js" "$repo/website/assets/js"
printf 'init\n' > "$repo/README.md"
git -C "$repo" add .
git -C "$repo" commit -qm base

ALL_JSON='["c-cpp","javascript-typescript","python","actions"]'

check_selection() {
    local expected=$1 output="$TMP_DIR/output" summary="$TMP_DIR/summary" has=true
    [[ $expected != '[]' ]] || has=false
    : > "$output"
    : > "$summary"
    (
        cd "$repo"
        EVENT_NAME="$2" GITHUB_OUTPUT="$output" GITHUB_STEP_SUMMARY="$summary" \
            RUNNER_TEMP="$TMP_DIR" bash "$SELECTOR"
    )
    grep -Fxq "has_languages=$has" "$output"
    grep -Fxq "languages=$expected" "$output"
}

# Each case needs a distinct parent so the real PR diff isolates its inputs.
check_change() {
    if [[ $# == 4 ]]; then
        printf '%s\n' "$4" > "$repo/$3"
    fi
    git -C "$repo" add .
    git -C "$repo" commit -qm "$1"
    check_selection "$2" pull_request
}

# Docs and locale JSON changes do not require any CodeQL language scan on PRs,
# while push, schedule, and workflow_dispatch always run all four languages.
printf 'guide\n' > "$repo/docs/guide.md"
printf '{"ok":"ok"}\n' > "$repo/ui/locales/de.json"
check_change docs-and-locales '[]' ui/README.md '# UI'
check_selection "$ALL_JSON" push
check_selection "$ALL_JSON" schedule
check_selection "$ALL_JSON" workflow_dispatch

# Pure C/C++ source change selects only c-cpp.
check_change web-c '["c-cpp"]' web/src/main.c 'int main(void) { return 0; }'
check_change common-c '["c-cpp"]' common/print/foo.c 'int common_fn(void) { return 0; }'
check_change ui-c '["c-cpp"]' ui/src/main.c 'int ui_fn(void) { return 0; }'
check_change printsvc-c '["c-cpp"]' printsvc/src/main.c 'int printsvc_fn(void) { return 0; }'
check_change dfsvc-c '["c-cpp"]' dfsvc/src/main.c 'int dfsvc_fn(void) { return 0; }'
check_change host-tool-c '["c-cpp"]' tools/png-to-rgb565.c '/* png */'

# Pure JavaScript/HTML changes select only javascript-typescript.
check_change web-js '["javascript-typescript"]' web/www/js/app.js 'export const x = 1;'
check_change web-html '["javascript-typescript"]' web/www/index.html '<html></html>'
check_change web-cjs '["javascript-typescript"]' web/tests/test_network.cjs 'module.exports = {};'
check_change scripts-mjs '["javascript-typescript"]' scripts/pullfrog-command-check.mjs 'export default {};'
check_change website-js '["javascript-typescript"]' website/assets/js/lightbox.js 'console.log(1);'
check_change eslint-config '["javascript-typescript"]' tools/eslint/eslint.config.js 'module.exports = [];'

# Cura Python change selects only python.
check_change cura-py '["python"]' cura/plugins/DenebUM2CNetworkPrinting/__init__.py '# python'

# Non-CodeQL workflow change selects only actions.
check_change ci-workflow '["actions"]' .github/workflows/ci.yml 'name: CI'

# Combined C + JS PR selects both and excludes python and actions.
printf '// touch\n' >> "$repo/web/src/main.c"
printf '// touch\n' >> "$repo/web/www/js/app.js"
check_change web-c-and-js '["c-cpp","javascript-typescript"]'

# Editing codeql.yml or the selector itself forces all four languages.
check_change codeql-workflow "$ALL_JSON" .github/workflows/codeql.yml 'name: CodeQL'
check_change selector-change "$ALL_JSON" tools/select-codeql-languages.sh '#!/usr/bin/env bash'

# Verify the live workflow wires select-languages into analyze.
workflow="${SCRIPT_DIR}/../.github/workflows/codeql.yml"
grep -Fq 'run: bash tools/select-codeql-languages.sh' "$workflow"
grep -Fq "if: needs.select-languages.outputs.has_languages == 'true'" "$workflow"
grep -Fq "build-mode: \${{ matrix.language == 'c-cpp' && 'manual' || 'none' }}" "$workflow"

printf 'CodeQL language selector self-test: PASS\n'
