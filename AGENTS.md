# AGENTS.md — RuriHV AI / LLM Engineering Guide

This document defines the architecture, invariants, build commands, and cross-layer synchronization rules for AI coding agents working on **RuriHV** or authoring **NS-EL2 `.ko` + WebUI extension modules** for RuriHV.

---

## 1. Project Identity & Scope Boundary

- **What RuriHV Is**: A module-agnostic **ARMv9-A Non-Secure EL2 (`NS-EL2`)** hypervisor extension framework for **Android GKI 2.0 (`android17-6.18`, `Linux 6.18`, `pKVM`)**.
- **Strict Scope Boundary**:
  - `kernel/` and `patches/` implement **only** the generic NS-EL2 `ELF64 ET_REL` module loader, `W^X` page donator, multi-module hook bus (`trap` / `s2_perm` / `ctx_switch` / `call`), 64-page Stage-2 page pool, 256-slot lock-free SPSC event ring, cycle-exact `CNTVOFF_EL2` compensation service, and `prctl(0x52555249)` (`'RURI'`) transport.
  - Domain-specific hypervisor capabilities (tracing, introspection, memory guards, instrumentation, custom hypercalls) **must not** be hardcoded into `kernel/`; implement them as standalone loadable NS-EL2 `.ko` modules targeting [`uapi/el2_module.h`](./uapi/el2_module.h).

---

## 2. Repository Map

| Path | Layer | Responsibility |
| :--- | :--- | :--- |
| `uapi/abi.h` | EL0 / EL1 / EL2 | Binary transport ABI (`RURIHV_PRCTL_OPTION = 0x52555249UL`, subcommands `1..12`, boot bundle / 3-strike guard ABI, fixed-size C structs with `_Static_assert` sizes, optional `/dev/rurihv` ioctl envelope). |
| `uapi/el2_module.h` | NS-EL2 SDK | Module runtime ABI (`RURIHV_EL2_MOD_ABI_VERSION = 2U`, `struct rurihv_el2_mod_api`, hook typedefs, `el2_mod_init` / `el2_mod_exit` signatures). |
| `kernel/rurihv_drv.c` | EL1 Kernel | `sys_prctl` supercall multiplexer, owner UID binding, UID scope allowlist, SPSC ring draining, in-kernel VMA base resolver, targeted task-switch filter, and pKVM HVC bootstrap. |
| `kernel/rurihv_boot_guard.h` | EL1 Kernel | Rootless early-boot `.ko` + companion stage autoloader (`fs/exec.c` DE-ready & primary `zygote` hooks) and 3-consecutive-boot-failure Safe Mode watchdog. |
| `kernel/rurihv_sepolicy.h` | EL1 Kernel | In-kernel module `sepolicy.rule` applier (`type`, `typeattribute`, `permissive`, `allow`, `dontaudit`) for GKI 6.18 `selinux_state.policy`. |
| `kernel/rurihv_el2_loader.h` | EL1 Kernel | In-kernel `ELF64 ET_REL` section bucketing (`EXEC` / `RO` / `RW`), `R_AARCH64_*` relocator, PLT veneer & `BTI C` entry stub emitter, and `TTBR0_EL2` page donation. |
| `kernel/rurihv_el2_glue.c` | NS-EL2 Core | Hypervisor runtime (`kvm_nvhe.o` `.hyp.text`): dynamic module VA/page mapping, BTI landing-pad validation, KCFI-exempt inline-asm module dispatch, Stage-2 pool, and `CNTVOFF_EL2` services. |
| `kernel/pkvm_offsets.h` | NS-EL2 Core | BTF-verified `struct pkvm_module_ops` byte offsets and raw `u32` Clang KCFI type hashes for `android17-6.18`. |
| `kernel/setup.sh` | Build / GKI | Idempotent GKI 2.0 in-tree integrator and exact `--cleanup` reverter. |
| `kernel/build-lkm.sh` | Build / DDK | Out-of-tree Android DDK LKM builder (`rurihv.ko`, `CONFIG_RURIHV=m`). |
| `patches/` | GKI Patches | Self-contained `android17-6.18-rurihv-standalone.patch`, hook-only `android17-6.18-gki-hooks.patch`, and `gki_defconfig.fragment`. |
| `scripts/build_gki.sh` | Build / GKI | Automated AOSP GKI kernel builder and `AnyKernel3` / generic `mkbootimg` v4 packager. |
| `scripts/gen_gki_patches.sh` | Build / GKI | Regenerates `patches/*.patch` from `kernel/setup.sh` against a clean `android17-6.18` `common/` tree. |
| `bridge/` | EL0 Rust / JNI | Zero-dependency Rust transport client (`librurihv_bridge.so`) with `loopback_sim` host unit-test fallback. |
| `manager/` | Android App | Jetpack Compose Material 3 Manager (`io.rurihv.manager`) + `https://mui.rurihv.local/` WebView host exposing `window.rurihv`. |
| `samples/hello_el2.c` | NS-EL2 Sample | Reference freestanding NS-EL2 `.ko` module implementing `el2_mod_init`, `el2_mod_exit`, and `register_call_hook`. |
| `modules/` | Module Pack | `hello_el2` module manifest/WebUI (`modules/hello_el2/`) and cross-platform packager (`modules/pack_modules.py`). |
| `tools/rurictl.c` | EL0 CLI | Zero-dependency static C11 ARM64 CLI for `prctl` / `/dev/rurihv` supercalls. |
| `tools/audit_el2_modules.py` | Verifier | Offline dry-run verifier for NS-EL2 `.ko` `ELF64` relocations, `W^X` page buckets, external symbol allowlist, and `BTI` prologues. |
| `tools/btf-inspect/` | Host Tool | Rust binary inspector that extracts `vmlinux` BTF struct offsets and raw `[fn - 4]` KCFI `u32` hashes directly from an ARM64 GKI `Image`. |

