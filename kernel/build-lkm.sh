#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Standard Android DDK out-of-tree LKM builder (modeled on BakaSU kernel/build-all.sh).
set -euo pipefail

KMIS="${1:-android17-6.18}"
cd "$(dirname "$(readlink -f "$0")")/.."

mkdir -p out
for kmi in $KMIS; do
    echo "========== Building rurihv.ko for $kmi =========="
    ODIR="$(realpath .)/out/$kmi"
    mkdir -p "$ODIR"
    if ddk build "$kmi" \
        -e CONFIG_RURIHV=m \
        -e CONFIG_RURIHV_XOM_S2=y \
        -e CONFIG_RURIHV_MISCDEV=n \
        -- \
        "ODIR=$ODIR" \
        -C kernel; then
        if [ -f "$ODIR/rurihv.ko" ]; then
            cp "$ODIR/rurihv.ko" "out/rurihv-${kmi}.ko"
            llvm-strip -d "out/rurihv-${kmi}.ko"
            echo "[OK] Built out/rurihv-${kmi}.ko"
        fi
    else
        echo "[ERROR] DDK build failed for $kmi"
        exit 1
    fi
done

ls -lh out/rurihv-*.ko
