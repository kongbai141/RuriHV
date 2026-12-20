#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# RuriHV GKI 2.0 in-tree integration script (modeled on BakaSU kernel/setup.sh).
# Run from the GKI workspace root (containing `common/` or `drivers/`):
#   curl -LSs "https://raw.githubusercontent.com/<owner>/RuriHV/main/kernel/setup.sh" | sh -s
#   ./RuriHV/kernel/setup.sh
#   ./RuriHV/kernel/setup.sh --cleanup

set -eu

GKI_ROOT=$(pwd)
RURIHV_REPO_URL="${RURIHV_REPO_URL:-https://github.com/kongbai141/RuriHV.git}"

resolve_rurihv_root() {
	case "$0" in
		*setup.sh)
			SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
			CANDIDATE=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
			if [ -f "$CANDIDATE/kernel/Kbuild" ] && [ -f "$CANDIDATE/uapi/abi.h" ]; then
				RURIHV_ROOT="$CANDIDATE"
				return 0
			fi
			;;
	esac
	RURIHV_ROOT=""
}

resolve_rurihv_root

display_usage() {
	echo "Usage: $0 [--cleanup | --submodule | --copy | --boot-only-compat | <commit-or-tag>]"
	echo "  (no args):            Sets up or updates RuriHV in GKI tree (CONFIG_RURIHV=y)."
	echo "  <commit-or-tag>:      Clones/updates RuriHV to specified branch, tag, or commit."
	echo "  --copy:               Copies kernel/ sources into drivers/rurihv instead of symlinking."
	echo "  --submodule:          Adds RuriHV as a git submodule in GKI_ROOT."
	echo "  --boot-only-compat:   Disables CONFIG_MODULE_SIG_PROTECT & -dirty for boot.img-only flashes."
	echo "  --cleanup:            Reverts all RuriHV modifications from the GKI kernel source tree."
	echo "  -h, --help:           Displays this usage information."
}

initialize_variables() {
	if [ -d "$GKI_ROOT/common/drivers" ] && [ -f "$GKI_ROOT/common/kernel/sys.c" ]; then
		KERNEL_DIR="$GKI_ROOT/common"
	elif [ -d "$GKI_ROOT/drivers" ] && [ -f "$GKI_ROOT/kernel/sys.c" ]; then
		KERNEL_DIR="$GKI_ROOT"
	else
		echo '[ERROR] GKI kernel root ("common/drivers" or "drivers") not found from current directory.'
		exit 127
	fi

	DRIVER_DIR="$KERNEL_DIR/drivers"
	DRIVER_MAKEFILE="$DRIVER_DIR/Makefile"
	DRIVER_KCONFIG="$DRIVER_DIR/Kconfig"
	KERNEL_SYS_C="$KERNEL_DIR/kernel/sys.c"
	FS_EXEC_C="$KERNEL_DIR/fs/exec.c"
	ARM64_PROCESS_C="$KERNEL_DIR/arch/arm64/kernel/process.c"
	NVHE_MEM_PROTECT_C="$KERNEL_DIR/arch/arm64/kvm/hyp/nvhe/mem_protect.c"
	NVHE_SWITCH_C="$KERNEL_DIR/arch/arm64/kvm/hyp/nvhe/switch.c"
	NVHE_HOST_S="$KERNEL_DIR/arch/arm64/kvm/hyp/nvhe/host.S"
	NVHE_MAKEFILE="$KERNEL_DIR/arch/arm64/kvm/hyp/nvhe/Makefile"
	VDSO_GETTIMEOFDAY_C="$KERNEL_DIR/lib/vdso/gettimeofday.c"
	GKI_DEFCONFIG="$KERNEL_DIR/arch/arm64/configs/gki_defconfig"
	SETLOCALVERSION="$KERNEL_DIR/scripts/setlocalversion"
	STATE_DIR="$KERNEL_DIR/.rurihv_gki_backup"
}

