#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Standalone Standard GKI 2.0 Kernel Builder & Packager for RuriHV.
#
# Supports:
#   1. Applying standalone `patches/android17-6.18-rurihv-standalone.patch` (default)
#      or `kernel/setup.sh` onto an AOSP GKI `common/` kernel tree.
#   2. Building `Image`, `Image.gz`, and `Image.lz4` with Clang/LLVM + Rust.
#   3. Packaging standard `AnyKernel3.zip` (`osm0sis/AnyKernel3`) and/or generic
#      AOSP GKI Boot Image v4 (`mkbootimg --header_version 4`, zero OEM/AVB hacks).
#
# Examples:
#   ./scripts/build_gki.sh --kernel-dir /path/to/aosp/common --pack-anykernel
#   ./scripts/build_gki.sh --clone --branch android17-6.18 --pack-anykernel --pack-bootimg

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RURIHV_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

KERNEL_DIR="${KERNEL_DIR:-}"
OUT_DIR="${OUT_DIR:-$RURIHV_ROOT/dist/gki}"
BUILD_DIR="${BUILD_DIR:-}"
KMI="${KMI:-android17-6.18}"
AOSP_KERNEL_URL="${AOSP_KERNEL_URL:-https://android.googlesource.com/kernel/common}"
KERNEL_BRANCH="${KERNEL_BRANCH:-android17-6.18}"
INTEGRATION_MODE="patch"
DO_CLONE=0
BOOT_ONLY_COMPAT=0
DISABLE_RUST=0
PACK_ANYKERNEL=0
PACK_BOOTIMG=0
ANYKERNEL_DIR="${ANYKERNEL_DIR:-}"
MKBOOTIMG_BIN="${MKBOOTIMG_BIN:-mkbootimg}"
OS_VERSION="${OS_VERSION:-17.0.0}"
OS_PATCH_LEVEL="${OS_PATCH_LEVEL:-2026-11}"
BOOT_PART_SIZE="${BOOT_PART_SIZE:-67108864}"
JOBS="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 8)}"

usage() {
    cat <<EOF
Usage: $0 [options]

Options:
  --kernel-dir <path>      Path to AOSP GKI kernel source directory (common/)
  --clone                  Clone AOSP GKI kernel if --kernel-dir does not exist
  --branch <branch/tag>    AOSP kernel branch or commit (default: $KERNEL_BRANCH)
  --kmi <kmi>              Target KMI patch selector (default: $KMI)
  --mode <patch|setup>     Integration mode: standalone patch or kernel/setup.sh (default: patch)
  --build-dir <path>       Out-of-tree Kbuild O= directory (default: in-tree or <out-dir>/obj)
  --out-dir <path>         Artifact output directory (default: dist/gki)
  --boot-only-compat       Disable CONFIG_MODULE_SIG_PROTECT & -dirty for boot.img-only flashes
  --no-rust                Disable CONFIG_RUST if AOSP Rust/bindgen toolchain is not installed
  --pack-anykernel         Package standard AnyKernel3 flashable ZIP
  --anykernel-dir <path>   Existing AnyKernel3 template checkout (auto-cloned if omitted)
  --pack-bootimg           Package generic AOSP GKI Boot Header v4 images via mkbootimg
  --os-version <ver>       Generic GKI boot header os_version (default: $OS_VERSION)
  --os-patch-level <YYYY-MM> Generic GKI boot header os_patch_level (default: $OS_PATCH_LEVEL)
  -j, --jobs <N>           Parallel build jobs (default: $JOBS)
  -h, --help               Show this help message
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --kernel-dir)       KERNEL_DIR="$2"; shift 2 ;;
        --clone)            DO_CLONE=1; shift ;;
        --branch)           KERNEL_BRANCH="$2"; shift 2 ;;
        --kmi)              KMI="$2"; shift 2 ;;
        --mode)             INTEGRATION_MODE="$2"; shift 2 ;;
        --build-dir)        BUILD_DIR="$2"; shift 2 ;;
        --out-dir)          OUT_DIR="$2"; shift 2 ;;
        --boot-only-compat) BOOT_ONLY_COMPAT=1; shift ;;
        --no-rust)          DISABLE_RUST=1; shift ;;
        --pack-anykernel)   PACK_ANYKERNEL=1; shift ;;
        --anykernel-dir)    ANYKERNEL_DIR="$2"; shift 2 ;;
        --pack-bootimg)     PACK_BOOTIMG=1; shift ;;
        --os-version)       OS_VERSION="$2"; shift 2 ;;
        --os-patch-level)   OS_PATCH_LEVEL="$2"; shift 2 ;;
        -j|--jobs)          JOBS="$2"; shift 2 ;;
        -h|--help)          usage; exit 0 ;;
        *)                  echo "[ERROR] Unknown option: $1"; usage; exit 1 ;;
    esac
