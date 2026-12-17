#!/bin/bash
# secrets-gate.sh <image.img> <secret-file>...
#
# Release gate: counts how often each secret occurs in a final image. Every count must be 0.
# Each secret file holds one secret (the whole file, trailing newline stripped), e.g. a Wi-Fi key,
# a board password, or a public SSH key. Secrets are never printed: only the file name and the count.
# Checks the raw image bytes (catches deleted files and slack space) and every file in the mounted
# partitions, plus things that must not exist in a fresh image (SSH host keys, authorized_keys,
# saved Wi-Fi connections, a machine-id). Run as root.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -uo pipefail
IMG=${1:?usage: secrets-gate.sh <image.img> <secret-file>...}; shift
[ $# -gt 0 ] || { echo "give at least one secret file"; exit 2; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
FAIL=0
T=$(mktemp -d); trap 'umount -q $T/p1 $T/p2 2>/dev/null; [ -n "${L:-}" ] && losetup -d $L; rmdir $T/p1 $T/p2 $T 2>/dev/null' EXIT

echo "== raw image: $(basename "$IMG")"
for f in "$@"; do
  s=$(tr -d '\n' < "$f")
  [ ${#s} -ge 6 ] || { echo "  $(basename "$f"): secret shorter than 6 characters - refusing (would match noise)"; FAIL=1; continue; }
  n=$(grep -a -o -F -- "$s" "$IMG" | wc -l)
  echo "  $(basename "$f"): $n"
  [ "$n" = 0 ] || FAIL=1
done

L=$(losetup -Prf --show "$IMG")
mkdir -p $T/p1 $T/p2
mount -o ro ${L}p1 $T/p1 && mount -o ro ${L}p2 $T/p2 || { echo "cannot mount the image partitions"; exit 2; }
echo "== files"
for f in "$@"; do
  s=$(tr -d '\n' < "$f"); [ ${#s} -ge 6 ] || continue
  n=$(grep -r -a -l -F -- "$s" $T/p1 $T/p2 2>/dev/null | wc -l)
  echo "  $(basename "$f"): in $n files"
  [ "$n" = 0 ] || FAIL=1
done
echo "== must not exist"
check() { local what=$1; shift; local hits=0; [ $# -gt 0 ] && hits=$(cd $T/p2 && ls -d "$@" 2>/dev/null | wc -l); echo "  $what: $hits"; [ "$hits" = 0 ] || FAIL=1; }
check "SSH host keys"           etc/ssh/ssh_host_*
check "authorized_keys"         root/.ssh/authorized_keys home/*/.ssh/authorized_keys
check "saved network logins"    etc/NetworkManager/system-connections/*
check "netplan Wi-Fi configs"   $(cd $T/p2 && grep -l -s -i "wifis:" etc/netplan/* 2>/dev/null)
m=$(stat -c %s $T/p2/etc/machine-id 2>/dev/null || echo 0); echo "  machine-id bytes: $m"; [ "$m" = 0 ] || FAIL=1
echo "== default login"
grep -q '^ubuntu:' $T/p2/etc/shadow && awk -F: '$1=="ubuntu"{print "  ubuntu: password change forced at first login: " ($3==0 ? "yes" : "NO")}' $T/p2/etc/shadow
awk -F: '$1=="ubuntu" && $3!=0{exit 1}' $T/p2/etc/shadow || FAIL=1

[ $FAIL = 0 ] && echo "PASS: no secrets, fresh-image state" || echo "FAIL"
exit $FAIL
