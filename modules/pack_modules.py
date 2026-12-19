#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Cross-platform builder and packager for RuriHV NS-EL2 sample module (`hello-el2.zip`).
Discovers `clang` from `$LLVM_BIN`, `$ANDROID_NDK_HOME`, `$ANDROID_NDK_ROOT`,
`$ANDROID_SDK_ROOT`, or `$PATH`.
"""

import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ASSETS_MOD_DIR = ROOT / "manager" / "app" / "src" / "main" / "assets" / "modules"


def find_llvm_tool(name: str) -> str:
    exe = f"{name}.exe" if sys.platform == "win32" else name
    search_dirs: list[pathlib.Path] = []

    if os.environ.get("LLVM_BIN"):
        search_dirs.append(pathlib.Path(os.environ["LLVM_BIN"]))

    for ndk_var in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "NDK_HOME"):
        ndk = os.environ.get(ndk_var)
        if ndk:
            prebuilt = pathlib.Path(ndk) / "toolchains" / "llvm" / "prebuilt"
            if prebuilt.is_dir():
                for host_dir in sorted(prebuilt.iterdir(), reverse=True):
                    if (host_dir / "bin" / exe).is_file():
                        search_dirs.append(host_dir / "bin")

    sdk_candidates: list[pathlib.Path] = []
    for sdk_var in ("ANDROID_SDK_ROOT", "ANDROID_HOME"):
        sdk = os.environ.get(sdk_var)
        if sdk:
            sdk_candidates.append(pathlib.Path(sdk))
    if sys.platform == "win32" and os.environ.get("LOCALAPPDATA"):
        sdk_candidates.append(pathlib.Path(os.environ["LOCALAPPDATA"]) / "Android" / "Sdk")
    sdk_candidates.append(pathlib.Path.home() / "Android" / "Sdk")
    sdk_candidates.append(pathlib.Path.home() / "Library" / "Android" / "sdk")

    for sdk_path in sdk_candidates:
        if (sdk_path / "ndk").is_dir():
            for ndk_dir in sorted((sdk_path / "ndk").iterdir(), reverse=True):
                prebuilt = ndk_dir / "toolchains" / "llvm" / "prebuilt"
                if prebuilt.is_dir():
                    for host_dir in sorted(prebuilt.iterdir(), reverse=True):
                        if (host_dir / "bin" / exe).is_file():
                            search_dirs.append(host_dir / "bin")

    for d in search_dirs:
        cand = d / exe
        if cand.is_file():
            return str(cand)

    which_hit = shutil.which(name)
    if which_hit:
        return which_hit

    raise SystemExit(
        f"[ERROR] Required LLVM tool '{name}' not found. "
        "Set LLVM_BIN or ANDROID_NDK_HOME, or install clang in PATH."
    )


def build_hello_el2(clang: str) -> None:
    el2_dir = ROOT / "modules" / "hello_el2" / "el2"
    el2_dir.mkdir(parents=True, exist_ok=True)
    ko_out = el2_dir / "hello_el2.ko"
    subprocess.check_call([
        clang,
        "-target", "aarch64-linux-gnu",
        "-O2", "-Wall", "-Wextra", "-Werror",
        "-ffreestanding", "-fno-builtin", "-fno-pic", "-fno-common",
        "-mcmodel=small", "-mgeneral-regs-only",
        "-mbranch-protection=standard", "-fno-stack-protector",
        f"-I{ROOT / 'uapi'}",
        "-c", str(ROOT / "samples" / "hello_el2.c"),
        "-o", str(ko_out),
    ])


def zip_module_dir(mod_dir: pathlib.Path, zip_path: pathlib.Path) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for rel_sub in ["module.prop", "el2", "webroot"]:
            target = mod_dir / rel_sub
            if target.is_file():
                zf.write(target, arcname=rel_sub)
            elif target.is_dir():
                for p in sorted(target.rglob("*")):
                    if p.is_file():
                        zf.write(p, arcname=p.relative_to(mod_dir).as_posix())
    print(f"[OK] Packaged {zip_path} ({zip_path.stat().st_size} bytes)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Build and package RuriHV NS-EL2 sample module ZIP")
    ap.add_argument(
        "--out-dir",
        type=pathlib.Path,
        default=ROOT / "dist" / "modules",
        help="Output directory for built module .zip archives (default: dist/modules)",
    )
    ap.add_argument(
        "--stage-assets",
        action="store_true",
        help="Optionally bundle hello-el2.zip into manager/app/src/main/assets/modules",
    )
    args = ap.parse_args()

    clang = find_llvm_tool("clang")
    build_hello_el2(clang)

    hello_zip = args.out_dir / "hello-el2.zip"
    zip_module_dir(ROOT / "modules" / "hello_el2", hello_zip)

    if ASSETS_MOD_DIR.exists():
        shutil.rmtree(ASSETS_MOD_DIR)
    if args.stage_assets:
        ASSETS_MOD_DIR.mkdir(parents=True, exist_ok=True)
        shutil.copy2(hello_zip, ASSETS_MOD_DIR / "hello-el2.zip")
        print(f"[OK] Staged hello-el2.zip into {ASSETS_MOD_DIR}")


if __name__ == "__main__":
    main()
