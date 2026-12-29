#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
checker="${script_dir}/check-site-links.sh"
work="$(mktemp -d "${TMPDIR:-/tmp}/deneb-site-links.XXXXXX")"
cleanup() {
    rm -rf "$work"
}
trap cleanup EXIT

repo="${work}/repo"
site="${repo}/website"
mkdir -p \
    "${site}/content/docs" \
    "${site}/static" \
    "${repo}/docs/touchscreen-screens" \
    "${repo}/assets/branding"

printf 'png' > "${repo}/docs/touchscreen-screens/home.png"
printf 'jpg' > "${repo}/assets/branding/banner.jpg"

printf '# Hub\n' > "${site}/content/_index.md"
printf '# Docs\n[ok](/docs/ok/)\n' > "${site}/content/docs/_index.md"
printf '# Ok\n' > "${site}/content/docs/ok.md"

# Change one page for this check, then restore the shared three-page site.
args=(--root "$site")
check() {
    local expected="$1" label="$2" file previous actual=pass
    if (($# > 2)); then
        file="$site/content/$3"
        previous=$(<"$file")
        printf '%s\n' "$4" > "$file"
    fi
    if [[ "$expected" == failure ]]; then
        bash "$checker" "${args[@]}" >/dev/null || actual=failure
    else
        bash "$checker" "${args[@]}" || actual=failure
    fi
    if [[ "$actual" != "$expected" ]]; then
        printf 'expected %s: %s\n' "$expected" "$label" >&2
        exit 1
    fi
    if (($# > 2)); then
        printf '%s\n' "$previous" > "$file"
    fi
}

check pass "valid docs page"
check failure "missing docs page" docs/_index.md '[missing](/docs/no-such-page/)'
check pass "html href" _index.md '<a href="/docs/ok/">ok</a>'
check failure "shortcode card" docs/_index.md '{{< card link="/docs/nope/" title="x" >}}'
check pass "screen image" docs/ok.md '![x](/images/screens/home.png)'
check failure "missing screen image" docs/ok.md '<img src="/images/screens/missing.png">'
check pass "branding image" docs/ok.md '<img src="/images/branding/banner.jpg">'
check pass "source mode ignores fragments" docs/_index.md '[ok](/docs/ok/#missing-heading)'

mkdir -p "${site}/public/docs/ok" "${site}/public/images/screens" "${site}/public/images/branding"
printf '<html></html>\n' > "${site}/public/index.html"
printf '<html></html>\n' > "${site}/public/docs/index.html"
printf '<h2 id=real-heading>Real</h2>\n' > "${site}/public/docs/ok/index.html"
cp "${repo}/docs/touchscreen-screens/home.png" "${site}/public/images/screens/home.png"
cp "${repo}/assets/branding/banner.jpg" "${site}/public/images/branding/banner.jpg"

args+=(--public "$site/public")
check pass "built page"
check pass "built fragment" docs/_index.md '[ok](/docs/ok/#real-heading)'
check failure "missing built fragment" docs/_index.md '[ok](/docs/ok/#missing-heading)'
rm -rf "$site/public/docs/ok"
check failure "content without built page"

printf '%s\n' "Site-root link self-test: PASS"