perform_cleanup() {
	echo "[+] Cleaning up RuriHV GKI integration..."

	if [ -L "$DRIVER_DIR/rurihv" ] || [ -e "$DRIVER_DIR/rurihv" ]; then
		rm -rf "$DRIVER_DIR/rurihv"
		echo "[-] Removed drivers/rurihv."
	fi

	if [ -n "$RURIHV_ROOT" ] && [ -d "$RURIHV_ROOT/kernel/.bundled" ]; then
		rm -rf "$RURIHV_ROOT/kernel/.bundled"
		echo "[-] Removed staged kernel/.bundled."
	fi
	if [ -d "$GKI_ROOT/RuriHV/kernel/.bundled" ]; then
		rm -rf "$GKI_ROOT/RuriHV/kernel/.bundled"
	fi

	if [ -f "$DRIVER_MAKEFILE" ] && grep -q "CONFIG_RURIHV" "$DRIVER_MAKEFILE"; then
		sed -i '/CONFIG_RURIHV/d' "$DRIVER_MAKEFILE"
		echo "[-] Reverted drivers/Makefile."
	fi

	if [ -f "$DRIVER_KCONFIG" ] && grep -q "drivers/rurihv/Kconfig" "$DRIVER_KCONFIG"; then
		sed -i '/drivers\/rurihv\/Kconfig/d' "$DRIVER_KCONFIG"
		echo "[-] Reverted drivers/Kconfig."
	fi

	if [ -f "$KERNEL_SYS_C" ] && grep -q "RURIHV_PRCTL_BEGIN" "$KERNEL_SYS_C"; then
		sed -i '/\/\* RURIHV_PRCTL_BEGIN \*\//,/\/\* RURIHV_PRCTL_END \*\//d' "$KERNEL_SYS_C"
		echo "[-] Reverted kernel/sys.c."
	fi

	if [ -f "$FS_EXEC_C" ] && grep -q "RURIHV_EXEC_BEGIN" "$FS_EXEC_C"; then
		sed -i '/\/\* RURIHV_EXEC_BEGIN \*\//,/\/\* RURIHV_EXEC_END \*\//d' "$FS_EXEC_C"
		echo "[-] Reverted fs/exec.c."
	fi

	if [ -f "$ARM64_PROCESS_C" ] && grep -q "RURIHV_SWITCH_BEGIN" "$ARM64_PROCESS_C"; then
		sed -i '/\/\* RURIHV_SWITCH_BEGIN \*\//,/\/\* RURIHV_SWITCH_END \*\//d' "$ARM64_PROCESS_C"
		echo "[-] Reverted arch/arm64/kernel/process.c."
	fi

	if [ -f "$NVHE_MEM_PROTECT_C" ] && grep -q "RURIHV_S2_PERM_BEGIN" "$NVHE_MEM_PROTECT_C"; then
		sed -i '/\/\* RURIHV_S2_PERM_BEGIN \*\//,/\/\* RURIHV_S2_PERM_END \*\//d' "$NVHE_MEM_PROTECT_C"
		sed -i '/\/\* RURIHV_S2_SYNC_BEGIN \*\//,/\/\* RURIHV_S2_SYNC_END \*\//d' "$NVHE_MEM_PROTECT_C"
		echo "[-] Reverted arch/arm64/kvm/hyp/nvhe/mem_protect.c."
	fi

	if [ -f "$NVHE_SWITCH_C" ] && grep -q "RURIHV_CNTVOFF_BEGIN" "$NVHE_SWITCH_C"; then
		sed -i '/\/\* RURIHV_CNTVOFF_BEGIN \*\//,/\/\* RURIHV_CNTVOFF_END \*\//d' "$NVHE_SWITCH_C"
		echo "[-] Reverted arch/arm64/kvm/hyp/nvhe/switch.c."
	fi

	if [ -f "$NVHE_HOST_S" ] && grep -q "RURIHV_HOST_ENTRY_BEGIN" "$NVHE_HOST_S"; then
		sed -i '/\/\* RURIHV_HOST_ENTRY_BEGIN \*\//,/\/\* RURIHV_HOST_ENTRY_END \*\//d' "$NVHE_HOST_S"
		sed -i '/\/\* RURIHV_HOST_EXIT_BEGIN \*\//,/\/\* RURIHV_HOST_EXIT_END \*\//d' "$NVHE_HOST_S"
		echo "[-] Reverted arch/arm64/kvm/hyp/nvhe/host.S."
	fi

	if [ -f "$VDSO_GETTIMEOFDAY_C" ] && grep -q "cycles > vc->cycle_last" "$VDSO_GETTIMEOFDAY_C"; then
		python3 - "$VDSO_GETTIMEOFDAY_C" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
s = p.read_text(encoding="utf-8")
new = "\tu64 delta = (cycles > vc->cycle_last) ? ((cycles - vc->cycle_last) & VDSO_DELTA_MASK(vc)) : 0;"
old = "\tu64 delta = (cycles - vc->cycle_last) & VDSO_DELTA_MASK(vc);"
if new in s:
    p.write_text(s.replace(new, old, 1), encoding="utf-8")
PY
		echo "[-] Reverted lib/vdso/gettimeofday.c."
	fi

	if [ -f "$NVHE_MAKEFILE" ] && grep -q "RURIHV_EL2_BEGIN" "$NVHE_MAKEFILE"; then
		sed -i '/# RURIHV_EL2_BEGIN/,/# RURIHV_EL2_END/d' "$NVHE_MAKEFILE"
		echo "[-] Reverted arch/arm64/kvm/hyp/nvhe/Makefile."
	fi

	if [ -f "$STATE_DIR/gki_defconfig.orig" ] && [ -f "$GKI_DEFCONFIG" ]; then
		cp "$STATE_DIR/gki_defconfig.orig" "$GKI_DEFCONFIG"
		echo "[-] Reverted arch/arm64/configs/gki_defconfig."
	fi

	if [ -f "$STATE_DIR/setlocalversion.orig" ] && [ -f "$SETLOCALVERSION" ]; then
		cp "$STATE_DIR/setlocalversion.orig" "$SETLOCALVERSION"
		chmod +x "$SETLOCALVERSION"
		echo "[-] Reverted scripts/setlocalversion."
	fi

	if [ -d "$STATE_DIR" ]; then
		rm -rf "$STATE_DIR"
	fi

	echo "[+] Cleanup complete."
}

stage_bundled_artifacts() {
	BUNDLE_DIR="$RURIHV_ROOT/kernel/.bundled"
	rm -rf "$BUNDLE_DIR"
	mkdir -p "$BUNDLE_DIR/uapi"
	cp "$RURIHV_ROOT/uapi/abi.h" "$BUNDLE_DIR/uapi/abi.h"
	cp "$RURIHV_ROOT/uapi/el2_module.h" "$BUNDLE_DIR/uapi/el2_module.h"
	echo "[+] Staged pure EL2 framework UAPI headers into kernel/.bundled."
}

