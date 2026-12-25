#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Publication-boundary audit: no vendor firmware, extracted root filesystem,
# key material, or archive may be tracked or remain in Git history, apart from
# the documented allowlist. Also checks the root license text, the material
# catalog record count, the Cura release workflow, and documentation links.
#
# usage: tools/check-publication-boundary.sh

set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo_root"

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

tracked=$(git ls-files) || fail "git ls-files failed"

forbidden_dir='(^|/)(rootfs|extracted[-_]?firmware)(/|$)'
forbidden_tracked='\.(img|iso|qcow2|vdi|vmdk|key|pem|p12|pfx)$'
forbidden_history='\.(img|iso|qcow2|vdi|vmdk|key|pem|p12|pfx|hex|deneb|tar|tar\.gz|zip)$'

bad=$(printf '%s\n' "$tracked" | while IFS= read -r path; do
    [ -e "$path" ] || continue
    if printf '%s\n' "$path" | grep -Eiq -e "$forbidden_dir" -e "$forbidden_tracked" ||
        [ "$path" = docs/ultimaker-api-v1.json ]; then
        printf 'Forbidden publication artifact is tracked: %s\n' "$path"
    fi
done)
[ -z "$bad" ] || fail "$bad"

# Each allowlisted path must be documented in docs/SOURCE_PROVENANCE.md together
# with its marker text. An entry with a SHA-256 and a Git blob id may be
# tracked, but only with exactly that content, in the working tree, the index,
# and every reachable commit, and only with its license and notice records:
# REUSE.toml must annotate the path with the license given here. An entry with
# a source-request notice is a binary Deneb has no source for: each listed file
# must say where requests for that source go.
# Paths are compared with case: a path that differs only by letter case is a
# different file and is not allowlisted.
# Fields: path | provenance marker | SHA-256 | Git blob id | license |
#         source-request notice | files that must carry it (space separated)
allowlist='docs/ultimaker-api-v1.json|77,019-byte Swagger|||||
motion-controller/stock/cygnus-marlin.hex|84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5|84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5|3dbda2ef40ff8adacbe65188aedd9832485f0865|GPL-3.0-or-later|requests for the corresponding source to UltiMaker|motion-controller/stock/README.md THIRD_PARTY_NOTICES.md docs/SOURCE_PROVENANCE.md'

history=$(git log --all --name-only --format= | sed '/^$/d' | sort -u) ||
    fail "git history path scan failed"
allowed_paths=$(printf '%s\n' "$allowlist" | cut -d'|' -f1)

bad=$(printf '%s\n' "$history" | grep -Ei -e "$forbidden_dir" -e "$forbidden_history" |
    grep -Fxv -e "$allowed_paths" |
    sed 's/^/Unexpected forbidden artifact exists in Git history: /' || true)
[ -z "$bad" ] || fail "$bad"

provenance=docs/SOURCE_PROVENANCE.md
printf '%s\n' "$allowlist" | while IFS='|' read -r path marker sha256 blob license notice notice_files; do
    is_tracked=0
    in_history=0
    if printf '%s\n' "$tracked" | grep -Fxq -e "$path"; then is_tracked=1; fi
    if printf '%s\n' "$history" | grep -Fxq -e "$path"; then in_history=1; fi

    if [ "$is_tracked" = 1 ] || [ "$in_history" = 1 ]; then
        if ! grep -Fq -e "$path" "$provenance" || ! grep -Fq -e "$marker" "$provenance"; then
            fail "Historical publication allowlist entry is not documented: $path"
        fi
    fi
    [ -n "$sha256" ] || continue

    # --full-history keeps a side branch whose change a merge discarded.
    objects=$(git rev-list --all --full-history --objects -- "$path") ||
        fail "git history blob scan failed: $path"
    index=$(git ls-files -s -- "$path") || fail "git index scan failed: $path"
    blobs=$({
        printf '%s\n' "$objects" | awk -v path="$path" \
            '{ id = $1; sub(/^[^ ]+ /, ""); if ($0 == path) print id }'
        printf '%s\n' "$index" | awk 'NF { print $2 }'
    } | sort -u)
    for id in $blobs; do
        if [ "$id" != "$blob" ]; then
            fail "Allowlisted artifact has unpinned content in Git: $path ($id)"
        fi
    done

    # Checked whether or not the file is tracked: an untracked file at this
    # path is one `git add` away from being published.
    if [ -e "$path" ]; then
        actual=$(sha256sum "$path" | awk '{ print $1 }')
        if [ "$actual" != "$sha256" ]; then
            fail "Allowlisted artifact does not match its pinned SHA-256: $path"
        fi
    fi
    # A copy that was committed stays published in history after it is removed.
    if [ -n "$blobs" ]; then
        for record in REUSE.toml THIRD_PARTY_NOTICES.md; do
            if ! grep -Fq -e "$path" "$record"; then
                fail "Published allowlisted artifact is missing from $record: $path"
            fi
        done
        if ! awk -v want_path="path = \"$path\"" \
            -v want_license="SPDX-License-Identifier = \"$license\"" '
                { sub(/[ \t\r]+$/, "") }
                $0 == "[[annotations]]" { in_entry = 0 }
                $0 == want_path { in_entry = 1 }
                in_entry && $0 == want_license { found = 1 }
                END { exit !found }
            ' REUSE.toml; then
            fail "REUSE.toml does not license the allowlisted artifact as $license: $path"
        fi
        for notice_file in $notice_files; do
            if [ ! -f "$notice_file" ] ||
                ! tr -s '[:space:]' ' ' < "$notice_file" | grep -Fq -e "$notice"; then
                fail "Published allowlisted artifact has no source-request notice in $notice_file: $path"
            fi
        done
    fi
done

if ! grep -Eq 'Mozilla Public License Version 2\.0' LICENSE ||
    ! grep -Eq 'Exhibit B - .*Incompatible With Secondary Licenses.*Notice' LICENSE; then
    fail "Root LICENSE is not the complete canonical MPL-2.0 text"
fi

records=$(grep -cE '^(ANY_)?COLOR\("(Generic|Ultimaker)", .*"[0-9a-f-]{36}", [0-9]+, [0-9]+\)$' \
    common/print/builtin_materials.h || true)
if [ "$records" != 83 ]; then
    fail "Expected 83 provenance-audited material records; found $records"
fi

cura_workflow=.github/workflows/cura-plugin.yml
if ! grep -Fq 'bash tools/inspect-cura-plugin-package.sh' "$cura_workflow" ||
    ! grep -Fq 'bash tools/inspect-cura-plugin-package-selftest.sh' "$cura_workflow"; then
    fail "cura-plugin release wrapper must run the Cura package inspector and its self-test"
fi

bash tools/check-markdown-links.sh "$repo_root"
bash website/scripts/check-site-links-selftest.sh
bash website/scripts/check-site-links.sh

printf 'Publication boundary: PASS\n'
