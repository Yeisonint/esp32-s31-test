#!/usr/bin/env bash
# Generate the self-signed ECDSA P-256 server certificate and key (DER) into $1.
# Called by the app build; the output stays in the build tree and is never committed.
set -euo pipefail
out="$1"
mkdir -p "$out"
umask 077
# Separate steps: "openssl req -keyout" always writes PEM, even with -outform DER.
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -outform DER -out "$out/key.der"
openssl req -x509 -new -key "$out/key.der" -keyform DER -sha256 -days 3650 \
	-subj "/CN=esp32s31.local" -addext "subjectAltName=DNS:esp32s31.local" \
	-outform DER -out "$out/cert.der"