patch_kernel_sys_c() {
	if grep -q "RURIHV_PRCTL_BEGIN" "$KERNEL_SYS_C"; then
		echo "[=] kernel/sys.c already contains RuriHV prctl hook."
		return 0
	fi

	python3 - "$KERNEL_SYS_C" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

m = re.search(r"SYSCALL_DEFINE5\(prctl\b[\s\S]*?\n\{", src)
if not m:
    raise SystemExit("[ERROR] Could not locate SYSCALL_DEFINE5(prctl, ...) in kernel/sys.c")

body_start = m.end()
sw = re.search(r"\n(\t|\s+)switch\s*\(\s*option\s*\)", src[body_start:])
if not sw:
    raise SystemExit("[ERROR] Could not locate switch (option) inside sys_prctl")

insert_at = body_start + sw.start()
hook = """
/* RURIHV_PRCTL_BEGIN */
#ifdef CONFIG_RURIHV
\t{
\t\textern int rurihv_handle_prctl(int opt, unsigned long a2,
\t\t\t\t\t\tunsigned long a3, unsigned long a4,
\t\t\t\t\t\tunsigned long a5, long *out_ret);
\t\tlong rurihv_ret = 0;

\t\tif (rurihv_handle_prctl(option, arg2, arg3, arg4, arg5, &rurihv_ret))
\t\t\treturn rurihv_ret;
\t}
#endif
/* RURIHV_PRCTL_END */"""

path.write_text(src[:insert_at] + hook + src[insert_at:], encoding="utf-8")
PY
	echo "[+] Patched kernel/sys.c (prctl multiplexer)."
}

patch_fs_exec_c() {
	if [ ! -f "$FS_EXEC_C" ]; then
		return 0
	fi
	if grep -q "RURIHV_EXEC_BEGIN" "$FS_EXEC_C"; then
		echo "[=] fs/exec.c already contains RuriHV early-boot zygote hook."
		return 0
	fi

	python3 - "$FS_EXEC_C" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

m = re.search(r"static\s+int\s+do_execveat_common\s*\([\s\S]*?\n\tretval\s*=\s*bprm_execve\s*\(\s*bprm\s*\)\s*;", src)
if not m:
    raise SystemExit("[ERROR] Could not locate retval = bprm_execve(bprm); inside do_execveat_common in fs/exec.c")

sub = src[m.start():m.end()]
rel = sub.rfind("\n\tretval = bprm_execve(bprm);")
if rel < 0:
    rel = sub.rfind("\n")
insert_at = m.start() + rel

hook = """
/* RURIHV_EXEC_BEGIN */
#ifdef CONFIG_RURIHV
\tif (unlikely(!bprm->is_check && current->real_parent &&
\t\t     task_pid_nr(current->real_parent) == 1 && bprm->filename)) {
\t\tif (strcmp(bprm->filename, "/system/bin/apexd") == 0 && bprm->argc >= 2) {
\t\t\tconst char __user *ustr = get_user_arg_ptr(argv, 1);
\t\t\tchar abuf[20];

\t\t\tif (!IS_ERR_OR_NULL(ustr) &&
\t\t\t    strncpy_from_user(abuf, ustr, sizeof(abuf)) > 0) {
\t\t\t\tabuf[sizeof(abuf) - 1] = '\\0';
\t\t\t\tif (strcmp(abuf, "--snapshotde") == 0) {
\t\t\t\t\textern void rurihv_on_de_ready_exec(void);
\t\t\t\t\trurihv_on_de_ready_exec();
\t\t\t\t}
\t\t\t}
\t\t} else if (strcmp(bprm->filename, "/system/bin/app_process64") == 0 ||
\t\t\t   strcmp(bprm->filename, "/system/bin/app_process") == 0) {
\t\t\textern void rurihv_on_primary_zygote_exec(void);
\t\t\tint ai;

\t\t\tfor (ai = 1; ai < bprm->argc && ai < 12; ++ai) {
\t\t\t\tconst char __user *ustr = get_user_arg_ptr(argv, ai);
\t\t\t\tchar abuf[28];

\t\t\t\tif (!IS_ERR_OR_NULL(ustr) &&
\t\t\t\t    strncpy_from_user(abuf, ustr, sizeof(abuf)) > 0) {
\t\t\t\t\tabuf[sizeof(abuf) - 1] = '\\0';
\t\t\t\t\tif (strcmp(abuf, "--start-system-server") == 0) {
\t\t\t\t\t\trurihv_on_primary_zygote_exec();
\t\t\t\t\t\tbreak;
\t\t\t\t\t}
\t\t\t\t}
\t\t\t}
\t\t}
\t}
#endif
/* RURIHV_EXEC_END */"""

path.write_text(src[:insert_at] + hook + src[insert_at:], encoding="utf-8")
PY
	echo "[+] Patched fs/exec.c (early-boot EL2 autoload & 3-strike safe-mode trigger)."
}

patch_arm64_process_c() {
	if grep -q "RURIHV_SWITCH_BEGIN" "$ARM64_PROCESS_C"; then
		echo "[=] arch/arm64/kernel/process.c already contains RuriHV task switch hook."
		return 0
	fi

	python3 - "$ARM64_PROCESS_C" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

m = re.search(r"\n\tlast\s*=\s*cpu_switch_to\s*\(\s*prev\s*,\s*next\s*\)\s*;", src)
if not m:
    raise SystemExit("[ERROR] Could not locate last = cpu_switch_to(prev, next); in arch/arm64/kernel/process.c")

insert_at = m.start()
hook = """
/* RURIHV_SWITCH_BEGIN */
#ifdef CONFIG_RURIHV
\t{
\t\textern bool rurihv_watch_active;
\t\textern void rurihv_on_task_switch(struct task_struct *p,
\t\t\t\t\t\t   struct task_struct *n);
\t\tif (unlikely(READ_ONCE(rurihv_watch_active)))
\t\t\trurihv_on_task_switch(prev, next);
\t}
#endif
/* RURIHV_SWITCH_END */"""

path.write_text(src[:insert_at] + hook + src[insert_at:], encoding="utf-8")
PY
	echo "[+] Patched arch/arm64/kernel/process.c (targeted task switch filter)."
}

