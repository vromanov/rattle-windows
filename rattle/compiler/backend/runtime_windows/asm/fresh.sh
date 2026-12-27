#!/bin/sh
# Added in a fork of github.com/qubitpage/rattle-windows: see NOTICE.
# src/blobs.rt holds the machine code of the files below, and says of which bytes of them it was made. This fails when
# they have changed since, which asm/build.sh cures. Its word is the blobs.rt to look at.
set -eu
case $1 in /*) blobs=$1 ;; *) blobs=$PWD/$1 ;; esac
cd "$(dirname "$0")"
now=$(cat emu.c dispatch.S prestart.S imports.py link.ld blobs.py | sha256sum | cut -d' ' -f1)
if ! grep -q "^//! Made from sources with SHA-256 $now\$" "$blobs"; then
    echo "$1 is stale: it wasn't made from the files in asm/ as they are now. Run asm/build.sh." >&2
    exit 1
fi
echo "$now"
