#!/bin/sh
# sign-manifest.sh <private-key.pem> <manifest.json>  ->  <manifest.json>.sig
#
# Signature scheme (must match the firmware, InstallOs/ManifestVerify.c):
#   RSA-PSS, digest SHA-256, MGF1 with SHA-256, salt length 32 (= digest length; EDK2's RsaPssVerify requires it),
#   over the exact bytes of the manifest file. Signature length = modulus length (384 bytes for RSA-3072).
# The signature is verified again with the public key before the script exits.
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <private-key.pem> <manifest.json>" >&2; exit 2; }
KEY=$1; MAN=$2
PSS="-sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 -sigopt rsa_mgf1_md:sha256"
openssl dgst -sha256 -sign "$KEY" $PSS -out "$MAN.sig" "$MAN"
PUB=$(mktemp); trap 'rm -f "$PUB"' EXIT
openssl pkey -in "$KEY" -pubout -out "$PUB"
openssl dgst -sha256 -verify "$PUB" $PSS -signature "$MAN.sig" "$MAN" >/dev/null
echo "signed $MAN -> $MAN.sig ($(wc -c < "$MAN.sig") bytes, verified)"