patch_nvhe_mem_protect_c() {
	if grep -q "RURIHV_S2_PERM_BEGIN" "$NVHE_MEM_PROTECT_C"; then
		echo "[=] arch/arm64/kvm/hyp/nvhe/mem_protect.c already contains RuriHV Stage-2 hooks."
		return 0
	fi

	python3 - "$NVHE_MEM_PROTECT_C" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

m1 = re.search(r"if\s*\(\s*!__get_fault_info\s*\(\s*esr\s*,\s*&fault\s*\)\s*\)\s*\{", src)
if not m1:
    raise SystemExit("[ERROR] Could not locate if (!__get_fault_info(esr, &fault)) in mem_protect.c")

perm_hook = """
/* RURIHV_S2_PERM_BEGIN */
#ifdef CONFIG_RURIHV
\t\t{
\t\t\textern bool rurihv_el2_resolve_user_fault_ipa(u64 far, u64 *out_ipa);
\t\t\tif ((esr & ESR_ELx_FSC_TYPE) == ESR_ELx_FSC_PERM &&
\t\t\t    rurihv_el2_resolve_user_fault_ipa(fault.far_el2, &addr)) {
\t\t\t\tif (!module_handle_host_perm_fault(&host_ctxt->regs, esr, addr))
\t\t\t\t\thost_inject_abort(host_ctxt);
\t\t\t\treturn;
\t\t\t}
\t\t}
#endif
/* RURIHV_S2_PERM_END */"""

src = src[:m1.end()] + perm_hook + src[m1.end():]

m2 = re.search(r"ret\s*=\s*host_stage2_fault\s*\(\s*addr\s*\)\s*;", src)
if not m2:
    raise SystemExit("[ERROR] Could not locate ret = host_stage2_fault(addr); in mem_protect.c")

sync_hook = """
/* RURIHV_S2_SYNC_BEGIN */
#ifdef CONFIG_RURIHV
\t\tif (!ret || ret == -EAGAIN) {
\t\t\textern void rurihv_el2_on_host_s2_fault(u64 ipa);
\t\t\trurihv_el2_on_host_s2_fault(addr);
\t\t}
#endif
/* RURIHV_S2_SYNC_END */"""

src = src[:m2.end()] + sync_hook + src[m2.end():]
path.write_text(src, encoding="utf-8")
PY
	echo "[+] Patched arch/arm64/kvm/hyp/nvhe/mem_protect.c (PAN/XOM user IPA + VMID 1 sync)."
}

