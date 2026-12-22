#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline authentication or comparison. Never unpack or run the supplied archive.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/build-first-install.sh
source "$here/build-first-install.sh"
usage() {
    fail 'usage: check-first-install.sh [--install] ARCHIVE.img SIGNED_UPDATE TRUSTED_PUBLIC_KEY
       check-first-install.sh [--install] --signature ARCHIVE.img SIGNATURE TRUSTED_PUBLIC_KEY
       check-first-install.sh [--install] --handoff ARCHIVE.img SIGNATURE SIGNED_UPDATE TRUSTED_PUBLIC_KEY
       check-first-install.sh [--install] --staged ARCHIVE.img SIGNATURE SIGNED_UPDATE TRUSTED_PUBLIC_KEY STAGING_DIRECTORY
Without --install the archive must be the verification-only package.'
}
# The caller states which package it expects. Nothing is read from the
# archive to decide, and each mode has its own signature record.
mode=verify-only
kind=verification-only
if [[ ${1-} == --install ]]; then
    mode=install
    kind=install
    shift
fi
signature=
update=
staged=
case ${1-} in
    --signature) [[ $# == 4 ]] || usage; shift; signature=$2; key=$3 ;;
    --staged)
        [[ $# == 6 && -n $6 ]] || usage
        staged=$6
        [[ $staged == /* ]] || staged=./$staged
        set -- "${@:1:5}"
        ;&
    --handoff)   [[ $# == 5 ]] || usage; shift; signature=$2; update=$3; key=$4 ;;
    *)           [[ $# == 3 ]] || usage; update=$2; key=$3 ;;
esac
archive=$1
while (( $# )); do
    file=$1
    shift
    [[ $file != - && -f $file && ! -L $file ]] || fail 'expected regular files without symlinks'
    for other in "$@"; do
        [[ ! $file -ef $other ]] || fail 'supply separate files'
    done
done

umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
# Both checks must see the same bytes, even if removable media changes.
# The 32 MiB cap allows tar overhead above the 0x1f30000 firmware limit.
head -c $((0x2000000 + 1)) < "$archive" > "$scratch/archive"
bytes=$(stat -c %s "$scratch/archive")
(( bytes > 0 && bytes <= 0x2000000 )) || fail 'invalid archive size'
# A PEM Ed25519 public key is about 113 bytes. Bound OpenSSL's input too.
head -c 4097 < "$key" > "$scratch/public"
(( $(stat -c %s "$scratch/public") <= 4096 )) || fail 'oversized public key'
archive_sha=$(digest "$scratch/archive")
if [[ -n $signature ]]; then
    read_update_key "$scratch/public" "$scratch/key"
    head -c 65 < "$signature" > "$scratch/archive.sig"
    archive_record "$mode" "$archive_sha" > "$scratch/record"
    verify_archive_signature "$scratch"
fi
if [[ -n $update ]]; then
    bash "$here/build-first-install.sh" "--$mode" "$update" "$scratch/public" "$scratch/rebuilt" >/dev/null
    expected=$scratch/rebuilt/$(archive_name "$mode")
    cmp -s "$expected" "$scratch/archive" || fail "archive differs from the $kind rebuild"
fi
if [[ -n $signature && -n $update ]]; then
    # Derive an independent manifest for the four files after transfer.
    # Only stream fixed members from the trusted local rebuild. Emit nothing
    # to stdout until both checks and every digest have succeeded.
    unset TAR_OPTIONS
    members=(update.sh manifest.txt firmware.bin legacy.info)
    if [[ -n $staged ]]; then
        # Check each component before traversing it, including paths with
        # a trailing slash. Keep the private directory stable during the check.
        rest=$staged/
        prefix=
        while [[ -n $rest ]]; do
            prefix+=${rest%%/*}
            [[ ! -L $prefix ]] || fail 'symlink in staging directory path'
            prefix+=/
            rest=${rest#*/}
        done
        [[ -d $staged ]] || fail 'expected a staging directory'
        # Stop at the first unexpected name, including hidden entries.
        exclude=()
        for member in "${members[@]}"; do
            [[ -e $staged/$member || -L $staged/$member ]] || fail 'unexpected staged member names'
            exclude+=('!' -name "$member")
        done
        extra=$(find "$staged" -mindepth 1 -maxdepth 1 "${exclude[@]}" -printf x -quit) ||
            fail 'cannot list staged files'
        [[ -z $extra ]] || fail 'unexpected staged member names'
    fi
    for member in "${members[@]}"; do
        hash=$(tar -xOf "$expected" "$member" | sha256sum)
        if [[ -n $staged ]]; then
            file=$staged/$member
            [[ ! -L $file && -f $file && $(stat -c %h -- "$file") == 1 ]] ||
                fail "expected a regular staged file without links: $member"
            # Every member is strictly smaller than its tar archive.
            actual=$(dd if="$file" iflag=nofollow,nonblock,fullblock,count_bytes \
                bs=64K count="$bytes" status=none | sha256sum) ||
                fail "cannot read staged file: $member"
            [[ $actual == "$hash" ]] || fail "staged file differs: $member"
        else
            printf '%s  %s\n' "${hash%% *}" "$member" >> "$scratch/members"
        fi
    done
    if [[ -n $staged ]]; then
        printf 'PASS: staged files match the signed %s archive and rebuild (%s bytes, SHA-256 %s)\n' "$kind" "$bytes" "$archive_sha"
        echo 'HOST only. No hardware action is authorized.'
        exit 0
    fi
    cat "$scratch/members" || fail 'cannot write handoff manifest'
    printf 'PASS: %s archive matches signature and rebuild (%s bytes, SHA-256 %s)\n' "$kind" "$bytes" "$archive_sha" >&2
    echo 'HOST only. Check the staged files separately. No hardware action is authorized.' >&2
    exit 0
elif [[ -n $signature ]]; then
    printf 'PASS: %s archive signature matches (%s bytes, SHA-256 %s)\n' "$kind" "$bytes" "$archive_sha"
else
    printf 'PASS: %s archive matches rebuild (%s bytes, SHA-256 %s)\n' "$kind" "$bytes" "$archive_sha"
fi
echo 'HOST only. No hardware action is authorized.'
