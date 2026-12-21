#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# The Deneb image version. This file owns its grammar, the identity of test
# builds, the version that signed update metadata carries for an image and
# the build-info record. image/build.sh, image/stage-packages.sh,
# image/inventory.sh and the signed update tools in tools/ use it.
#
# A release build sets DENEB_RELEASE_VERSION=MAJOR.MINOR.PATCH at the
# matching vMAJOR.MINOR.PATCH tag. Each part is
# 0 or one to six digits without a leading zero, the grammar of
# install_file_version_valid() in common/print/install_file_verify.c, and
# 0.0.0 is not a release. Every other build is a test build named
# 0.0.0-test+COMMIT12, with .dirty for a checkout with changes. That name
# fails the release grammar, so the touchscreen and the release check
# cannot order it. A test image is signed as 0.0.0, which is older than
# every release.

# Explicit classes: a range such as [0-9] can match more in some locales.
deneb_version_digit='[0123456789]'
deneb_version_hex='[0123456789abcdef]'
deneb_version_test_pattern="0[.]0[.]0-test[+]${deneb_version_hex}{12}([.]dirty)?"
# The image's own version file, relative to its root.
deneb_version_file=etc/deneb/version
# Image programs that compile DENEB_VERSION into a string. The print service
# and deneb-mdns define the macro but never use it.
deneb_version_programs=(usr/bin/deneb-ui usr/bin/deneb-api usr/bin/deneb-dfsvc)

deneb_version_release() {
    local part="(0|[123456789]${deneb_version_digit}{0,5})"
    local re="^${part}[.]${part}[.]${part}\$"
    [[ $1 =~ $re && $1 != 0.0.0 ]]
}

deneb_version_test() {
    local re="^${deneb_version_test_pattern}\$"
    [[ $1 =~ $re ]]
}

# A version an image may carry: a release or a test build.
deneb_version_image() { deneb_version_release "$1" || deneb_version_test "$1"; }

deneb_version_commit() {
    local re="^${deneb_version_hex}{40}${2-}\$"
    [[ $1 =~ $re ]]
}

# Print the image version for a full commit and the dirty flag.
deneb_version_resolve() {
    local release=$1 commit=$2 dirty=$3 suffix=''
    if ! deneb_version_commit "$commit" || [[ $dirty != true && $dirty != false ]]; then
        echo 'version: expected a 40-digit commit and true or false' >&2
        return 1
    fi
    if [[ -n $release ]]; then
        if ! deneb_version_release "$release"; then
            printf 'DENEB_RELEASE_VERSION must be MAJOR.MINOR.PATCH: three numbers of one to six digits without leading zeros, not 0.0.0. Got: %q\n' \
                "$release" >&2
            return 1
        fi
        if [[ $dirty == true ]]; then
            echo 'DENEB_RELEASE_VERSION needs a clean checkout. Commit the changes or unset it.' >&2
            return 1
        fi
        printf '%s\n' "$release"
        return 0
    fi
    if [[ $dirty == true ]]; then suffix=.dirty; fi
    printf '0.0.0-test+%s%s\n' "${commit:0:12}" "$suffix"
}

# Check the exact local ref, then peel the object it named. The build
# uses a snapshot and the inventory may run after HEAD has moved.
deneb_version_tag() {
    local version=$1 commit=$2 checkout=$3 object
    if deneb_version_test "$version"; then return 0; fi
    deneb_version_release "$version" || return 1
    if ! object=$(git -C "$checkout" show-ref --verify --hash "refs/tags/v$version" 2>/dev/null) ||
       [[ $(git -C "$checkout" rev-parse --verify --quiet "$object^{commit}") != "$commit" ]]; then
        echo "version: expected refs/tags/v$version at $commit" >&2
        return 1
    fi
    printf 'v%s\n' "$version"
}

# Print the version signed update metadata must carry for an image version.
deneb_version_metadata() {
    if deneb_version_release "$1"; then
        printf '%s\n' "$1"
    elif deneb_version_test "$1"; then
        echo 0.0.0
    else
        printf 'invalid image version %q\n' "$1" >&2
        return 1
    fi
}

# The signed metadata version must be the one the image reports.
deneb_version_agree() {
    local expected
    expected=$(deneb_version_metadata "$1") || return 1
    if [[ $2 != "$expected" ]]; then
        printf 'signed version %q does not match image version %s, which signs as %s\n' "$2" "$1" "$expected" >&2
        return 1
    fi
}