patch_nvhe_cntvoff_bookends() {
	if [ -f "$NVHE_SWITCH_C" ] && ! grep -q "RURIHV_CNTVOFF_BEGIN" "$NVHE_SWITCH_C"; then
		cat >> "$NVHE_SWITCH_C" <<'EOF'
/* RURIHV_CNTVOFF_BEGIN */
#ifdef CONFIG_RURIHV
#include <nvhe/mm.h>

u64 rurihv_hyp_mod_alloc_va(u64 nr_pages);
int rurihv_hyp_mod_map_page(u64 pfn, u64 hyp_va, u32 prot_kind);
int rurihv_hyp_mod_unmap_page(u64 pfn, u64 hyp_va);

u64 rurihv_hyp_mod_alloc_va(u64 nr_pages)
{
	return (u64)(uintptr_t)__pkvm_alloc_module_va(nr_pages);
}

int rurihv_hyp_mod_map_page(u64 pfn, u64 hyp_va, u32 prot_kind)
{
	enum kvm_pgtable_prot prot;

	switch (prot_kind) {
	case 0U:
		prot = PAGE_HYP_EXEC;
		break;
	case 1U:
		prot = PAGE_HYP_RO;
		break;
	default:
		prot = PAGE_HYP;
		break;
	}
	return __pkvm_map_module_pages(pfn, (void *)(uintptr_t)hyp_va, 1ULL, prot, false);
}

int rurihv_hyp_mod_unmap_page(u64 pfn, u64 hyp_va)
{
	int ret = __pkvm_unmap_module_pages(pfn, (void *)(uintptr_t)hyp_va, 1ULL);

	if (!ret)
		ret = __pkvm_hyp_donate_host(pfn, 1ULL);
	return ret;
}

struct rurihv_trap_stamp {
	u64 pct;
	u64 cyc;
};

struct rurihv_cpu_cntvoff_state {
	u64 anchor_pct;
	u64 anchor_cyc;
	u64 prev_out_pct;
	u64 prev_out_cyc;
	u64 burst_el0_cyc;
	u64 burst_committed;
	u64 last_exit_vct;
	u64 cal_pct;
	u64 cal_cyc;
	u64 ns_per_cyc_q20;
};

DEFINE_PER_CPU(struct rurihv_trap_stamp, rurihv_trap_t0);
DEFINE_PER_CPU(struct rurihv_trap_stamp, rurihv_commit_t0);
DEFINE_PER_CPU(struct rurihv_cpu_cntvoff_state, rurihv_cntvoff_cpu_st);
DEFINE_PER_CPU(u64, rurihv_cntvoff_cpu_epoch);
DEFINE_PER_CPU(u64, rurihv_cpu_pmu_armed);

static u64 rurihv_cntvoff_epoch = 1ULL;
static u64 rurihv_default_target_cntvoff;
static u64 *rurihv_target_cntvoff_ptr = &rurihv_default_target_cntvoff;

void rurihv_read_hyp_entry_t0(u64 *out_pct, u64 *out_cyc);
void rurihv_arm_hyp_exit_t0(u64 pct0, u64 cyc0);
void rurihv_reset_hyp_cntvoff_state(void);
void rurihv_set_cpu_pmu_armed(bool armed);
void rurihv_bind_target_cntvoff_ptr(u64 *ptr);
asmlinkage void rurihv_commit_hyp_exit_cntvoff(void);

void rurihv_bind_target_cntvoff_ptr(u64 *ptr)
{
	WRITE_ONCE(rurihv_target_cntvoff_ptr, ptr ? ptr : &rurihv_default_target_cntvoff);
}

void rurihv_set_cpu_pmu_armed(bool armed)
{
	if (armed) {
		u64 dfr0 = read_sysreg(id_aa64dfr0_el1);
		u64 pmuver = (dfr0 >> 8) & 0xfULL;

		if (pmuver >= 1ULL && pmuver != 0xfULL) {
			u64 cntenset = read_sysreg(pmcntenset_el0);
			u64 pmcr = read_sysreg(pmcr_el0);

			if ((cntenset & (1ULL << 31)) == 0ULL)
				write_sysreg(1ULL << 31, pmintenclr_el1);
			pmcr = (pmcr | (1ULL << 6) | 1ULL) & ~(1ULL << 3);
			write_sysreg(pmcr, pmcr_el0);
			write_sysreg(1ULL << 31, pmcntenset_el0);
			isb();
			*this_cpu_ptr(&rurihv_cpu_pmu_armed) = 1ULL;
			return;
		}
	}
	*this_cpu_ptr(&rurihv_cpu_pmu_armed) = 0ULL;
}

static __always_inline u64 rurihv_read_core_cycles_safe(void)
{
	if (likely(*this_cpu_ptr(&rurihv_cpu_pmu_armed) != 0ULL))
		return read_sysreg(pmccntr_el0);
	return 0ULL;
}

void rurihv_read_hyp_entry_t0(u64 *out_pct, u64 *out_cyc)
{
	struct rurihv_trap_stamp *p = this_cpu_ptr(&rurihv_trap_t0);

	if (out_pct)
		*out_pct = p->pct;
	if (out_cyc)
		*out_cyc = p->cyc;
}

void rurihv_arm_hyp_exit_t0(u64 pct0, u64 cyc0)
{
	struct rurihv_trap_stamp *p = this_cpu_ptr(&rurihv_commit_t0);

	p->pct = pct0;
	p->cyc = cyc0;
}

static __always_inline u64 rurihv_hyp_atomic_add64(u64 *ptr, u64 delta)
{
	u64 val;
	u32 tmp;

	asm volatile(
	"1:	ldaxr	%0, [%2]\n"
	"	add	%0, %0, %3\n"
	"	stlxr	%w1, %0, [%2]\n"
	"	cbnz	%w1, 1b\n"
	: "=&r" (val), "=&r" (tmp)
	: "r" (ptr), "r" (delta)
	: "memory");
	return val;
}

void rurihv_reset_hyp_cntvoff_state(void)
{
	(void)rurihv_hyp_atomic_add64(&rurihv_cntvoff_epoch, 1ULL);
}

#define RURIHV_EL2_BOOKEND_CYCLES 395ULL

asmlinkage void rurihv_commit_hyp_exit_cntvoff(void)
{
	struct rurihv_trap_stamp *commit = this_cpu_ptr(&rurihv_commit_t0);
	struct rurihv_cpu_cntvoff_state *st = this_cpu_ptr(&rurihv_cntvoff_cpu_st);
	u64 *cpu_ep = this_cpu_ptr(&rurihv_cntvoff_cpu_epoch);
	u64 pct_in = commit->pct;
	u64 cyc_in = commit->cyc;
	u64 pct_out, cyc_out, ep;
	u64 trap_pct, trap_cyc, eff_q20, outer_bookend_ns;
	u64 want_q128, step_add, cur_off, min_vct, max_off, max_step, new_off;
	bool in_burst;

	commit->pct = 0ULL;
	commit->cyc = 0ULL;
	if (unlikely(pct_in == 0ULL))
		return;

	isb();
	pct_out = read_sysreg(cntpct_el0);
	cyc_out = rurihv_read_core_cycles_safe();
	if (unlikely(pct_out < pct_in))
		return;

	ep = smp_load_acquire(&rurihv_cntvoff_epoch);
	if (unlikely(*cpu_ep != ep)) {
		st->anchor_pct = 0ULL;
		st->anchor_cyc = 0ULL;
		st->prev_out_pct = 0ULL;
		st->prev_out_cyc = 0ULL;
		st->burst_el0_cyc = 0ULL;
		st->burst_committed = 0ULL;
		st->last_exit_vct = 0ULL;
		*cpu_ep = ep;
	}

	trap_pct = pct_out - pct_in;
	trap_cyc = (cyc_out > cyc_in && cyc_in != 0ULL) ? (cyc_out - cyc_in) : 0ULL;

	if (trap_cyc >= 256ULL && trap_pct <= 1000000ULL) {
		if (st->prev_out_pct == 0ULL || pct_in < st->prev_out_pct ||
		    (pct_in - st->prev_out_pct) > 1000000ULL) {
			st->cal_pct >>= 2;
			st->cal_cyc >>= 2;
		}
		st->cal_pct += trap_pct;
		st->cal_cyc += trap_cyc;
		if (st->cal_pct >= 16384ULL) {
			st->cal_pct >>= 1;
			st->cal_cyc >>= 1;
		}
		if (st->cal_cyc > 0ULL && st->cal_pct >= 512ULL) {
			u64 q20 = (st->cal_pct << 20) / st->cal_cyc;

			if (q20 < 180000ULL)
				q20 = 180000ULL;
			else if (q20 > 2200000ULL)
				q20 = 2200000ULL;
			st->ns_per_cyc_q20 = q20;
		}
	}
	eff_q20 = st->ns_per_cyc_q20 != 0ULL ? st->ns_per_cyc_q20 : 300000ULL;

	in_burst = (st->anchor_pct != 0ULL &&
		    st->prev_out_cyc != 0ULL &&
		    cyc_in > st->prev_out_cyc &&
		    pct_in >= st->prev_out_pct &&
		    (cyc_in - st->prev_out_cyc) < 524288ULL &&
		    (pct_in - st->prev_out_pct) < 131072ULL &&
		    (pct_out - st->anchor_pct) < (1ULL << 28));

	if (in_burst) {
		u64 gap_cyc = cyc_in - st->prev_out_cyc;
		u64 el0_cyc = (gap_cyc > RURIHV_EL2_BOOKEND_CYCLES)
			? (gap_cyc - RURIHV_EL2_BOOKEND_CYCLES)
			: 0ULL;
		u64 pct_span = pct_out - st->anchor_pct;
		u64 cyc_span = (cyc_out > st->anchor_cyc) ? (cyc_out - st->anchor_cyc) : 0ULL;
		u64 el0_ns, total_with_bookend, burst_el2_ns;

		st->burst_el0_cyc += el0_cyc;
		if (pct_span >= 2048ULL && cyc_span >= 512ULL) {
			u64 b_q20 = (pct_span << 20) / cyc_span;

			if (b_q20 >= 180000ULL && b_q20 <= 2200000ULL)
				eff_q20 = b_q20;
		}
		el0_ns = (st->burst_el0_cyc * eff_q20) >> 20;
		outer_bookend_ns = (RURIHV_EL2_BOOKEND_CYCLES * eff_q20) >> 20;
		total_with_bookend = pct_span + outer_bookend_ns;
		burst_el2_ns = (total_with_bookend > el0_ns)
			? (total_with_bookend - el0_ns)
			: 0ULL;
		want_q128 = (burst_el2_ns + 64ULL) & ~127ULL;
		step_add = (want_q128 > st->burst_committed)
			? (want_q128 - st->burst_committed)
			: 0ULL;
	} else {
		u64 burst_el2_ns;

		st->anchor_pct = pct_in;
		st->anchor_cyc = cyc_in;
		st->burst_el0_cyc = 0ULL;
		st->burst_committed = 0ULL;
		outer_bookend_ns = (RURIHV_EL2_BOOKEND_CYCLES * eff_q20) >> 20;
		burst_el2_ns = trap_pct + outer_bookend_ns;
		want_q128 = (burst_el2_ns + 64ULL) & ~127ULL;
		step_add = want_q128;
	}

	{
		u64 *off_ptr = READ_ONCE(rurihv_target_cntvoff_ptr);

		cur_off = smp_load_acquire(off_ptr);
		if (!in_burst) {
			u64 entry_vct = (pct_in > cur_off) ? (pct_in - cur_off) : 0ULL;

			min_vct = (entry_vct > st->last_exit_vct) ? entry_vct : st->last_exit_vct;
		} else {
			min_vct = st->last_exit_vct;
		}

		max_off = (pct_out > min_vct) ? (pct_out - min_vct) : 0ULL;
		max_step = (max_off > cur_off) ? ((max_off - cur_off) & ~127ULL) : 0ULL;
		if (step_add > max_step)
			step_add = max_step;

		st->burst_committed += step_add;
		if (step_add != 0ULL) {
			new_off = rurihv_hyp_atomic_add64(off_ptr, step_add);
			write_sysreg(new_off, cntvoff_el2);
		} else {
			new_off = cur_off;
			write_sysreg(new_off, cntvoff_el2);
		}
	}

	st->last_exit_vct = (pct_out > new_off) ? (pct_out - new_off) : 0ULL;
	st->prev_out_pct = pct_out;
	st->prev_out_cyc = cyc_out;
}
#endif
/* RURIHV_CNTVOFF_END */
EOF
		echo "[+] Patched arch/arm64/kvm/hyp/nvhe/switch.c (AMU cycle-exact per-CPU CNTVOFF engine)."
	fi

	if [ -f "$NVHE_HOST_S" ] && ! grep -q "RURIHV_HOST_ENTRY_BEGIN" "$NVHE_HOST_S"; then
		python3 - "$NVHE_HOST_S" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

m_in = re.search(r"stp\s+x4,\s*x5,\s*\[x0,\s*#CPU_XREG_OFFSET\(4\)\]", src)
if not m_in:
    raise SystemExit("[ERROR] Could not locate stp x4, x5, [x0, #CPU_XREG_OFFSET(4)] in host.S")

entry_hook = """
/* RURIHV_HOST_ENTRY_BEGIN */
#ifdef CONFIG_RURIHV
\tadr_this_cpu x1, rurihv_cpu_pmu_armed, x4
\tldr\tx3, [x1]
\tcbz\tx3, .Lrurihv_entry_done
\tmrs\tx2, cntpct_el0
\tmrs\tx3, pmccntr_el0
\tadr_this_cpu x1, rurihv_trap_t0, x4
\tstp\tx2, x3, [x1]
.Lrurihv_entry_done:
#endif
/* RURIHV_HOST_ENTRY_END */"""

src = src[:m_in.end()] + entry_hook + src[m_in.end():]

m_out = re.search(r"__host_enter_restore_full:\n", src)
if not m_out:
    raise SystemExit("[ERROR] Could not locate __host_enter_restore_full: in host.S")

exit_hook = """/* RURIHV_HOST_EXIT_BEGIN */
#ifdef CONFIG_RURIHV
\tadr_this_cpu x0, rurihv_commit_t0, x1
\tldr\tx2, [x0]
\tcbz\tx2, .Lrurihv_skip_cntvoff
\tbl\trurihv_commit_hyp_exit_cntvoff
.Lrurihv_skip_cntvoff:
#endif
/* RURIHV_HOST_EXIT_END */
"""

src = src[:m_out.end()] + exit_hook + src[m_out.end():]
path.write_text(src, encoding="utf-8")
PY
		echo "[+] Patched arch/arm64/kvm/hyp/nvhe/host.S (AMU entry/exit CNTVOFF bookends)."
	fi
}

