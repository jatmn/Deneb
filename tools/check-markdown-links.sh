#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Confirm every relative Markdown link in the working tree names an existing
# file or directory. Site-root /docs and /images links are not local files;
# tools/check-publication-boundary.sh runs website/scripts/check-site-links.sh
# to map those routes.
#
# usage: tools/check-markdown-links.sh [REPO_ROOT]

set -euo pipefail

repo_root=${1:-$(cd "$(dirname "$0")/.." && pwd)}
cd "$repo_root"

# Print "FILE<TAB>TARGET" for each inline link [text](target) that is not an
# image. Link text and target may span lines.
list_links() {
    # shellcheck disable=SC2016
    find . -type d \( -name .git -o -name 'build*' -o -name dist \
        -o -path ./tools/eslint/node_modules \) -prune \
        -o -type f -name '*.md' -print0 |
        sort -z |
        xargs -0 -r awk '
            function scan(name,    rest, link, target, mark) {
                rest = text
                while (match(rest, /\[[^]]+\]\([^)]+\)/)) {
                    if (RSTART > 1 && substr(rest, RSTART - 1, 1) == "!") {
                        rest = substr(rest, RSTART + 1)
                        continue
                    }
                    link = substr(rest, RSTART, RLENGTH)
                    mark = index(link, "](")
                    target = substr(link, mark + 2, length(link) - mark - 2)
                    gsub(/[\r\n\t]/, " ", target)
                    printf "%s\t%s\n", name, target
                    rest = substr(rest, RSTART + RLENGTH)
                }
            }
            FNR == 1 && NR > 1 { scan(previous); text = "" }
            { text = text $0 "\n"; previous = FILENAME }
            END { if (NR > 0) scan(previous) }
        '
}

failures=$(
    list_links | while IFS=$'\t' read -r file target; do
        target=${target#"${target%%[![:space:]]*}"}
        target=${target%"${target##*[![:space:]]}"}
        # URL schemes are case-insensitive.
        shopt -s nocasematch
        case "$target" in
            http://*|https://*|mailto:*|'#'*|/*)
                shopt -u nocasematch
                continue
                ;;
        esac
        shopt -u nocasematch
        target=${target%%#*}
        target=${target#"${target%%[![:space:]]*}"}
        target=${target%"${target##*[![:space:]]}"}
        [ -n "$target" ] || continue
        target=${target#<}
        target=${target%>}
        case "$target" in
            *%00*)
                # No file name holds a NUL, and the shell would drop it.
                printf "%s: missing local link target '%s'\n" "${file#./}" "$target"
                continue
                ;;
            *%[0-9A-Fa-f][0-9A-Fa-f]*)
                target=$(printf '%b' "$(printf '%s' "$target" |
                    sed -e 's/\\/\\\\/g' -e 's/%\([0-9A-Fa-f][0-9A-Fa-f]\)/\\x\1/g')")
                ;;
        esac
        if [ ! -e "$(dirname "$file")/$target" ]; then
            printf "%s: missing local link target '%s'\n" "${file#./}" "$target"
        fi
    done | sort
)

if [ -n "$failures" ]; then
    printf '%s\n' "$failures" >&2
    exit 1
fi

printf 'Markdown local links: PASS\n'
