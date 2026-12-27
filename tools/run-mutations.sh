#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Mutate only a disposable copy. Build only host test targets with simulated I/O.
set -euo pipefail
export LC_ALL=C
ulimit -c 0
cd "$(dirname "$0")/.."
work=$(mktemp -d)
work=$(realpath "$work")
trap 'rm -rf -- "$work"' EXIT
mkdir -p build
report=$(mktemp -d "$PWD/build/mutations.XXXXXXXX")
echo "Mutation report: $report"
if [[ -n "${GITHUB_OUTPUT:-}" ]]; then
    echo "report=$report" >> "$GITHUB_OUTPUT"
fi
revision=$(git describe --always --abbrev=12 --exclude='*' --dirty)
# The index still lists unstaged deletions. Copy the remaining tracked paths
# from disk so local edits apply and missing build inputs still fail in CMake.
git ls-files -z -- common printsvc |
    while IFS= read -r -d '' path; do
        if [[ -f $path || -L $path ]]; then
            printf '%s\0' "$path"
        fi
    done | tar -cf - --no-recursion --null -T - | tar -xf - -C "$work"
cp tools/fixtures/printsvc-mutations.tsv "$work/cases.tsv"
cd "$work"

# Accept only the fixed host executables. Never run a service or image target.
declare -A targets=()
while IFS=$'\t' read -r file test original replacement fault; do
    [[ $file == '#'* || -z $file ]] && continue
    case "$file" in
        marlin_packet.c|motion_policy.c|position_tracker.c) ;;
        *) echo "Unexpected mutation source $file" >&2; exit 1 ;;
    esac
    case "$test" in
        status-only|connect-contract|finish|pause-park|position-tracker) ;;
        *) echo "Unexpected host test $test" >&2; exit 1 ;;
    esac
    [[ -n $original && -n $replacement && $original != "$replacement" && -n $fault ]] || exit 1
    [[ -z "${MUTATION_FILE:-}" || $file == "$MUTATION_FILE" ]] || continue
    targets[deneb-$test-tests]=1
    printf '%s\t%s\t%s\t%s\t%s\n' "$file" "$test" "$original" "$replacement" "$fault" >> selected
done < cases.tsv
[[ -s selected ]] || { echo 'No mutations selected' >&2; exit 1; }

run_test() {
    ctest --test-dir host --no-tests=error --output-on-failure --timeout 30 -R "^$1$"
}

cmake -S printsvc -B host -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build host --parallel 4 --target "${!targets[@]}" > "$report/build.log" 2>&1 ||
    { tail -40 "$report/build.log"; exit 1; }
for target in "${!targets[@]}"; do
    run_test "$target" | tee -a "$report/baseline.log"
done

caught=0 missed=0 timeout=0 unviable=0 error=0 index=0
while IFS=$'\t' read -r file test original replacement fault; do
    ((++index))
    target="deneb-$test-tests"
    source="printsvc/src/$file"
    [[ -f $source && ! -L $source ]] || { echo "Expected a regular source file: $file" >&2; exit 1; }
    log="$report/$index.log"
    # Require one literal match. A renamed or ambiguous site invalidates the run.
    cp "$source" original.c
    awk -v old="$original" -v new="$replacement" '
        p = index($0, old) {
            rest = substr($0, p + length(old))
            if (index(rest, old)) exit 1
            $0 = substr($0, 1, p - 1) new rest
            hits++
        }
        { print }
        END { if (hits != 1) exit 1 }
    ' original.c > "$source" || { echo "Stale mutation in $file: $original" >&2; exit 1; }
    if ! cmake --build host --target "$target" > "$log" 2>&1; then
        result=Unviable
        ((++unviable))
    elif run_test "$target" >> "$log" 2>&1; then
        result=Missed
        ((++missed))
    elif grep -Fq '***Timeout' "$log"; then
        result=Timeout
        ((++timeout))
    elif grep -Eq 'Assertion .* failed[.]|failed at test line [0-9]+' "$log"; then
        result=Caught
        ((++caught))
    else
        result=Error
        ((++error))
    fi
    # Write through the file so the build sees a fresh timestamp on restoration.
    cat original.c > "$source"
    printf '| %d | %s | %s | %s | %s |\n' "$index" "$result" "$file" "$fault" "$target" >> rows
done < selected

{
    printf '### Print service mutation tests on a host at %s\n\n' "$revision"
    printf 'Caught %d · Missed %d · Timeout %d · Unviable %d · Error %d\n\n' "$caught" "$missed" "$timeout" "$unviable" "$error"
    printf '| Log | Result | Source | Injected fault | Host test |\n|---:|---|---|---|---|\n'
    cat rows
    printf '\nOnly the named host test ran for each change. A miss needs review. It may be equivalent for that test.\n'
} | tee "$report/report.md"
if [[ -n "${GITHUB_STEP_SUMMARY:-}" ]]; then
    cat "$report/report.md" >> "$GITHUB_STEP_SUMMARY"
fi
if (( missed )); then
    echo "::warning::Mutations missed by the selected host tests: $missed"
fi
if (( timeout + unviable + error )); then exit 1; fi
if (( missed )) && [[ ${FAIL_ON_MISSED:-false} == true ]]; then exit 2; fi
