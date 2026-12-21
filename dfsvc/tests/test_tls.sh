#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

set -eu

fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
trap 'exit 1' HUP INT TERM
mkdir "$fixture/trusted" "$fixture/untrusted"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
    -subj /CN=localhost -addext subjectAltName=DNS:localhost,DNS:deneb3d.dev \
    -keyout "$fixture/server.key" -out "$fixture/trusted/server.crt"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
    -subj /CN=localhost -addext subjectAltName=DNS:localhost \
    -keyout "$fixture/local.key" -out "$fixture/local.crt"
test_bin=$(realpath "$1")
(cd "$fixture" && "$test_bin" trusted/server.crt server.key trusted untrusted)
