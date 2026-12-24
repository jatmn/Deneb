#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Write the licence notices and the corresponding-source offer of an image
# build into a new directory, from the projected packages.json and
# sources.json of that build (image/inventory.sh --collect and --sources).
#
#   README.txt         every installed package, its licence label, the
#                      licence texts and the notices that apply to it
#   SOURCE-OFFER.txt   the offer of the complete corresponding source and
#                      the exact upstream archives it contains
#   licenses/          each distinct licence text once
#   notices/           copyright notices from the package sources, for the
#                      packages whose licence requires them
#   index.html         a link to each of the files above, for the Web pages
#
# image/licenses.map names the accepted licence words and their texts. The
# build stops on a word that is not listed, a text that is missing, an
# archive that does not match its recorded hash, or a package whose licence
# requires a copyright notice when its sources contain none.
#
# usage: image/notices.sh PACKAGES_JSON SOURCES_JSON WORK_DIR DENEB_DIR NEW_DIR \
#            DENEB_REVISION OPENWRT_REVISION PACKAGES_FEED_REVISION LVGL_REVISION
#   WORK_DIR   OpenWrt work directory: dl/, the recipes and deneb-src/
#   DENEB_DIR  Deneb tree at the build revision: image/licenses.map,
#              image/packages/, LICENSES/ and notices/

set -euo pipefail -o noglob
export LC_ALL=C

die() {
    printf 'FAIL [notices]: %s\n' "$*" >&2
    exit 1
}
[[ $# == 9 ]] || {
    echo 'usage: image/notices.sh PACKAGES_JSON SOURCES_JSON WORK_DIR DENEB_DIR NEW_DIR DENEB_REVISION OPENWRT_REVISION PACKAGES_FEED_REVISION LVGL_REVISION' >&2
    exit 2
}
rev_deneb=$6 rev_openwrt=$7 rev_feed=$8 rev_lvgl=$9
revision='^[0-9a-f]{40}$'
[[ $rev_deneb =~ ^[0-9a-f]{40}(-dirty)?$ && $rev_openwrt =~ $revision &&
   $rev_feed =~ $revision && $rev_lvgl =~ $revision ]] || die 'invalid revision'
work=$(realpath -e -- "$3")
deneb=$(realpath -e -- "$4")
parent=$(realpath -e -- "$(dirname -- "$5")")
dest="$parent/$(basename -- "$5")"
[[ ! -e $dest && ! -L $dest ]] || die "destination exists: $dest"
map="$deneb/image/licenses.map"
[[ -f $map ]] || die "missing $map"

out=$(mktemp -d -- "$parent/.notices.XXXXXXXX")
tmp=$(mktemp -d)
trap 'rm -rf -- "$out" "$tmp"' EXIT
mkdir "$out/licenses" "$out/notices"

safe_path='^[A-Za-z0-9._+-]+(/[A-Za-z0-9._+-]+)*$'
declare -A notice=() texts=() adds=() replaces=() paths=()
while read -r kind key rest; do
    case $kind in
        licence)
            read -r required refs <<< "$rest"
            [[ ( $required == yes || $required == no ) && -n $refs ]] ||
                die "invalid licence entry for $key"
            [[ -z ${notice[$key]+set} ]] || die "duplicate licence entry for $key"
            notice[$key]=$required
            texts[$key]=$refs
            ;;
        adds) adds[$key]=$rest ;;
        replaces) replaces[$key]=$rest ;;
        paths)
            for path in $rest; do
                [[ $path =~ $safe_path && $path != *..* ]] || die "invalid path $path for $key"
            done
            paths[$key]=$rest
            ;;
        *) die "unknown entry in licenses.map: $kind" ;;
    esac
done < <(sed 's/#.*//' "$map" | awk 'NF')