done

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

if [ -z "$KERNEL_DIR" ]; then
    if [ "$DO_CLONE" -eq 1 ]; then
        KERNEL_DIR="$OUT_DIR/common"
    else
        echo "[ERROR] Specify --kernel-dir <path> or pass --clone."
        exit 1
    fi
fi

if [ ! -d "$KERNEL_DIR" ]; then
    if [ "$DO_CLONE" -eq 1 ]; then
        echo "[+] Cloning AOSP GKI kernel ($AOSP_KERNEL_URL @ $KERNEL_BRANCH)..."
        git clone --depth=1 -b "$KERNEL_BRANCH" "$AOSP_KERNEL_URL" "$KERNEL_DIR"
    else
        echo "[ERROR] Kernel directory not found: $KERNEL_DIR"
        exit 1
    fi
fi

KERNEL_DIR="$(cd "$KERNEL_DIR" && pwd)"
if [ ! -f "$KERNEL_DIR/kernel/sys.c" ] && [ -f "$KERNEL_DIR/common/kernel/sys.c" ]; then
    KERNEL_DIR="$KERNEL_DIR/common"
fi

echo "[1/4] Integrating RuriHV into GKI tree ($KERNEL_DIR, mode=$INTEGRATION_MODE)..."
if [ "$INTEGRATION_MODE" = "patch" ]; then
    PATCH_FILE="$RURIHV_ROOT/patches/${KMI}-rurihv-standalone.patch"
    if [ ! -f "$PATCH_FILE" ]; then
        echo "[ERROR] Standalone patch not found: $PATCH_FILE"
        exit 1
    fi
    if [ ! -d "$KERNEL_DIR/drivers/rurihv" ]; then
        (cd "$KERNEL_DIR" && patch -p1 --forward < "$PATCH_FILE")
    else
        echo "[=] drivers/rurihv already present in $KERNEL_DIR; skipping patch apply."
    fi
elif [ "$INTEGRATION_MODE" = "setup" ]; then
    SETUP_ARGS="--copy"
    if [ "$BOOT_ONLY_COMPAT" -eq 1 ]; then
        SETUP_ARGS="$SETUP_ARGS --boot-only-compat"
    fi
    (cd "$KERNEL_DIR" && sh "$RURIHV_ROOT/kernel/setup.sh" $SETUP_ARGS)
else
    echo "[ERROR] Unsupported --mode '$INTEGRATION_MODE' (expected patch or setup)"
    exit 1
fi

if [ "$BOOT_ONLY_COMPAT" -eq 1 ] && [ -f "$KERNEL_DIR/scripts/setlocalversion" ]; then
    sed -i "s/printf '%s' -dirty/: # suppress -dirty/g" "$KERNEL_DIR/scripts/setlocalversion" || true
fi

MAKE_ARGS=(ARCH=arm64 LLVM=1 LLVM_IAS=1)
CFG_PATH="$KERNEL_DIR/.config"
KBOOT_DIR="$KERNEL_DIR/arch/arm64/boot"
if [ -n "$BUILD_DIR" ]; then
    mkdir -p "$BUILD_DIR"
    BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"
    MAKE_ARGS+=("O=$BUILD_DIR")
    CFG_PATH="$BUILD_DIR/.config"
    KBOOT_DIR="$BUILD_DIR/arch/arm64/boot"
fi

echo "[2/4] Configuring gki_defconfig + RuriHV fragment..."
make -C "$KERNEL_DIR" "${MAKE_ARGS[@]}" gki_defconfig

if [ -x "$KERNEL_DIR/scripts/config" ]; then
    "$KERNEL_DIR/scripts/config" --file "$CFG_PATH" \
        -e RURIHV \
        -e RURIHV_XOM_S2 \
        -d RURIHV_MISCDEV
    if [ "$BOOT_ONLY_COMPAT" -eq 1 ]; then
        "$KERNEL_DIR/scripts/config" --file "$CFG_PATH" \
            -d MODULE_SIG_PROTECT \
            -d MODULE_SIG_FORCE
    fi
    if [ "$DISABLE_RUST" -eq 1 ]; then
        "$KERNEL_DIR/scripts/config" --file "$CFG_PATH" -d RUST
    fi
