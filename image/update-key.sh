#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Write the image's trusted update key in the form OpenWrt's usign reads.
# The input is the Ed25519 public key in PEM form, the same file the host
# checkers take. The fingerprint is the first 8 bytes of the SHA-256 of the
# raw key, so the same key always gives the same file. Public keys only.
#
# usage: image/update-key.sh PUBLIC_KEY.pem COMMENT
set -euo pipefail
if [[ $# != 2 || -z $2 || $2 == *[[:cntrl:]]* ]]; then
    echo 'usage: update-key.sh PUBLIC_KEY.pem COMMENT' >&2
    exit 2
fi
[[ -f $1 && -r $1 ]] || { echo "cannot read public key: $1" >&2; exit 1; }
# Text before the PEM block is a comment. Accept exactly one block.
if [[ $(grep -c '^-----BEGIN' -- "$1") != 1 ]] ||
   ! hex=$(sed -n '/^-----BEGIN PUBLIC KEY-----$/,/^-----END PUBLIC KEY-----$/{/^-----/d;p}' -- "$1" |
           base64 -d 2>/dev/null | od -An -v -tx1 | tr -d ' \n') ||
   [[ ! $hex =~ ^302a300506032b6570032100([0-9a-f]{64})$ ]]; then
    echo "expected one Ed25519 public key in PEM form: $1" >&2
    exit 1
fi
bytes() {
    local hex=$1 out=''
    while [[ -n $hex ]]; do
        out+="\\x${hex:0:2}"
        hex=${hex:2}
    done
    printf '%b' "$out"
}
raw=${BASH_REMATCH[1]}
fingerprint=$(bytes "$raw" | sha256sum | cut -c1-16)
printf 'untrusted comment: %s\n%s\n' "$2" "$({ printf Ed; bytes "$fingerprint$raw"; } | base64 -w0)"