---

## 3. Hard Hardware & Hypervisor Invariants (CRITICAL)

Violating any rule below causes an immediate `hyp_panic`, `BRK #0x8228` KCFI trap, `BTI` fault, or infinite Stage-2 fault deadlock on physical ARMv9 hardware:

### 3.1 Zero FP / SIMD / NEON at `NS-EL2` (`CPTR_EL2.TFP = 1`)
- Linux `nVHE` / `pKVM` runs with floating-point/SIMD trapped and does not save host `V0..V31` on fast hyp entries.
- **Rule**: Every translation unit executing at `NS-EL2` (`kernel/rurihv_el2_glue.c`, `samples/*.c`, and any custom NS-EL2 `.ko` or Rust `no_std` staticlib) **must** compile with `-mgeneral-regs-only` (or `-C target-feature=-neon,-fp-armv8,+strict-align` for `aarch64-unknown-none-softfloat`). Verify zero `q0..q31` / `v0..v31` instructions exist in `.text` / `.hyp.text`.

### 3.2 ARMv9 `BTI` (`SCTLR_EL2.BT = 1`) & Clang `KCFI`
- **BTI Landing Pads**: Every function entered via indirect branch at `NS-EL2` (`el2_mod_init`, `el2_mod_exit`, `trap_hook`, `s2_perm_hook`, `resolve_ipa_hook`, `host_s2_sync_hook`, `ctx_switch_hook`, `cpu_sync_hook`, `call_hook`) **must** begin with a valid ARMv9 BTI/PAC instruction (`BTI C` `0xd503245f`, `BTI JC` `0xd50324df`, `PACIASP` `0xd503233f`, `PACIBSP` `0xd503237f`). Always pass `-mbranch-protection=standard`. `is_valid_mod_bti_target()` in `kernel/rurihv_el2_glue.c` enforces this at hook registration time.
- **KCFI Boundary**:
  - `vmlinux` `.hyp.text` enforces Clang KCFI (`LDUR W16, [X8, #-4]`) on indirect calls.
  - Dynamically loaded freestanding `.ko` modules are invoked from `rurihv_el2_glue.c` exclusively through the `call_mod_*_nokcfi()` inline-assembly `blr` wrappers. Do **not** replace those wrappers with C function-pointer calls in KCFI-instrumented EL2 code.
  - Never hand-convert signed decimal KCFI type IDs to hex; always read raw little-endian `u32` words from the compiled kernel binary via `tools/btf-inspect`.