else
    cat "$RURIHV_ROOT/patches/gki_defconfig.fragment" >> "$CFG_PATH"
fi
make -C "$KERNEL_DIR" "${MAKE_ARGS[@]}" olddefconfig

echo "[3/4] Compiling GKI Image with $JOBS threads..."
make -C "$KERNEL_DIR" -j"$JOBS" "${MAKE_ARGS[@]}" Image

RAW_IMAGE="$KBOOT_DIR/Image"
if [ ! -f "$RAW_IMAGE" ]; then
    echo "[ERROR] Kernel build did not produce $RAW_IMAGE"
    exit 1
fi

cp -f "$RAW_IMAGE" "$OUT_DIR/Image"
gzip -n -f -k -9 "$OUT_DIR/Image"
if command -v lz4 >/dev/null 2>&1; then
    lz4 -f -l -12 --favor-decSpeed "$OUT_DIR/Image" "$OUT_DIR/Image.lz4"
fi

KREL="$(make -s -C "$KERNEL_DIR" "${MAKE_ARGS[@]}" kernelrelease 2>/dev/null || echo "$KMI")"
echo "[+] Built kernelrelease: $KREL"

echo "[4/4] Packaging standard GKI artifacts..."
if [ "$PACK_ANYKERNEL" -eq 1 ]; then
    AK_WORK="$(mktemp -d)"
    if [ -n "$ANYKERNEL_DIR" ] && [ -d "$ANYKERNEL_DIR" ]; then
        cp -R "$ANYKERNEL_DIR/." "$AK_WORK/"
    else
        git clone --depth=1 https://github.com/osm0sis/AnyKernel3.git "$AK_WORK"
    fi
    rm -rf "$AK_WORK/.git" "$AK_WORK/.github" "$AK_WORK/README.md"
    cp -f "$RURIHV_ROOT/scripts/anykernel3/anykernel.sh" "$AK_WORK/anykernel.sh"
    cp -f "$OUT_DIR/Image" "$AK_WORK/Image"
    AK_ZIP="$OUT_DIR/RuriHV-GKI-${KMI}-AnyKernel3.zip"
    rm -f "$AK_ZIP"
    (cd "$AK_WORK" && zip -r9 -q "$AK_ZIP" .)
    rm -rf "$AK_WORK"
    echo "[OK] AnyKernel3 package: $AK_ZIP"
fi

if [ "$PACK_BOOTIMG" -eq 1 ]; then
    if ! command -v "$MKBOOTIMG_BIN" >/dev/null 2>&1; then
        echo "[ERROR] mkbootimg not found ($MKBOOTIMG_BIN). Install AOSP mkbootimg or set MKBOOTIMG_BIN."
        exit 1
    fi
    "$MKBOOTIMG_BIN" \
        --header_version 4 \
        --kernel "$OUT_DIR/Image" \
        --os_version "$OS_VERSION" \
        --os_patch_level "$OS_PATCH_LEVEL" \
        --output "$OUT_DIR/boot-Image.img"
    "$MKBOOTIMG_BIN" \
        --header_version 4 \
        --kernel "$OUT_DIR/Image.gz" \
        --os_version "$OS_VERSION" \
        --os_patch_level "$OS_PATCH_LEVEL" \
        --output "$OUT_DIR/boot-gz.img"
    if [ -f "$OUT_DIR/Image.lz4" ]; then
        "$MKBOOTIMG_BIN" \
            --header_version 4 \
            --kernel "$OUT_DIR/Image.lz4" \
            --os_version "$OS_VERSION" \
            --os_patch_level "$OS_PATCH_LEVEL" \
            --output "$OUT_DIR/boot-lz4.img"
    fi

    # Optional standard AOSP unsigned hash footer sizing if avbtool is in PATH
    if command -v avbtool >/dev/null 2>&1; then
        for bimg in "$OUT_DIR"/boot-*.img; do
            [ -f "$bimg" ] || continue
            avbtool add_hash_footer \
                --image "$bimg" \
                --partition_name boot \
                --partition_size "$BOOT_PART_SIZE"
        done
    fi
    echo "[OK] Generic GKI boot images generated in $OUT_DIR"
fi

(
    cd "$OUT_DIR"
    sha256sum Image* *.zip boot-*.img 2>/dev/null > SHA256SUMS || true
)

echo "[SUCCESS] GKI build artifacts ready in $OUT_DIR:"
ls -lh "$OUT_DIR"