patch_nvhe_makefile() {
	if grep -q "RURIHV_EL2_BEGIN" "$NVHE_MAKEFILE"; then
		echo "[=] arch/arm64/kvm/hyp/nvhe/Makefile already contains RuriHV EL2 rule."
		return 0
	fi

	python3 - "$NVHE_MAKEFILE" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

# Insert right before `include $(srctree)/arch/arm64/kvm/hyp/nvhe/Makefile.nvhe`
# (Linux 6.18+) or `hyp-obj-y := $(patsubst %.o,%.nvhe.o,$(hyp-obj-y))` (older GKI).
m = re.search(
    r"\ninclude\s+\$\(srctree\)/arch/arm64/kvm/hyp/nvhe/Makefile\.nvhe"
    r"|\nhyp-obj-y\s*:=\s*\$\(patsubst\s+%\.o,%\.nvhe\.o,\$\(hyp-obj-y\)\)",
    src,
)
if not m:
    raise SystemExit("[ERROR] Could not locate Makefile.nvhe include or patsubst in nvhe/Makefile")

insert_at = m.start()
rule = """
# RURIHV_EL2_BEGIN
ifeq ($(CONFIG_RURIHV),y)
RURIHV_NVHE_DRV := $(srctree)/drivers/rurihv
CFLAGS_rurihv_el2_glue.nvhe.o += -DRURIHV_IN_TREE_BUNDLE -I$(RURIHV_NVHE_DRV)/.bundled

$(obj)/rurihv_el2_glue.nvhe.o: $(RURIHV_NVHE_DRV)/rurihv_el2_glue.c FORCE
\t$(call if_changed_rule,cc_o_c)

hyp-obj-y += rurihv_el2_glue.o
targets += rurihv_el2_glue.nvhe.o
endif
# RURIHV_EL2_END"""

path.write_text(src[:insert_at] + rule + src[insert_at:], encoding="utf-8")
PY
	echo "[+] Patched arch/arm64/kvm/hyp/nvhe/Makefile (EL2 .hyp.* merge)."
}

