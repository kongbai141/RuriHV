# RuriHV NS-EL2 Module & WebUI Developer Guide

**RuriHV** enables dynamically loading freestanding ARM64 `ELF64 ET_REL` (`.ko`) modules directly into Non-Secure EL2 (`NS-EL2`) on Android GKI 2.0 (`pKVM`) kernels without recompiling `vmlinux`.

---

## 1. Module Package Layout (`.zip`)

A RuriHV module archive is a standard `.zip` file (or a standalone `.ko` file):

```text
my-el2-module.zip
├── module.prop            # Module metadata manifest
├── el2/
│   └── my_module.ko       # Freestanding ARM64 ELF64 ET_REL object
└── webroot/               # Optional embedded WebUI served at https://mui.rurihv.local/
    ├── index.html
    └── app.js
```

### `module.prop` Specification

```ini
id=my_module
name=My NS-EL2 Module
version=v1.0.0
versionCode=100
author=YourName
description=Example NS-EL2 hypervisor extension module
el2Module=el2/my_module.ko
webui=true
```

---

## 2. Writing an NS-EL2 Module in C (`uapi/el2_module.h`)

NS-EL2 runs in a freestanding `nVHE` / `pKVM` environment (`TTBR0_EL2`) with:
- **`CPTR_EL2.TFP = 1`** (no floating-point or SIMD/NEON instructions allowed: pass `-mgeneral-regs-only`).
- **`SCTLR_EL2.BT = 1`** (ARMv9 Branch Target Identification active: pass `-mbranch-protection=standard` so every entry function begins with `BTI C` or `PACIASP`).
- **Strict `W^X` Isolation**: RuriHV maps `.text*` as `PAGE_HYP_EXEC`, `.rodata*` as `PAGE_HYP_RO`, and `.data*` / `.bss*` as `PAGE_HYP` (`XN = 1`).

### Minimal Example

```c
#include "el2_module.h"

static const struct rurihv_el2_mod_api *g_api;

static __s64 my_on_call(__u32 cmd,
                        const __u64 args[4],
                        __u64 out_result[2],
                        __u8 *aux_buf,
                        __u32 aux_len)
{
    (void)aux_buf;
    (void)aux_len;
    if (cmd == 0U) {
        __u64 el = 0;
        __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
        out_result[0] = (el >> 2) & 0x3ULL; /* Returns 2 (EL2) */
        out_result[1] = args[0];
        return 0;
    }
    return -22;
}

int el2_mod_init(const struct pkvm_module_ops *ops,
                 const struct rurihv_el2_mod_api *api)
{
    (void)ops;
    if (!api || api->abi_version != RURIHV_EL2_MOD_ABI_VERSION)
        return -22;
    g_api = api;
    return api->register_call_hook(api->mod_id, my_on_call);
}

void el2_mod_exit(void)
{
    if (g_api)
        g_api->unregister_call_hook(g_api->mod_id);
    g_api = 0;
}
```

### Compiling with Clang

```bash
clang -target aarch64-linux-gnu -O2 -Wall -Wextra -Werror \
  -ffreestanding -fno-builtin -fno-pic -fno-common \
  -mcmodel=small -mgeneral-regs-only \
  -mbranch-protection=standard -fno-stack-protector \
  -I/path/to/RuriHV/uapi \
  -c my_module.c -o el2/my_module.ko

# Dry-run verify relocations, W^X page buckets, and BTI landing pads:
python3 tools/audit_el2_modules.py el2/my_module.ko
```

---

## 3. Runtime API Summary (`struct rurihv_el2_mod_api`)

| Category | Function | Description |
| :--- | :--- | :--- |
| **Hooks** | `register_trap_hook` | Intercept lower-EL synchronous traps (`ESR_EL2` / `FAR_EL2`) |
| **Hooks** | `register_s2_perm_hook` | Intercept Host Stage-2 permission faults + `FEAT_ATS1A` IPA resolver |
| **Hooks** | `register_ctx_switch_hook` | Receive targeted task-switch & cross-CPU IPI sync callbacks |
| **Hooks** | `register_call_hook` | Handle `RURIHV_PR_EL2_MOD_CALL` userspace RPCs |
| **Memory** | `kva_to_pa` / `read_kva` | Translate and read EL1 kernel virtual addresses safely via EL2 fixmap |
| **Memory** | `read_phys` / `write_phys` | Read/write physical memory pages with PoC cache maintenance |
| **Stage-2** | `alloc_s2_pages` / `reset_s2_pool` | Allocate zeroed 4KB pages from the pre-shared Stage-2 pool |
| **Control** | `update_context_watch` | Arm/disarm targeted `PGD` or cold-start `UID` task-switch filtering |
| **Control** | `is_uid_in_scope` | Query whether an Android app UID is authorized by the Manager Scope |
| **Timing** | `bind_target_cntvoff_ptr` | Bind per-context `CNTVOFF_EL2` cycle-accurate trap compensation |

---

## 4. WebUI JavaScript Bridge (`window.rurihv`)

When `webroot/index.html` is opened inside **RuriHV Manager**, Material You dynamic CSS variables (`--primaryColor`, `--surfaceContainer`, `--surfaceBright`, `--onSurface`, etc.) are automatically injected, along with `window.rurihv`:

- `window.rurihv.currentModuleId()` -> `string`
- `window.rurihv.currentModuleEl2Id()` -> `number` (`mod_id` in NS-EL2, or `0` if disabled)
- `window.rurihv.coreInfoJson()` -> JSON snapshot of `struct rurihv_core_info`
- `window.rurihv.lsmodJson()` -> JSON array of active NS-EL2 modules
- `window.rurihv.modCallJson(modId, cmd, arg0Hex)` -> Register RPC call
- `window.rurihv.modCallExJson(modId, cmd, a0Hex, a1Hex, a2Hex, a3Hex)` -> 4-argument Register RPC
- `window.rurihv.modCallAuxJson(modId, cmd, auxInHex, outCap)` -> Up to `4032`-byte bidirectional buffer RPC (`RURIHV_AUX_INOUT`)
- `window.rurihv.resolveModuleJson(tgid, fallbackUid, soName)` -> In-kernel VMA base lookup
- `window.rurihv.pollEventsJson(maxItems)` -> Drain 512-byte `struct rurihv_event` records from shared SPSC ring
- `window.rurihv.listInstalledAppsJson()` -> Installed Android packages (`label`, `packageName`, `uid`)