# One line per installed package: name, version, label, recipe, archive and
# digest. Both files are sorted by name and must name the same packages.
jq -nr --slurpfile p "$1" --slurpfile s "$2" '
    if ($p[0]|map(.name)) != ($s[0]|map(.name)) then error("packages and sources disagree") else . end |
    [$p[0], $s[0]] | transpose[] | . as [$pkg, $src] |
    [$pkg.name, $pkg.version, $pkg.license, $src.recipe, ($src.archive // ""), ($src.sha256 // "")] | @tsv' \
    > "$tmp/packages" || die 'cannot read the package records'
[[ -s $tmp/packages ]] || die 'no installed packages'

# The helpers below keep their state in this shell and return their result
# in REPLY, so that a failure stops the build.

# Verify an upstream archive against its recorded digest before reading it.
declare -A verified=()
archive_path() {
    local archive=$1 digest=$2
    REPLY="$work/dl/$archive"
    if [[ -z ${verified[$archive]+set} ]]; then
        [[ -f $REPLY && ! -L $REPLY ]] || die "missing upstream archive $archive"
        [[ $(sha256sum < "$REPLY" | cut -c1-64) == "$digest" ]] ||
            die "upstream archive $archive does not match its recorded SHA-256"
        verified[$archive]=1
    fi
}

# Licence texts from the Linux archive. The kernel package always records it.
linux_licenses=''
linux_text() {
    local archive digest
    if [[ -z $linux_licenses ]]; then
        IFS=$'\t' read -r archive digest < <(awk -F'\t' '$1 == "kernel" {print $5 "\t" $6}' "$tmp/packages") || true
        [[ -n ${archive:-} ]] || die 'no kernel archive for the Linux licence texts'
        archive_path "$archive" "$digest"
        mkdir "$tmp/linux"
        tar -xf "$REPLY" -C "$tmp/linux" --no-same-owner --no-same-permissions \
            --wildcards '*/LICENSES/*' 2>/dev/null || true
        linux_licenses=$(find "$tmp/linux" -mindepth 2 -maxdepth 2 -type d -name LICENSES -print -quit)
        [[ -n $linux_licenses ]] || die "no LICENSES directory in $archive"
    fi
    # Drop the kernel's metadata header that precedes License-Text:.
    if [[ -f $linux_licenses/$1 && ! -L $linux_licenses/$1 ]]; then
        awk 'found {print} /^License-Text:/ {found = 1}' "$linux_licenses/$1" | sed '/./,$!d'
    fi
}

# Copy a licence text into licenses/ once.
declare -A text_names=() text_refs=()
licence_text() {
    local ref=$1 word=$2 path name
    path=${ref#*:}
    [[ $path =~ $safe_path && $path != *..* ]] || die "invalid licence text $ref"
    if [[ -n ${text_refs[$ref]+set} ]]; then REPLY=${text_refs[$ref]}; return; fi
    : > "$tmp/text"
    case $ref in
        deneb:*)
            name=${path##*/}
            if [[ -f $deneb/$path && ! -L $deneb/$path ]]; then cat -- "$deneb/$path" > "$tmp/text"; fi
            ;;
        linux:*)
            name=${path##*/}.txt
            linux_text "$path" > "$tmp/text"
            ;;
        *) die "unknown licence text source $ref" ;;
    esac
    grep -q '[[:alnum:]]' "$tmp/text" || die "no licence text $ref for $word"
    [[ -z ${text_names[$name]+set} ]] || die "two licence texts named $name"
    text_names[$name]=$ref
    mv -- "$tmp/text" "$out/licenses/$name"
    text_refs[$ref]=licenses/$name
    REPLY=licenses/$name
}

# Licence files and copyright lines of the given trees, without following
# links. Each copyright line is kept once.
licence_name='^(copying|copyrights?|licen[cs]es?|notices?)([-._][a-z0-9._-]*)?$'
notice_files() {
    local depth=$1 file base
    shift
    find "$@" ${depth:+-mindepth "$depth" -maxdepth "$depth"} -type f -print0 |
        while IFS= read -r -d '' file; do
            base=${file##*/}
            if [[ ${base,,} =~ $licence_name ]] && grep -Iq . "$file"; then printf '%s\n' "$file"; fi
        done | sort
}
copyright_lines() {
    { grep -rIhiE '(copyright|\(c\)|©)' -- "$@" 2>/dev/null || true; } |
        sed -E -e 's/\r$//' -e 's/(\\n)?"[,;)]*$//' -e 's/^[][[:space:]/*#;!%"'\''@<>{}|=-]+//' \
            -e 's/[[:space:]]*(\*\/|-->)?[[:space:]]*$//' -e 's/[[:space:]]+/ /g' |
        grep -iE '^(copyright[: ]|\(c\) ?(19|20)[0-9][0-9]|© ?[[:alnum:]]|spdx-filecopyrighttext: ?[[:alnum:]])' |
        grep -viE '=|<year>|\[(year|yyyy)\]|^copyright[: ]*($|(notices?|holders?|owners?|permission|licen[cs]es?|law|act|statement|info)\b|(and|or|by the) )' |
        awk 'length($0) <= 200' | sort -u || true
}

# Write the notices of one source once. ROOT is where the shown file names
# start and DEPTH limits the licence files to that depth, the rest are the
# trees to read.
declare -A units=()
write_notice() {
    local key=$1 title=$2 depth=$3 root=$4 file lines
    shift 4
    if [[ -n ${units[$key]+set} ]]; then REPLY=${units[$key]}; return; fi
    lines=$(copyright_lines "$@")
    [[ -n $lines ]] || die "no copyright notice in the source of $title"
    {
        printf 'Notices from %s\n' "$title"
        notice_files "$depth" "$@" | while IFS= read -r file; do
            printf '\n==> %s <==\n' "${file#"$root"/}"
            cat -- "$file"
        done
        printf '\nCopyright lines in these sources:\n%s\n' "$lines"
    } > "$out/notices/$key.txt"
    units[$key]=notices/$key.txt
    REPLY=notices/$key.txt
}

# An upstream archive gives its top-level licence files, or the licence
# files under the paths that licenses.map names, and the copyright lines of
# everything it extracts.
declare -A extracted=()
archive_notice() {
    local name=$1 archive=$2 digest=$3 key dir top member
    local -a selected=()
    key=${archive%.tar*}
    key=${key%.tgz}
    if [[ -n ${paths[$name]+set} ]]; then key+=.$name; fi
    dir="$tmp/archives/$key"
    if [[ -z ${extracted[$key]+set} ]]; then
        archive_path "$archive" "$digest"
        mkdir -p -- "$dir"
        if [[ -n ${paths[$name]+set} ]]; then
            for member in ${paths[$name]}; do selected+=("*/$member"); done
            tar -xf "$REPLY" -C "$dir" --no-same-owner --no-same-permissions --wildcards "${selected[@]}" ||
                die "missing ${paths[$name]} in $archive for $name"
        else
            tar -xf "$REPLY" -C "$dir" --no-same-owner --no-same-permissions || die "cannot extract $archive"
        fi
        extracted[$key]=1
    fi
    top=$(find "$dir" -mindepth 1 -maxdepth 1 -type d)
    [[ -n $top && $top != *$'\n'* ]] || die "no single top directory in $archive"
    if [[ -n ${paths[$name]+set} ]]; then
        selected=()
        for member in ${paths[$name]}; do
            [[ -e $top/$member ]] || die "missing $member in $archive for $name"
            selected+=("$top/$member")
        done
        write_notice "$key" "upstream archive $archive, ${paths[$name]}" '' "$top" "${selected[@]}"
    else
        write_notice "$key" "upstream archive $archive" 1 "$dir" "$top"
    fi
}

# Deneb recipes name the Deneb paths they build from as
# $(TOPDIR)/deneb-src/PATH, which image/inventory.sh reads the same way.
deneb_notice() {
    local recipe=$1 name=$2 makefile path
    local -a sources=()
    makefile="$deneb/$recipe/Makefile"
    [[ -f $makefile ]] || die "no Deneb recipe $recipe"
    while IFS= read -r path; do
        [[ -e $work/deneb-src/$path ]] || die "missing Deneb source $path for $name"
        sources+=("$work/deneb-src/$path")
    done < <(grep -oE '[$][(]TOPDIR[)]/deneb-src/[A-Za-z0-9._+-]+(/[A-Za-z0-9._+-]+)*' "$makefile" |
                 sed 's|^[$](TOPDIR)/deneb-src/||' | grep -vx version | sort -u)
    (( ${#sources[@]} )) || die "no Deneb sources named by $recipe"
    write_notice "${recipe##*/}" "Deneb $recipe" '' "$work/deneb-src" "${sources[@]}"
}

# Fill NOTES with the notices of one package.
package_notices() {
    local name=$1 recipe=$2 archive=$3 digest=$4 tree
    NOTES=()
    if [[ $recipe == deneb:* ]]; then
        deneb_notice "${recipe#deneb:}" "$name"
        NOTES+=("$REPLY")
    fi
    if [[ -n $archive ]]; then
        archive_notice "$name" "$archive" "$digest"
        NOTES+=("$REPLY")
    elif [[ $recipe != deneb:* ]]; then
        case $recipe in
            openwrt:*) tree=$work/${recipe#openwrt:} ;;
            packages:*) tree=$work/feeds/packages/${recipe#packages:} ;;
            *) die "unknown recipe $recipe" ;;
        esac
        [[ -d $tree ]] || die "missing recipe $recipe for $name"
        write_notice "${recipe//[:\/]/-}" "recipe $recipe" '' "$work" "$tree"
        NOTES+=("$REPLY")
    fi
}

{
    printf 'Deneb image: licences and notices\n\n'
    printf 'Deneb %s\nOpenWrt %s\nOpenWrt packages feed %s\nLVGL %s\n\n' \
        "$rev_deneb" "$rev_openwrt" "$rev_feed" "$rev_lvgl"
    cat <<'EOF'
Each line names an installed package and its version, its licence label,
the licence texts under licenses/ that apply to it and, when its licence
requires the copyright notices to accompany the binary, the notices under
notices/ taken from its sources. SOURCE-OFFER.txt says how to obtain the
corresponding source. The stock motion-controller firmware is the one file
in this image that Deneb did not build: see
/usr/share/deneb/motion-controller/stock/README.md.

# PACKAGE VERSION | LICENCE | TEXTS | NOTICES
EOF
} > "$out/README.txt"

copyleft=()
while IFS=$'\t' read -r -u 3 name version label recipe archive digest; do
    words=()
    read_label=$label
    if [[ -n ${replaces[$name]:-} ]]; then read_label=${replaces[$name]}; fi
    read -ra given <<< "$(tr '/()' '   ' <<< "$read_label") ${adds[$name]:-}"
    for word in "${given[@]}"; do
        case $word in AND|OR|WITH|and|or) continue ;; esac
        [[ -n ${notice[$word]+set} ]] || die "unknown licence id '$word' for $name"
        [[ " ${words[*]} " == *" $word "* ]] || words+=("$word")
    done
    (( ${#words[@]} )) || die "no licence for $name"
    files=() required=no
    for word in "${words[@]}"; do
        for ref in ${texts[$word]}; do
            licence_text "$ref" "$word"
            [[ " ${files[*]} " == *" $REPLY "* ]] || files+=("$REPLY")
        done
        if [[ ${notice[$word]} == yes ]]; then required=yes; fi
        if [[ $word == *GPL* ]]; then copyleft+=("$name"); fi
    done
    NOTES=(-)
    if [[ $required == yes ]]; then package_notices "$name" "$recipe" "$archive" "$digest"; fi
    shown=$label
    if [[ -n ${replaces[$name]:-} ]]; then shown+=" (read as ${replaces[$name]})"; fi
    if [[ -n ${adds[$name]:-} ]]; then shown+=" (also ${adds[$name]})"; fi
    printf '%s %s | %s | %s | %s\n' "$name" "$version" "$shown" \
        "$(printf '%s, ' "${files[@]}" | sed 's/, $//')" "$(printf '%s, ' "${NOTES[@]}" | sed 's/, $//')" \
        >> "$out/README.txt"
done 3< "$tmp/packages"

mapfile -t copyleft < <(printf '%s\n' "${copyleft[@]}" | sort -u)
{
    cat <<EOF
Deneb image: offer of the corresponding source

Deneb $rev_deneb
OpenWrt $rev_openwrt
OpenWrt packages feed $rev_feed
LVGL $rev_lvgl

This is a developer test build, not a release. Do not install it.

Parts of this image are licensed under the GNU General Public License
(GPL) version 2 or 3 or the GNU Lesser General Public License (LGPL):
EOF
    printf '%s\n' "${copyleft[@]}" | fmt -w 72
    cat <<'EOF'

README.txt lists the licence of every package. Those licences give you
the right to the complete corresponding source of this build.

The image workflow of https://github.com/jatmn/Deneb makes an image
available only as an artifact of the run that built it. The same run
makes the deneb-corresponding-source artifact available and keeps both
for the same time. That artifact holds the complete corresponding source:

- every upstream archive listed below, as the build used it;
- the OpenWrt tree and its packages feed at the revisions above;
- the Deneb tree at the revision above, with Deneb's changes to OpenWrt
  in image/patches/ and image/build.sh, its package recipes and build
  scripts, and the LVGL sources it builds;
- the resolved OpenWrt and Linux kernel configurations.

image/corresponding-source.sh assembles the same set for a build made
elsewhere. Whoever passes on such a build, or a copy of this image,
must pass on that source with it or offer it under the same licences.
A Deneb revision that ends in -dirty marks a local build with changes
that no public revision contains. The tooling does not assemble its
source, so do not pass such a build on.

Exception: the stock motion-controller firmware
/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex is
UltiMaker's unmodified build of Marlin (GPL-3.0-or-later). Deneb did not
build it and does not have its source, so this offer does not include
it. Direct requests for its corresponding source to UltiMaker, which
built and distributes it. See
/usr/share/deneb/motion-controller/stock/README.md.

Upstream archives (SHA-256, archive, packages):
EOF
    awk -F'\t' '$5 != "" {pk[$5] = pk[$5] (pk[$5] == "" ? "" : ", ") $1; sum[$5] = $6}
        END {for (a in sum) print sum[a] "  " a "  " pk[a]}' "$tmp/packages" | sort -k2,2
    printf '\nPackages built from the OpenWrt or Deneb tree alone (package, tree):\n'
    awk -F'\t' '$5 == "" {print $1 "  " $4}' "$tmp/packages"
} > "$out/SOURCE-OFFER.txt"

# The page that the Web pages open at /legal/: a link to each file above.
# It holds file names only, so there is nothing to translate.
links=$(find "$out" -type f -printf '%P\n' | sort | sed 's|.*|<li><a href="&">&</a>|')
{
    cat <<'EOF'
<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<title>Deneb</title>
<style>body { font: 16px/2 system-ui, sans-serif }</style>
<ul>
EOF
    printf '%s\n</ul>\n' "$links"
} > "$out/index.html"

chmod -R u=rwX,go=rX -- "$out"
mv -nT -- "$out" "$dest"
[[ ! -e $out ]]
trap 'rm -rf -- "$tmp"' EXIT