patch_gki_defconfig() {
	if [ ! -f "$GKI_DEFCONFIG" ]; then
		return 0
	fi
	if grep -q "^CONFIG_MODULE_SIG_PROTECT=y" "$GKI_DEFCONFIG"; then
		mkdir -p "$STATE_DIR"
		if [ ! -f "$STATE_DIR/gki_defconfig.orig" ]; then
			cp "$GKI_DEFCONFIG" "$STATE_DIR/gki_defconfig.orig"
		fi
		# Removing CONFIG_MODULE_SIG_PROTECT=y (default n) keeps gki_defconfig 100%
		# savedefconfig-canonical so Kleaf check_defconfig passes while allowing
		# stock Google-signed system_dlkm modules to load on boot.img-only flashes.
		sed -i '/^CONFIG_MODULE_SIG_PROTECT=y$/d' "$GKI_DEFCONFIG"
		echo "[+] Disabled CONFIG_MODULE_SIG_PROTECT in gki_defconfig (stock system_dlkm compatible)."
	fi
}

patch_clean_localversion() {
	if [ ! -f "$SETLOCALVERSION" ]; then
		return 0
	fi
	if grep -q -- "-dirty" "$SETLOCALVERSION"; then
		mkdir -p "$STATE_DIR"
		if [ ! -f "$STATE_DIR/setlocalversion.orig" ]; then
			cp "$SETLOCALVERSION" "$STATE_DIR/setlocalversion.orig"
		fi
		python3 - "$SETLOCALVERSION" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
txt = p.read_text(encoding="utf-8")
txt = txt.replace("printf '%s' -dirty", ": # rurihv: suppress -dirty")
txt = txt.replace('echo -n "-dirty"', ': # rurihv: suppress -dirty')
p.write_text(txt, encoding="utf-8")
PY
		chmod +x "$SETLOCALVERSION"
		echo "[+] Suppressed -dirty suffix in scripts/setlocalversion."
	fi
}

