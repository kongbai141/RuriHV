# RuriHV
<img align="right" src="docs/RuriHV_Full.png" width="280" alt="RuriHV Banner">

**English** | [简体中文](./README_zh-CN.md)

A modular **ARMv9-A Non-Secure EL2 (`NS-EL2`)** hypervisor extension framework for **Android GKI 2.0 (`android17-6.18`, `pKVM`)**.

[![Build GKI](https://img.shields.io/github/actions/workflow/status/kongbai141/RuriHV/build-gki.yml?label=GKI%20Build&logo=linux&color=ec4899)](https://github.com/kongbai141/RuriHV/actions/workflows/build-gki.yml)
[![Build Manager](https://img.shields.io/github/actions/workflow/status/kongbai141/RuriHV/build-manager.yml?label=Manager%20CI&logo=android&color=f472b6)](https://github.com/kongbai141/RuriHV/actions/workflows/build-manager.yml)
![Arch: ARMv9-A EL2](https://img.shields.io/badge/Arch-ARMv9--A%20NS--EL2-db2777)
[![Kernel License: GPL v2](https://img.shields.io/badge/Kernel%20License-GPL%20v2-orange.svg?logo=gnu)](./LICENSE)

---

## Features

1. **Dynamic NS-EL2 `.ko` Module System**: Relocates and maps freestanding ARM64 `ELF64 ET_REL` modules directly into `NS-EL2` (`TTBR0_EL2`) at runtime without recompiling `vmlinux`, enforcing strict **`W^X` page isolation** (`PAGE_HYP_EXEC` / `RO` / `RW`) and **ARMv9 `BTI`** landing-pad verification.
2. **Pluggable Hypervisor Hook Bus ([`uapi/el2_module.h`](./uapi/el2_module.h))**:
   - Lower-EL synchronous exception interception (`register_trap_hook`) & clean EL1 fault reflection.
   - Host Stage-2 permission fault routing (`register_s2_perm_hook`) with `FEAT_ATS1A` (`AT S1E1A`) execute-only (XOM) address resolution.
   - Targeted `PGD` / cold-start `UID` task-switch notification (`register_ctx_switch_hook`) with zero idle trap overhead.
   - Register & `4032`-byte bidirectional shared-page RPC (`register_call_hook` / `RURIHV_PR_EL2_MOD_CALL`), 64-page Stage-2 page pool, 256-slot lock-free SPSC event ring, and cycle-accurate `CNTVOFF_EL2` compensation.
3. **Node-less `prctl` Transport & App Scope**: Communicates under stock `SELinux Enforcing` via `prctl(0x52555249)` (`'RURI'`) without exposing `/dev` or `sysfs` nodes, backed by an in-kernel UID allowlist (`Scope`).
4. **Rootless Early-Boot Autoloader & 3-Strike Anti-Brick Watchdog**: Persists enabled NS-EL2 `.ko` modules, `sepolicy.rule`, and optional companion lifecycle stages (`post-fs-data.sh` / `service.sh`) from the non-root Direct-Boot Manager prior to primary `zygote` execution — with automatic **Safe Mode** latch (`safe_mode = 1`, disabling all modules) after **3 consecutive failed boot attempts**.
5. **Compose Manager, WebUI Host & Static CLI**: Material 3 Jetpack Compose Manager (`io.rurihv.manager`) with `window.rurihv` WebUI module panels, paired with a zero-dependency static ARM64 CLI (`rurictl`).

---

## Compatibility

- **Official GKI Baseline**: Android GKI 2.0 **`android17-6.18`** (`Linux 6.18`, `4K` page size, `CONFIG_KVM=y` / `pKVM` enabled).
- **CPU Architecture**: `arm64-v8a` (**ARMv8.6-A / ARMv9-A** booting at `NS-EL2` with `FEAT_BTI` and `FEAT_ATS1A`).
- **Integration Modes**: In-tree GKI built-in (`CONFIG_RURIHV=y`, recommended) or out-of-tree Android DDK LKM (`rurihv.ko`, `CONFIG_RURIHV=m`).

---

## GKI Kernel Integration

RuriHV provides **3 standard GKI integration workflows**:

### 1. One-Line `setup.sh` (Recommended for Custom Kernel Trees)

Run from the root of your GKI workspace (containing `common/` or `drivers/`):

```bash
curl -LSs "https://raw.githubusercontent.com/kongbai141/RuriHV/main/kernel/setup.sh" | sh -s
```

Or from a local checkout:

```bash
./RuriHV/kernel/setup.sh
# Revert all changes cleanly:
./RuriHV/kernel/setup.sh --cleanup
```

### 2. Standalone Unified `.patch` (Zero Script Dependency)

Apply the self-contained patch directly onto an `android17-6.18` kernel tree (`common/`):

```bash
cd common
git apply /path/to/RuriHV/patches/android17-6.18-rurihv-standalone.patch
cat /path/to/RuriHV/patches/gki_defconfig.fragment >> arch/arm64/configs/gki_defconfig
```

*(If symlinking `drivers/rurihv` -> `RuriHV/kernel`, apply the minimal hook-only diff [`patches/android17-6.18-gki-hooks.patch`](./patches/android17-6.18-gki-hooks.patch) instead.)*

### 3. Automated GKI Builder (`AnyKernel3` & Generic `boot.img`)

```bash
# Build from a local AOSP android17-6.18 common/ tree:
./scripts/build_gki.sh --kernel-dir /path/to/common --pack-anykernel --pack-bootimg

# Or auto-clone official AOSP android17-6.18 and package AnyKernel3:
./scripts/build_gki.sh --clone --branch android17-6.18 --pack-anykernel --boot-only-compat
```

Outputs in `dist/gki/`:
- `Image`, `Image.gz`, `Image.lz4`
- `RuriHV-GKI-android17-6.18-AnyKernel3.zip`
- `boot-Image.img`, `boot-gz.img`, `boot-lz4.img` (standard AOSP `mkbootimg --header_version 4`)

### Out-of-Tree Android DDK Module (`rurihv.ko`)

```bash
./kernel/build-lkm.sh android17-6.18
```

---

## Building Userspace, Sample Module & Manager

```bash
# 1) Build sample NS-EL2 module package (hello-el2.zip) & verify ELF64 relocations
python3 modules/pack_modules.py
python3 tools/audit_el2_modules.py

# 2) Build Rust JNI bridge (librurihv_bridge.so)
cargo build --release --target aarch64-linux-android --manifest-path bridge/Cargo.toml
mkdir -p manager/app/src/main/jniLibs/arm64-v8a
cp bridge/target/aarch64-linux-android/release/librurihv_bridge.so \
   manager/app/src/main/jniLibs/arm64-v8a/librurihv_bridge.so

# 3) Build RuriHV Manager APK
cd manager && ./gradlew assembleRelease

# 4) Build static ARM64 CLI (rurictl)
$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android28-clang \
  -std=c11 -static -O2 -Wall -Wextra tools/rurictl.c -o dist/rurictl
```

---

## CLI Quickstart (`rurictl`)

```bash
adb push dist/rurictl /data/local/tmp/rurictl
adb shell chmod +x /data/local/tmp/rurictl

adb shell su -c "/data/local/tmp/rurictl info"
adb shell su -c "/data/local/tmp/rurictl insmod /data/local/tmp/hello_el2.ko"
adb shell su -c "/data/local/tmp/rurictl lsmod"
adb shell su -c "/data/local/tmp/rurictl call 1 0"
adb shell su -c "/data/local/tmp/rurictl rmmod 1"
```

---

## Documentation

- [NS-EL2 Module & WebUI Developer Guide](./docs/MODULE_SDK.md)
- [AI / LLM Agent Engineering Guide (`AGENTS.md`)](./AGENTS.md)
- [Contributing Guidelines](./CONTRIBUTING.md)

---

## License

- Files under [`kernel/`](./kernel) and [`patches/`](./patches) are licensed under [**GPL-2.0-only**](./LICENSE).
- All other components (`bridge/`, `manager/`, `tools/`, `samples/`, `modules/`) are licensed under **GPL-2.0-only / GPL-3.0-or-later** compatible terms.