# Print the version in a version file: one valid version and a newline.
deneb_version_read() {
    local file=$1 text
    if [[ ! -f $file || -L $file ]] || (( $(stat -c %s -- "$file") > 64 )); then
        return 1
    fi
    text=$(tr -d '\000' < "$file")
    deneb_version_image "$text" && printf '%s\n' "$text" | cmp -s - "$file" && printf '%s\n' "$text"
}

# The deterministic build-info record: the same inputs give the same bytes.
# Keys are in the order jq -cS writes them. Every value is checked, so none
# needs escaping.
deneb_version_record() {
    local version=$1 commit=$2 tag=$3 openwrt=$4 feed=$5 epoch=$6 release=false dirty=''
    local epoch_re="^(0|[123456789]${deneb_version_digit}{0,11})\$" tag_re='^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$'
    if ! deneb_version_image "$version"; then
        printf 'version: invalid image version %q\n' "$version" >&2
        return 1
    fi
    if ! deneb_version_commit "$commit" '(-dirty)?' || ! deneb_version_commit "$openwrt" ||
       ! deneb_version_commit "$feed" || [[ ! $tag =~ $tag_re || ! $epoch =~ $epoch_re ]]; then
        echo 'version: invalid commit, OpenWrt pin or source date epoch' >&2
        return 1
    fi
    if [[ $commit == *-dirty ]]; then dirty=.dirty; fi
    if deneb_version_release "$version"; then
        release=true
        if [[ -n $dirty ]]; then
            echo 'version: a release version needs a clean commit' >&2
            return 1
        fi
    elif [[ $version != "0.0.0-test+${commit:0:12}$dirty" ]]; then
        echo "version: test version $version does not name commit $commit" >&2
        return 1
    fi
    printf '{"commit":"%s","openwrt":{"commit":"%s","packages_feed":"%s","tag":"%s"},"release":%s,"source_date_epoch":%s,"version":"%s"}\n' \
        "$commit" "$openwrt" "$feed" "$tag" "$release" "$epoch" "$version"
}

# The finished root filesystem reports the build's version: the version file
# and the string the touchscreen, the Web API and the Digital Factory
# connector report. No other test identity may appear in those programs.
deneb_version_check_rootfs() {
    local rootfs=$1 version=$2 found program other
    if ! found=$(deneb_version_read "$rootfs/$deneb_version_file"); then
        echo "version: missing or invalid /$deneb_version_file" >&2
        return 1
    fi
    if [[ $found != "$version" ]]; then
        echo "version: /$deneb_version_file says $found, the build is $version" >&2
        return 1
    fi
    for program in "${deneb_version_programs[@]}"; do
        # Each C string ends in NUL, so the exact version is one NUL-separated record.
        if [[ ! -f $rootfs/$program || -L $rootfs/$program ]] ||
           ! LC_ALL=C grep -azFxq -- "$version" "$rootfs/$program"; then
            echo "version: /$program does not report $version" >&2
            return 1
        fi
        other=$(LC_ALL=C grep -aoE -- "$deneb_version_test_pattern" "$rootfs/$program" |
                    grep -vFx -- "$version" | head -n1) || true
        if [[ -n $other ]]; then
            echo "version: /$program also carries $other" >&2
            return 1
        fi
    done
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return 0; fi
set -euo pipefail
case ${1-}:$# in
    resolve:3) deneb_version_resolve "${DENEB_RELEASE_VERSION-}" "$2" "$3" ;;
    release:2) deneb_version_release "$2" ;;
    metadata:2) deneb_version_metadata "$2" ;;
    agree:3) deneb_version_agree "$2" "$3" ;;
    record:7) deneb_version_record "${@:2}" ;;
    check-rootfs:3) deneb_version_check_rootfs "$2" "$3" ;;
    *)
        cat >&2 <<'EOF'
usage: image/version.sh resolve COMMIT DIRTY     (reads DENEB_RELEASE_VERSION)
       image/version.sh release VERSION
       image/version.sh metadata IMAGE_VERSION
       image/version.sh agree IMAGE_VERSION SIGNED_VERSION
       image/version.sh record VERSION COMMIT OPENWRT_TAG OPENWRT_COMMIT FEED_COMMIT SOURCE_DATE_EPOCH
       image/version.sh check-rootfs ROOTFS VERSION
EOF
        exit 2
        ;;
esac