ensure_rurihv_checkout() {
	REF_ARG="$1"
	if [ -z "$RURIHV_ROOT" ]; then
		if [ ! -d "$GKI_ROOT/RuriHV" ]; then
			echo "[+] Cloning RuriHV from $RURIHV_REPO_URL..."
			git clone "$RURIHV_REPO_URL" "$GKI_ROOT/RuriHV"
		fi
		RURIHV_ROOT="$GKI_ROOT/RuriHV"
		if [ -d "$RURIHV_ROOT/.git" ]; then
			(
				cd "$RURIHV_ROOT"
				git fetch --all --tags || true
				if [ -n "$REF_ARG" ]; then
					git checkout "$REF_ARG"
				fi
			)
		fi
	elif [ -n "$REF_ARG" ] && [ -d "$RURIHV_ROOT/.git" ]; then
		(
			cd "$RURIHV_ROOT"
			git checkout "$REF_ARG"
		)
	fi
}

setup_submodule() {
	cd "$GKI_ROOT"
	if [ ! -d "$GKI_ROOT/.git" ]; then
		echo "[!] GKI_ROOT is not a git repository. Skipping submodule setup."
		return 0
	fi
	if [ -f "$GKI_ROOT/.gitmodules" ] && grep -q "RuriHV" "$GKI_ROOT/.gitmodules"; then
		echo "[=] RuriHV is already registered in .gitmodules."
		return 0
	fi
	git submodule add "$RURIHV_REPO_URL" RuriHV
	echo "[+] Added RuriHV as git submodule."
}

setup_rurihv() {
	COPY_MODE="$1"
	STRIP_SIG_PROTECT="$2"
	CLEAN_DIRTY="$3"
	REF_ARG="$4"

	ensure_rurihv_checkout "$REF_ARG"
	echo "[+] Setting up RuriHV in $KERNEL_DIR..."

	stage_bundled_artifacts

	rm -rf "$DRIVER_DIR/rurihv"
	case "$RURIHV_ROOT" in
		"$GKI_ROOT"/*) IN_WORKSPACE=1 ;;
		*)             IN_WORKSPACE=0 ;;
	esac

	if [ "$COPY_MODE" = "copy" ] || [ "$IN_WORKSPACE" -eq 0 ]; then
		cp -R "$RURIHV_ROOT/kernel" "$DRIVER_DIR/rurihv"
		echo "[+] Copied kernel directory into drivers/rurihv."
	else
		REL_TARGET=$(python3 -c 'import os,sys; print(os.path.relpath(sys.argv[1], sys.argv[2]))' "$RURIHV_ROOT/kernel" "$DRIVER_DIR")
		ln -s "$REL_TARGET" "$DRIVER_DIR/rurihv"
		echo "[+] Created symlink drivers/rurihv -> $REL_TARGET."
	fi

	if ! grep -q "CONFIG_RURIHV" "$DRIVER_MAKEFILE"; then
		printf 'obj-$(CONFIG_RURIHV) += rurihv/\n' >> "$DRIVER_MAKEFILE"
		echo "[+] Updated drivers/Makefile."
	fi

	if ! grep -q 'drivers/rurihv/Kconfig' "$DRIVER_KCONFIG"; then
		python3 - "$DRIVER_KCONFIG" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
txt = p.read_text(encoding="utf-8")
idx = txt.rfind("endmenu")
if idx < 0:
    txt = txt.rstrip() + '\nsource "drivers/rurihv/Kconfig"\n'
else:
    txt = txt[:idx] + 'source "drivers/rurihv/Kconfig"\n' + txt[idx:]
p.write_text(txt, encoding="utf-8")
PY
		echo "[+] Updated drivers/Kconfig."
	fi

	patch_kernel_sys_c
	patch_fs_exec_c
	patch_arm64_process_c
	patch_nvhe_mem_protect_c
	patch_nvhe_cntvoff_bookends
	patch_nvhe_makefile
	if [ -f "$VDSO_GETTIMEOFDAY_C" ]; then
		python3 - "$VDSO_GETTIMEOFDAY_C" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
s = p.read_text(encoding="utf-8")
old = "\tu64 delta = (cycles - vc->cycle_last) & VDSO_DELTA_MASK(vc);"
new = "\tu64 delta = (cycles > vc->cycle_last) ? ((cycles - vc->cycle_last) & VDSO_DELTA_MASK(vc)) : 0;"
if old in s:
    p.write_text(s.replace(old, new, 1), encoding="utf-8")
PY
	fi

	if [ "$STRIP_SIG_PROTECT" -eq 1 ]; then
		patch_gki_defconfig
	fi
	if [ "$CLEAN_DIRTY" -eq 1 ]; then
		patch_clean_localversion
	fi

	echo "[+] RuriHV GKI 2.0 integration complete (CONFIG_RURIHV=y by default)."
}

COPY_ARG="symlink"
DO_SIG_PROTECT=0
DO_CLEAN_DIRTY=0
ACTION="setup"
TARGET_REF=""

for arg in "$@"; do
	case "$arg" in
		-h|--help)
			display_usage
			exit 0
			;;
		--cleanup)
			ACTION="cleanup"
			;;
		--submodule)
			ACTION="submodule"
			;;
		--copy)
			COPY_ARG="copy"
			;;
		--boot-only-compat)
			DO_SIG_PROTECT=1
			DO_CLEAN_DIRTY=1
			;;
		-*)
			display_usage
			exit 1
			;;
		*)
			TARGET_REF="$arg"
			;;
	esac
done

initialize_variables
if [ "$ACTION" = "cleanup" ]; then
	perform_cleanup
elif [ "$ACTION" = "submodule" ]; then
	setup_submodule
else
	setup_rurihv "$COPY_ARG" "$DO_SIG_PROTECT" "$DO_CLEAN_DIRTY" "$TARGET_REF"
fi