### 3.3 Strict `nVHE` Address-Space Isolation (`TTBR0_EL2` vs `TTBR1_EL1`)
- `NS-EL2` runs on its own page tables (`TTBR0_EL2`). Dereferencing an unpinned `EL1` virtual address (`0xffffffc0...` or `0xffffff80...`) faults immediately.
- **Rules**:
  - Long-lived shared pages between EL1 and EL2 (`cfg`, `ring`, `aux`, `s2_pool`) must be shared + pinned (`pin_shared_mem`) and accessed at `pa_to_hyp_va(pa)`.
  - Transient reads/writes to physical memory or EL1 kernel structs (`task_struct`, `mm_struct`, `cred`) must use `api->read_phys`, `api->write_phys`, or `api->read_kva` (which maps 4 KB pages through `ops->fixmap_map` / `fixmap_unmap` and flushes D-cache to PoC on writes).
  - Always distinguish kernel image symbols (`pa = kva - kimage_voffset`) from linear-map heap allocations (`pa = (kva - page_offset) + memstart_addr`).
  - Never use `AT S1E0R/W` during a cross-process supercall from the Manager/CLI process to translate another process's user VA (`TTBR0_EL1` points to the caller, not the target); walk the target process's `PGD` PA in software.

### 3.4 Android `--execute-only` (XOM) + `EPAN` Stage-2 Instruction Faults
- Android user-space `.so` `.text` segments are mapped `--execute-only` (no Stage-1 read permission) with `SCTLR_EL1.EPAN = 1`.
- Executing `AT S1E1R` on an XOM instruction fault (`EC = 0x20`) sets `PAR_EL1.F = 1`; if unhandled, `pKVM` `handle_host_mem_abort` treats it as a transient race and `eret`s to the same PC in an infinite loop.
- **Rule**: Modules intercepting Stage-2 faults on user code pages must provide a `resolve_ipa_fn` to `api->register_s2_perm_hook` that resolves `FAR_EL2 -> IPA` via software Stage-1 walk or ARMv8.6+/v9 `FEAT_ATS1A` (`AT S1E1A`).

---

## 4. Authoring an NS-EL2 Module (`.ko` + `.zip` + WebUI)

### 4.1 Required Clang Flags for NS-EL2 `.ko`
Compile freestanding C11/C17 into an `ELF64 ET_REL` object (`.ko`):

```bash
clang -target aarch64-linux-gnu -O2 -Wall -Wextra -Werror \
  -ffreestanding -fno-builtin -fno-pic -fno-common \
  -mcmodel=small -mgeneral-regs-only \
  -mbranch-protection=standard -fno-stack-protector \
  -I/path/to/RuriHV/uapi \
  -c my_module.c -o el2/my_module.ko
```

- **Loader Constraints (`kernel/rurihv_el2_loader.h` & `tools/audit_el2_modules.py`)**:
  - `W^X` layout: `.text*` -> `PAGE_HYP_EXEC`, `.rodata*` -> `PAGE_HYP_RO`, `.data*`/`.bss*` -> `PAGE_HYP` (`XN = 1`), up to `RURIHV_MAX_EL2_MOD_PAGES` (`256` pages = 1 MiB) per module and `RURIHV_MAX_EL2_MODS` (`16`) concurrent modules.
  - Forbidden in `.ko`: `-fpic` / GOT relocations, `SHN_COMMON` tentative globals (`-fno-common` is mandatory), and arbitrary Linux kernel symbol imports.
  - Allowed external symbols: `module_ops` / `pkvm_ops`, `memcpy`, `memset`, `memcmp`, `bcmp`, `memmove` (and `__` / `__kvm_nvhe_` variants). Use `const struct rurihv_el2_mod_api *api` (`x1` in `el2_mod_init(ops, api)`) for all hypervisor hooks and memory/timing helpers.
  - RPC auxiliary buffer (`RURIHV_PR_EL2_MOD_CALL`): `aux_buf` points to bytes `[0 .. 4031]` (`RURIHV_EL2_MAX_AUX_BYTES = 4032`) of the pinned shared auxiliary page; bytes `[4032 .. 4095]` are reserved by the framework for register marshaling.

