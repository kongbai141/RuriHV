# Contributing to RuriHV

Thank you for your interest in contributing to **RuriHV**. Because RuriHV operates directly across `EL1` (`Linux 6.18` GKI) and `NS-EL2` (`pKVM` hypervisor), contributions must adhere strictly to architectural safety and build reproducibility requirements.

## Architectural Constraints

1. **Pure Framework Boundary**:
   - `kernel/` and `patches/` implement only the module-agnostic NS-EL2 loader, hook bus, shared memory ring/pool, and `prctl` transport. Domain-specific hypervisor modules belong in standalone module repositories targeting `uapi/el2_module.h`.
2. **NS-EL2 Execution Rules**:
   - Code running at `NS-EL2` (`kernel/rurihv_el2_glue.c`, `samples/*.c`) must compile with `-mgeneral-regs-only` (zero FP/SIMD/NEON instructions) and `-mbranch-protection=standard` (valid `BTI C` / `PACIASP` prologues).
   - Never dereference unpinned `EL1` virtual addresses from `NS-EL2`; always pin shared memory via `pkvm_module_ops->pin_shared_mem` or translate physical pages through `fixmap_map` / `fixmap_unmap`.
   - Maintain strict `W^X` separation (`PAGE_HYP_EXEC`, `PAGE_HYP_RO`, `PAGE_HYP`).

## Verification Before Submitting a Pull Request

- **GKI Standalone Patch Sync**:
  If you modify any file under `kernel/` or `uapi/`, regenerate `patches/*.patch` via `./scripts/gen_gki_patches.sh` against a clean `android17-6.18` checkout and verify `git apply --check`.
- **NS-EL2 Module Audit**:
  ```bash
  python3 modules/pack_modules.py
  python3 tools/audit_el2_modules.py
  ```
- **Rust Bridge & Tooling**:
  ```bash
  cargo test --manifest-path bridge/Cargo.toml
  cargo check --manifest-path tools/btf-inspect/Cargo.toml
  ```
- **Android Manager**:
  ```bash
  cd manager && ./gradlew assembleRelease
  ```

## Licensing

- All contributions under `kernel/` and `patches/` are licensed under **GPL-2.0-only**.
- Userspace components (`bridge/`, `manager/`, `tools/`, `samples/`) must be compatible with **GPL-2.0-only / GPL-3.0-or-later**.
