#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Regenerates standalone GKI unified diff patches in `patches/` from a clean
# AOSP `android17-6.18` Linux kernel git checkout (`common/`).
#
# Usage:
#   ./scripts/gen_gki_patches.sh /path/to/clean/common [kmi-tag]

set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <clean-kernel-dir> [kmi-tag]"
    echo "Example: $0 ./common android17-6.18"
    exit 1
fi

KERNEL_SRC="$(cd "$1" && pwd)"
KMI_TAG="${2:-android17-6.18}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RURIHV_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
PATCH_DIR="$RURIHV_ROOT/patches"

mkdir -p "$PATCH_DIR"

WORK_TMP="$(mktemp -d)"
trap 'rm -rf "$WORK_TMP"' EXIT

HOOK_FILES=(
    "drivers/Makefile"
    "drivers/Kconfig"
    "kernel/sys.c"
    "fs/exec.c"
    "arch/arm64/kernel/process.c"
    "arch/arm64/kvm/hyp/nvhe/Makefile"
    "arch/arm64/kvm/hyp/nvhe/mem_protect.c"
    "arch/arm64/kvm/hyp/nvhe/switch.c"
    "arch/arm64/kvm/hyp/nvhe/host.S"
    "lib/vdso/gettimeofday.c"
)

mkdir -p "$WORK_TMP/common"
for rel in "${HOOK_FILES[@]}"; do
    if [ ! -f "$KERNEL_SRC/$rel" ]; then
        echo "[ERROR] Missing expected kernel source file: $KERNEL_SRC/$rel"
        exit 1
    fi
    mkdir -p "$WORK_TMP/common/$(dirname "$rel")"
    cp "$KERNEL_SRC/$rel" "$WORK_TMP/common/$rel"
    chmod 0644 "$WORK_TMP/common/$rel"
done

(
    cd "$WORK_TMP/common"
    git init -q
    git config core.autocrlf false
    git config user.name "RuriHV Builder"
    git config user.email "noreply@rurihv.invalid"
    git add .
    git commit -q -m "baseline"
)

(
    cd "$WORK_TMP"
    sh "$RURIHV_ROOT/kernel/setup.sh" --copy >/dev/null
    rm -rf "$RURIHV_ROOT/kernel/.bundled"
    # Keep standalone drivers/rurihv lean (exclude out-of-tree helpers & setup.sh)
    rm -f "$WORK_TMP/common/drivers/rurihv/setup.sh" \
          "$WORK_TMP/common/drivers/rurihv/build-lkm.sh" \
          "$WORK_TMP/common/drivers/rurihv/Makefile" \
          "$WORK_TMP/common/drivers/rurihv/gki_rurihv.fragment"
    rm -rf "$WORK_TMP/common/drivers/rurihv/hyp"
    find "$WORK_TMP/common/drivers/rurihv" -type f -exec chmod 0644 {} +
)

(
    cd "$WORK_TMP/common"
    git diff --no-color > "$PATCH_DIR/${KMI_TAG}-gki-hooks.patch"
    git add -N drivers/rurihv
    git diff --no-color > "$PATCH_DIR/${KMI_TAG}-rurihv-standalone.patch"
)

echo "[OK] Generated:"
ls -lh "$PATCH_DIR/${KMI_TAG}-gki-hooks.patch" "$PATCH_DIR/${KMI_TAG}-rurihv-standalone.patch"