### 4.2 Module Archive Structure (`.zip`)
```text
my-module.zip
├── module.prop          # id=, name=, version=, versionCode=, author=, description=, el2Module=el2/my_module.ko, webui=true
├── el2/
│   └── my_module.ko     # Verified by: python3 tools/audit_el2_modules.py el2/my_module.ko
└── webroot/             # Optional WebUI served at https://mui.rurihv.local/index.html
    └── index.html       # Uses injected Material 3 CSS vars + window.rurihv.* JS bridge
```

See [`docs/MODULE_SDK.md`](./docs/MODULE_SDK.md) and [`samples/hello_el2.c`](./samples/hello_el2.c) for complete C and `window.rurihv` JavaScript examples.

---

## 5. Cross-Layer Modification & Sync Rules

1. **Changing `uapi/abi.h`**:
   - Maintain 64-bit natural alignment and update `_Static_assert(sizeof(...) == ...)` checks.
   - Mirror struct layouts and compile-time `size_of` assertions in `bridge/src/transport.rs` and `bridge/src/ring.rs`.
   - Keep JSON keys synchronized across `bridge/src/lib.rs`, `manager/app/src/main/cpp/rurihv_jni.cpp`, `manager/app/src/main/java/io/rurihv/manager/domain/model/FrameworkModels.kt`, `RuriHvJsInterface.kt`, and `tools/rurictl.c`.
2. **Changing `kernel/` or `uapi/`**:
   - Ensure both **in-tree GKI mode** (`CONFIG_RURIHV=y`, `#ifndef MODULE`) and **out-of-tree DDK LKM mode** (`CONFIG_RURIHV=m`, `#ifdef MODULE`) compile cleanly with Clang (`LLVM=1`, `-Wall -Werror`).
   - Do not reference unexported GKI kernel symbols (such as `kvm_update_va_mask` via EL1 `kern_hyp_va()`) inside `#ifdef MODULE` paths.
   - Regenerate `patches/android17-6.18-gki-hooks.patch` and `patches/android17-6.18-rurihv-standalone.patch` via:
     ```bash
     ./scripts/gen_gki_patches.sh /path/to/clean/android17-6.18/common android17-6.18
     ```
   - Verify `kernel/setup.sh` + `kernel/setup.sh --cleanup` leaves `0` dirty files in `git status`.
3. **File Hygiene**:
   - Keep shell scripts (`*.sh`, `gradlew`), `Makefile`, `Kbuild`, `Kconfig`, and `.fragment` files formatted with LF (`\n`) line endings.
   - Never commit compiled binaries (`.ko`, `.o`, `.so`, `.apk`, `.zip`), keystores, or machine-specific paths (`local.properties`, `org.gradle.java.home`).

---

## 6. Verification Checklist Before Finishing Tasks

Run the applicable checks below before declaring any change complete:

```bash
# 1. Sample NS-EL2 module build & ELF64 / W^X / BTI dry-run audit
python3 modules/pack_modules.py --out-dir dist/modules
python3 tools/audit_el2_modules.py
rm -rf modules/hello_el2/el2

# 2. Rust user-space bridge unit tests & BTF inspector compile check
cargo test --manifest-path bridge/Cargo.toml
cargo check --manifest-path tools/btf-inspect/Cargo.toml

# 3. Static ARM64 CLI compile check (with Android NDK Clang)
$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android28-clang \
  -std=c11 -static -O2 -Wall -Wextra -Werror tools/rurictl.c -o dist/rurictl-arm64

# 4. Android Manager release build (after copying librurihv_bridge.so to app/src/main/jniLibs/arm64-v8a/)
cd manager && ./gradlew assembleRelease

# 5. Standalone GKI patch header & apply verification
git apply --stat patches/android17-6.18-gki-hooks.patch
git apply --stat patches/android17-6.18-rurihv-standalone.patch
```
