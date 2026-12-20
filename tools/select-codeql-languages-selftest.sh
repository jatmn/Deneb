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

run_selector() {
    local event_name="$1"
    local output="${TMP_DIR}/output"
    local summary="${TMP_DIR}/summary"
    : > "$output"
    : > "$summary"
    (
        cd "$repo"
        EVENT_NAME="$event_name" \
        GITHUB_OUTPUT="$output" \
        GITHUB_STEP_SUMMARY="$summary" \
        RUNNER_TEMP="$TMP_DIR" \
        bash "$SELECTOR"
    )
    cat "$output"
}

assert_langs() {
    local expected_has="$1"
    local expected_json="$2"
    local actual="$3"
    grep -Fxq "has_languages=${expected_has}" <<< "$actual"
    grep -Fxq "languages=${expected_json}" <<< "$actual"
}

ALL_JSON='["c-cpp","javascript-typescript","python","actions"]'

# Docs and locale JSON changes do not require any CodeQL language scan on PRs,
# while push, schedule, and workflow_dispatch always run all four languages.
printf 'guide\n' > "$repo/docs/guide.md"
printf '{"ok":"ok"}\n' > "$repo/ui/locales/de.json"
printf '# UI\n' > "$repo/ui/README.md"
git -C "$repo" add .
git -C "$repo" commit -qm docs-and-locales
assert_langs false '[]' "$(run_selector pull_request)"
assert_langs true "$ALL_JSON" "$(run_selector push)"
assert_langs true "$ALL_JSON" "$(run_selector schedule)"
assert_langs true "$ALL_JSON" "$(run_selector workflow_dispatch)"

# Pure C/C++ source change selects only c-cpp.
printf 'int main(void) { return 0; }\n' > "$repo/web/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm web-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

printf 'int common_fn(void) { return 0; }\n' > "$repo/common/print/foo.c"
git -C "$repo" add .
git -C "$repo" commit -qm common-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

printf 'int ui_fn(void) { return 0; }\n' > "$repo/ui/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm ui-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

printf 'int printsvc_fn(void) { return 0; }\n' > "$repo/printsvc/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm printsvc-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

printf 'int dfsvc_fn(void) { return 0; }\n' > "$repo/dfsvc/src/main.c"
git -C "$repo" add .
git -C "$repo" commit -qm dfsvc-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

printf '/* png */\n' > "$repo/tools/png-to-rgb565.c"
git -C "$repo" add .
git -C "$repo" commit -qm host-tool-c
assert_langs true '["c-cpp"]' "$(run_selector pull_request)"

# Pure JavaScript/HTML changes select only javascript-typescript.
printf 'export const x = 1;\n' > "$repo/web/www/js/app.js"
git -C "$repo" add .
git -C "$repo" commit -qm web-js
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

printf '<html></html>\n' > "$repo/web/www/index.html"
git -C "$repo" add .
git -C "$repo" commit -qm web-html
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

printf 'module.exports = {};\n' > "$repo/web/tests/test_network.cjs"
git -C "$repo" add .
git -C "$repo" commit -qm web-cjs
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

printf 'export default {};\n' > "$repo/scripts/pullfrog-command-check.mjs"
git -C "$repo" add .
git -C "$repo" commit -qm scripts-mjs
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

printf 'console.log(1);\n' > "$repo/website/assets/js/lightbox.js"
git -C "$repo" add .
git -C "$repo" commit -qm website-js
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

printf 'module.exports = [];\n' > "$repo/tools/eslint/eslint.config.js"
git -C "$repo" add .
git -C "$repo" commit -qm eslint-config
assert_langs true '["javascript-typescript"]' "$(run_selector pull_request)"

# Cura Python change selects only python.
printf '# python\n' > "$repo/cura/plugins/DenebUM2CNetworkPrinting/__init__.py"
git -C "$repo" add .
git -C "$repo" commit -qm cura-py
assert_langs true '["python"]' "$(run_selector pull_request)"

# Non-CodeQL workflow change selects only actions.
printf 'name: CI\n' > "$repo/.github/workflows/ci.yml"
git -C "$repo" add .
git -C "$repo" commit -qm ci-workflow
assert_langs true '["actions"]' "$(run_selector pull_request)"

# Combined C + JS PR selects both and excludes python and actions.
printf '// touch\n' >> "$repo/web/src/main.c"
printf '// touch\n' >> "$repo/web/www/js/app.js"
git -C "$repo" add .
git -C "$repo" commit -qm web-c-and-js
assert_langs true '["c-cpp","javascript-typescript"]' "$(run_selector pull_request)"

# Editing codeql.yml or the selector itself forces all four languages.
printf 'name: CodeQL\n' > "$repo/.github/workflows/codeql.yml"
git -C "$repo" add .
git -C "$repo" commit -qm codeql-workflow
assert_langs true "$ALL_JSON" "$(run_selector pull_request)"

printf '#!/usr/bin/env bash\n' > "$repo/tools/select-codeql-languages.sh"
git -C "$repo" add .
git -C "$repo" commit -qm selector-change
assert_langs true "$ALL_JSON" "$(run_selector pull_request)"

# Verify the live workflow wires select-languages into analyze.
workflow="${SCRIPT_DIR}/../.github/workflows/codeql.yml"
grep -Fq 'run: bash tools/select-codeql-languages.sh' "$workflow"
grep -Fq "if: needs.select-languages.outputs.has_languages == 'true'" "$workflow"
grep -Fq "build-mode: \${{ matrix.language == 'c-cpp' && 'manual' || 'none' }}" "$workflow"

printf 'CodeQL language selector self-test: PASS\n'
