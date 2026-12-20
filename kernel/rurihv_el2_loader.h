/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * RuriHV Pure NS-EL2 Dynamic `.ko` / `.o` ELF64 Relocator, Page Donator & RPC Dispatcher
 * (`kernel/rurihv_el2_loader.h`, included by `kernel/rurihv_drv.c`).
 */
#ifndef RURIHV_DRIVER_EL2_LOADER_H
#define RURIHV_DRIVER_EL2_LOADER_H

#include <linux/elf.h>
#include <linux/err.h>
#include <linux/vmalloc.h>

#define RURIHV_EL2_MAX_IMAGE_BYTES (1024UL * 1024UL)
#define RURIHV_EL2_MAX_EXT_PLT     16U
#define RURIHV_EL2_MAX_AUX_BYTES   4032U

#ifndef R_AARCH64_ABS64
#define R_AARCH64_ABS64                 257
#define R_AARCH64_ABS32                 258
#define R_AARCH64_ABS16                 259
#define R_AARCH64_PREL64                260
#define R_AARCH64_PREL32                261
#define R_AARCH64_PREL16                262
#endif
#ifndef R_AARCH64_MOVW_UABS_G0
#define R_AARCH64_MOVW_UABS_G0          263
#define R_AARCH64_MOVW_UABS_G0_NC       264
#define R_AARCH64_MOVW_UABS_G1          265
#define R_AARCH64_MOVW_UABS_G1_NC       266
#define R_AARCH64_MOVW_UABS_G2          267
#define R_AARCH64_MOVW_UABS_G2_NC       268
#define R_AARCH64_MOVW_UABS_G3          269
#endif
#ifndef R_AARCH64_LD_PREL_LO19
#define R_AARCH64_LD_PREL_LO19          273
#endif
#ifndef R_AARCH64_ADR_PREL_LO21
#define R_AARCH64_ADR_PREL_LO21         274
#define R_AARCH64_ADR_PREL_PG_HI21      275
#define R_AARCH64_ADR_PREL_PG_HI21_NC   276
#define R_AARCH64_ADD_ABS_LO12_NC       277
#define R_AARCH64_LDST8_ABS_LO12_NC     278
#define R_AARCH64_TSTBR14               279
#define R_AARCH64_CONDBR19              280
#define R_AARCH64_JUMP26                282
#define R_AARCH64_CALL26                283
#define R_AARCH64_LDST16_ABS_LO12_NC    284
#define R_AARCH64_LDST32_ABS_LO12_NC    285
#define R_AARCH64_LDST64_ABS_LO12_NC    286
#define R_AARCH64_LDST128_ABS_LO12_NC   299
#endif

struct rurihv_el1_mod_record {
    bool active;
    __u32 mod_id;
    __u32 nr_pages;
    __u32 exec_pages;
    __u32 ro_pages;
    __u32 hook_flags;
    __u64 hyp_va;
    __u64 init_hyp_va;
    __u64 exit_hyp_va;
    char mod_name[64];
    unsigned long page_vas[RURIHV_MAX_EL2_MOD_PAGES];
    __u64 page_pfns[RURIHV_MAX_EL2_MOD_PAGES];
};

static struct rurihv_el1_mod_record g_el1_mods[RURIHV_MAX_EL2_MODS];

struct rurihv_plt_entry {
    __u64 target_va;
    __u64 veneer_va;
};

/* Must be called with `g_drv.lock` held; returns pending `ipi_sync_req` (`0/1/2`). */
static __u32 rurihv_consume_el2_watch_sync_locked(void)
{
    __u32 ipi_req = 0U;

    if (!g_drv.cfg_virt)
        return 0U;

    if (g_drv.cfg_virt->watch_sync_seq != g_drv.last_watch_sync_seq) {
        g_drv.last_watch_sync_seq = g_drv.cfg_virt->watch_sync_seq;
#ifndef MODULE
        if (g_drv.cfg_virt->watch_active != 0U) {
            WRITE_ONCE(g_drv.target_pgd_pa,
                       (unsigned long)(g_drv.cfg_virt->watch_pgd_pa & 0x0000FFFFFFFFFFFEULL));
            WRITE_ONCE(g_drv.cold_watch_uid, (uid_t)g_drv.cfg_virt->watch_cold_uid);
            smp_wmb();
            WRITE_ONCE(rurihv_watch_active, true);
        } else {
            WRITE_ONCE(rurihv_watch_active, false);
            smp_wmb();
            WRITE_ONCE(g_drv.target_pgd_pa, 0UL);
            WRITE_ONCE(g_drv.cold_watch_uid, 0);
        }
#endif
    }

    ipi_req = g_drv.cfg_virt->ipi_sync_req;
    g_drv.cfg_virt->ipi_sync_req = 0U;
    return ipi_req;
}

static void rurihv_run_pending_ipi_and_wake(__u32 ipi_req)
{
    if (ipi_req == 2U)
        on_each_cpu(rurihv_cpu_sync_ipi, (void *)1UL, 1);
    else if (ipi_req == 1U)
        on_each_cpu(rurihv_cpu_sync_ipi, (void *)0UL, 1);

    if (ring_has_pending_events())
        wake_up_interruptible(&g_drv.event_wq);
}

static void rurihv_clean_inval_dcache_page(unsigned long page_kva)
{
#if defined(__aarch64__)
    u64 ctr;
    size_t line_sz, off;

    asm volatile("mrs %0, ctr_el0" : "=r"(ctr));
    line_sz = 4UL << ((ctr >> 16) & 0xfUL);
    if (line_sz < 16UL || line_sz > 256UL)
        line_sz = 64UL;
    for (off = 0; off < PAGE_SIZE; off += line_sz)
        asm volatile("dc civac, %0" :: "r"(page_kva + off) : "memory");
    asm volatile("dsb ish" ::: "memory");
#else
    (void)page_kva;
#endif
}

static void rurihv_mod_buf_read(const unsigned long *page_vas,
                                 size_t off,
                                 void *dst,
                                 size_t len)
{
    u8 *out = (u8 *)dst;
    size_t i;

    for (i = 0; i < len; ++i) {
        size_t pos = off + i;
        const u8 *pg = (const u8 *)page_vas[pos >> PAGE_SHIFT];
        out[i] = pg[pos & ~PAGE_MASK];
    }
}

static void rurihv_mod_buf_write(unsigned long *page_vas,
                                  size_t off,
                                  const void *src,
                                  size_t len)
{
    const u8 *in = (const u8 *)src;
    size_t i;

    for (i = 0; i < len; ++i) {
        size_t pos = off + i;
        u8 *pg = (u8 *)page_vas[pos >> PAGE_SHIFT];
        pg[pos & ~PAGE_MASK] = in[i];
    }
}

static bool rurihv_is_skipped_meta_section(const char *name)
{
    if (!name || name[0] == '\0')
        return true;
    if (strcmp(name, ".modinfo") == 0 ||
        strcmp(name, ".gnu.linkonce.this_module") == 0 ||
        strcmp(name, ".plt") == 0 ||
        strcmp(name, ".init.plt") == 0 ||
        strcmp(name, ".text.ftrace_trampoline") == 0 ||
        strcmp(name, ".hyp.text.ftrace_tramp") == 0 ||
        strcmp(name, ".eh_frame") == 0 ||
        strcmp(name, ".eh_frame_hdr") == 0 ||
        strcmp(name, ".comment") == 0 ||
        strcmp(name, "__patchable_function_entries") == 0 ||
        strcmp(name, ".altinstructions") == 0 ||
        strcmp(name, ".altinstr_replacement") == 0 ||
        strncmp(name, ".note", 5) == 0 ||
        strncmp(name, ".BTF", 4) == 0 ||
        strncmp(name, ".debug", 6) == 0 ||
        strncmp(name, "__ksymtab", 9) == 0 ||
        strncmp(name, "__kcrctab", 9) == 0)
        return true;
    return false;
}

static __u32 rurihv_lookup_ext_el2_sym_id(const char *sname)
{
    if (!sname)
        return 0U;
    if (strcmp(sname, "module_ops") == 0 ||
        strcmp(sname, "__kvm_nvhe_module_ops") == 0 ||
        strcmp(sname, "pkvm_ops") == 0 ||
        strcmp(sname, "__kvm_nvhe_pkvm_ops") == 0)
        return RURIHV_EL2_SYM_MODULE_OPS;
    if (strcmp(sname, "memcpy") == 0 ||
        strcmp(sname, "__memcpy") == 0 ||
        strcmp(sname, "__kvm_nvhe_memcpy") == 0 ||
        strcmp(sname, "__kvm_nvhe___memcpy") == 0)
        return RURIHV_EL2_SYM_MEMCPY;
    if (strcmp(sname, "memset") == 0 ||
        strcmp(sname, "__memset") == 0 ||
        strcmp(sname, "__kvm_nvhe_memset") == 0 ||
        strcmp(sname, "__kvm_nvhe___memset") == 0)
        return RURIHV_EL2_SYM_MEMSET;
    if (strcmp(sname, "memcmp") == 0 ||
        strcmp(sname, "bcmp") == 0 ||
        strcmp(sname, "__memcmp") == 0 ||
        strcmp(sname, "__kvm_nvhe_memcmp") == 0)
        return RURIHV_EL2_SYM_MEMCMP;
    if (strcmp(sname, "memmove") == 0 ||
        strcmp(sname, "__memmove") == 0 ||
        strcmp(sname, "__kvm_nvhe_memmove") == 0 ||
        strcmp(sname, "__kvm_nvhe___memmove") == 0)
        return RURIHV_EL2_SYM_MEMMOVE;
    return 0U;
}

static int rurihv_init_sym_rank(const char *sname, bool hyp_only)
{
    if (!sname)
        return 0;
    if (strcmp(sname, "el2_mod_init") == 0)
        return 5;
    if (strcmp(sname, "rurihv_el2_mod_init") == 0)
        return 4;
    if (strcmp(sname, "__kvm_nvhe_el2_mod_init") == 0)
        return 3;
    if (strcmp(sname, "__kvm_nvhe_rurihv_el2_mod_init") == 0)
        return 2;
    if (!hyp_only && strcmp(sname, "init_module") == 0)
        return 1;
    return 0;
}

static int rurihv_exit_sym_rank(const char *sname, bool hyp_only)
{
    if (!sname)
        return 0;
    if (strcmp(sname, "el2_mod_exit") == 0)
        return 5;
    if (strcmp(sname, "rurihv_el2_mod_exit") == 0)
        return 4;
    if (strcmp(sname, "__kvm_nvhe_el2_mod_exit") == 0)
        return 3;
    if (strcmp(sname, "__kvm_nvhe_rurihv_el2_mod_exit") == 0)
        return 2;
    if (!hyp_only && strcmp(sname, "cleanup_module") == 0)
        return 1;
    return 0;
}

static int rurihv_map_mod_page_with_topup(__u64 pfn, __u64 page_hyp_va, __u32 prot_kind)
{
    int attempt;
    long rc = -ENOMEM;

    for (attempt = 0; attempt < 4; ++attempt) {
        rc = rurihv_hvc_call(RURIHV_HVC_OP_MOD_MAP_PAGE,
                              (unsigned long)pfn,
                              (unsigned long)page_hyp_va,
                              (unsigned long)prot_kind);
        if (rc != -ENOMEM)
            break;
#if !defined(MODULE) && defined(CONFIG_CMA)
        if (pkvm_host_stage2_topup(GFP_KERNEL) != 0)
            break;
#else
        break;
#endif
    }
    return (int)rc;
}

static __u64 rurihv_get_or_emit_plt(unsigned long *page_vas,
                                     __u64 hyp_va_base,
                                     size_t plt_base_off,
                                     struct rurihv_plt_entry *plts,
                                     __u32 *plt_count,
                                     __u64 target_va)
{
    __u32 i;
    size_t entry_off;
    __u64 veneer_va;
    u32 ldr_x16 = 0x58000050U;
    u32 br_x16  = 0xd61f0200U;

    for (i = 0; i < *plt_count; ++i) {
        if (plts[i].target_va == target_va)
            return plts[i].veneer_va;
    }
    if (*plt_count >= RURIHV_EL2_MAX_EXT_PLT)
        return 0ULL;

    entry_off = plt_base_off + (size_t)(*plt_count) * 16UL;
    veneer_va = hyp_va_base + (__u64)entry_off;
    rurihv_mod_buf_write(page_vas, entry_off + 0UL, &ldr_x16, 4UL);
    rurihv_mod_buf_write(page_vas, entry_off + 4UL, &br_x16, 4UL);
    rurihv_mod_buf_write(page_vas, entry_off + 8UL, &target_va, 8UL);

    plts[*plt_count].target_va = target_va;
    plts[*plt_count].veneer_va = veneer_va;
    (*plt_count)++;
    return veneer_va;
}

static int rurihv_emit_bti_branch_stub(unsigned long *page_vas,
                                        size_t stub_off,
                                        size_t target_off)
{
    u32 bti_c = 0xd503245fU;
    s64 disp = (s64)target_off - (s64)(stub_off + 4UL);
    u32 b_insn;

    if ((disp & 3LL) != 0LL || disp < -(1LL << 27) || disp >= (1LL << 27))
        return -ENOEXEC;
    b_insn = 0x14000000U | ((u32)(disp >> 2) & 0x03ffffffU);
    rurihv_mod_buf_write(page_vas, stub_off + 0UL, &bti_c, 4UL);
    rurihv_mod_buf_write(page_vas, stub_off + 4UL, &b_insn, 4UL);
    return 0;
}

static int rurihv_apply_one_rela(unsigned long *page_vas,
                                  __u64 hyp_va_base,
                                  size_t total_bytes,
                                  size_t loc_off,
                                  __u32 r_type,
                                  __u64 S,
                                  __s64 A,
                                  size_t plt_base_off,
                                  struct rurihv_plt_entry *plts,
                                  __u32 *plt_count,
                                  char err_buf[56])
{
    __u64 val = (__u64)((__s64)S + A);
    __u64 P = hyp_va_base + (__u64)loc_off;

    switch (r_type) {
    case 0U:
    case 256U:
        return 0;
    case R_AARCH64_ABS64:
        if (loc_off + 8UL > total_bytes)
            return -ENOEXEC;
        rurihv_mod_buf_write(page_vas, loc_off, &val, 8UL);
        return 0;
    case R_AARCH64_ABS32: {
        u32 v32 = (u32)val;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if ((__s64)val < -(1LL << 31) || (__s64)val >= (1LL << 32)) {
            scnprintf(err_buf, 56, "ABS32 overflow");
            return -ERANGE;
        }
        rurihv_mod_buf_write(page_vas, loc_off, &v32, 4UL);
        return 0;
    }
    case R_AARCH64_ABS16: {
        u16 v16 = (u16)val;
        if (loc_off + 2UL > total_bytes)
            return -ENOEXEC;
        rurihv_mod_buf_write(page_vas, loc_off, &v16, 2UL);
        return 0;
    }
    case R_AARCH64_PREL64: {
        u64 prel = val - P;
        if (loc_off + 8UL > total_bytes)
            return -ENOEXEC;
        rurihv_mod_buf_write(page_vas, loc_off, &prel, 8UL);
        return 0;
    }
    case R_AARCH64_PREL32: {
        s64 prel = (s64)val - (s64)P;
        u32 v32 = (u32)prel;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if (prel < -(1LL << 31) || prel >= (1LL << 32)) {
            scnprintf(err_buf, 56, "PREL32 overflow");
            return -ERANGE;
        }
        rurihv_mod_buf_write(page_vas, loc_off, &v32, 4UL);
        return 0;
    }
    case R_AARCH64_PREL16: {
        u16 v16 = (u16)(val - P);
        if (loc_off + 2UL > total_bytes)
            return -ENOEXEC;
        rurihv_mod_buf_write(page_vas, loc_off, &v16, 2UL);
        return 0;
    }
    case R_AARCH64_MOVW_UABS_G0:
    case R_AARCH64_MOVW_UABS_G0_NC:
    case R_AARCH64_MOVW_UABS_G1:
    case R_AARCH64_MOVW_UABS_G1_NC:
    case R_AARCH64_MOVW_UABS_G2:
    case R_AARCH64_MOVW_UABS_G2_NC:
    case R_AARCH64_MOVW_UABS_G3: {
        u32 insn, imm16;
        unsigned int shift = 0U;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if (r_type == R_AARCH64_MOVW_UABS_G1 || r_type == R_AARCH64_MOVW_UABS_G1_NC)
            shift = 16U;
        else if (r_type == R_AARCH64_MOVW_UABS_G2 || r_type == R_AARCH64_MOVW_UABS_G2_NC)
            shift = 32U;
        else if (r_type == R_AARCH64_MOVW_UABS_G3)
            shift = 48U;
        imm16 = (u32)((val >> shift) & 0xffffULL);
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~(0xffffU << 5)) | (imm16 << 5);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_ADR_PREL_LO21: {
        s64 disp = (s64)val - (s64)P;
        u32 insn, imm;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if (disp < -(1LL << 20) || disp >= (1LL << 20)) {
            scnprintf(err_buf, 56, "ADR_PREL_LO21 out of range");
            return -ERANGE;
        }
        imm = (u32)disp & 0x1fffffU;
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn &= ~((0x3U << 29) | (0x7ffffU << 5));
        insn |= ((imm & 0x3U) << 29) | ((imm >> 2) << 5);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_ADR_PREL_PG_HI21:
    case R_AARCH64_ADR_PREL_PG_HI21_NC: {
        s64 page_disp = ((s64)(val & ~0xfffULL) - (s64)(P & ~0xfffULL)) >> 12;
        u32 insn, imm;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if (r_type == R_AARCH64_ADR_PREL_PG_HI21 &&
            (page_disp < -(1LL << 20) || page_disp >= (1LL << 20))) {
            scnprintf(err_buf, 56, "ADRP >4GB (use ops/api ptr)");
            return -ERANGE;
        }
        imm = (u32)page_disp & 0x1fffffU;
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn &= ~((0x3U << 29) | (0x7ffffU << 5));
        insn |= ((imm & 0x3U) << 29) | ((imm >> 2) << 5);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_ADD_ABS_LO12_NC: {
        u32 insn;
        u32 imm12 = (u32)(val & 0xfffULL);
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~(0xfffU << 10)) | (imm12 << 10);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_LDST8_ABS_LO12_NC:
    case R_AARCH64_LDST16_ABS_LO12_NC:
    case R_AARCH64_LDST32_ABS_LO12_NC:
    case R_AARCH64_LDST64_ABS_LO12_NC:
    case R_AARCH64_LDST128_ABS_LO12_NC: {
        unsigned int shift = 0U;
        u32 insn, imm12;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if (r_type == R_AARCH64_LDST16_ABS_LO12_NC)
            shift = 1U;
        else if (r_type == R_AARCH64_LDST32_ABS_LO12_NC)
            shift = 2U;
        else if (r_type == R_AARCH64_LDST64_ABS_LO12_NC)
            shift = 3U;
        else if (r_type == R_AARCH64_LDST128_ABS_LO12_NC)
            shift = 4U;
        if ((val & ((1ULL << shift) - 1ULL)) != 0ULL) {
            scnprintf(err_buf, 56, "misaligned LDST_ABS_LO12");
            return -ENOEXEC;
        }
        imm12 = (u32)((val & 0xfffULL) >> shift);
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~(0xfffU << 10)) | (imm12 << 10);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_LD_PREL_LO19:
    case R_AARCH64_CONDBR19: {
        s64 disp = (s64)val - (s64)P;
        u32 insn, imm19;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if ((disp & 3LL) != 0LL || disp < -(1LL << 20) || disp >= (1LL << 20)) {
            scnprintf(err_buf, 56, "CONDBR19/PREL19 out of range");
            return -ERANGE;
        }
        imm19 = ((u32)(disp >> 2)) & 0x7ffffU;
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~(0x7ffffU << 5)) | (imm19 << 5);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_TSTBR14: {
        s64 disp = (s64)val - (s64)P;
        u32 insn, imm14;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if ((disp & 3LL) != 0LL || disp < -(1LL << 15) || disp >= (1LL << 15)) {
            scnprintf(err_buf, 56, "TSTBR14 out of range");
            return -ERANGE;
        }
        imm14 = ((u32)(disp >> 2)) & 0x3fffU;
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~(0x3fffU << 5)) | (imm14 << 5);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    case R_AARCH64_JUMP26:
    case R_AARCH64_CALL26: {
        s64 disp = (s64)val - (s64)P;
        u32 insn;
        if (loc_off + 4UL > total_bytes)
            return -ENOEXEC;
        if ((disp & 3LL) != 0LL)
            return -ENOEXEC;
        if (disp < -(1LL << 27) || disp >= (1LL << 27)) {
            __u64 veneer = rurihv_get_or_emit_plt(
                page_vas, hyp_va_base, plt_base_off, plts, plt_count, val);
            if (veneer == 0ULL) {
                scnprintf(err_buf, 56, "EL2 PLT table full");
                return -ENOSPC;
            }
            disp = (s64)veneer - (s64)P;
            if ((disp & 3LL) != 0LL || disp < -(1LL << 27) || disp >= (1LL << 27)) {
                scnprintf(err_buf, 56, "PLT veneer out of range");
                return -ERANGE;
            }
        }
        rurihv_mod_buf_read(page_vas, loc_off, &insn, 4UL);
        insn = (insn & ~0x03ffffffU) | ((u32)(disp >> 2) & 0x03ffffffU);
        rurihv_mod_buf_write(page_vas, loc_off, &insn, 4UL);
        return 0;
    }
    default:
        scnprintf(err_buf, 56, "unsupported reloc type %u", r_type);
        return -ENOEXEC;
    }
}

struct rurihv_loader_work {
    bool sec_loaded[512];
    __u8 sec_prot[512];
    size_t sec_mod_off[512];
    unsigned long page_vas[RURIHV_MAX_EL2_MOD_PAGES];
    __u64 page_pfns[RURIHV_MAX_EL2_MOD_PAGES];
    struct rurihv_plt_entry plts[RURIHV_EL2_MAX_EXT_PLT];
};

static long rurihv_el2_insmod_kernel(struct rurihv_el2_insmod_req *io_req,
                                     const u8 *img,
                                     size_t img_sz)
{
    struct rurihv_el2_insmod_req req;
    struct rurihv_loader_work *wk = NULL;
    const Elf64_Ehdr *ehdr;
    const Elf64_Shdr *shdrs;
    const char *shstrtab;
    size_t shstr_sz;
    bool hyp_only = false;
    u16 i;
    size_t cur_off = 0UL;
    size_t plt_base_off = 0UL;
    size_t init_stub_off = 0UL;
    size_t exit_stub_off = 0UL;
    size_t exec_pages = 0UL, ro_pages = 0UL, rw_pages = 0UL, total_pages = 0UL;
    size_t ro_base_off, rw_base_off, total_bytes;
    int slot_idx = -1;
    __u64 hyp_va_base = 0ULL;
    const Elf64_Shdr *symtab_sec = NULL;
    const Elf64_Sym *syms = NULL;
    size_t nr_syms = 0UL;
    const char *strtab = NULL;
    size_t strtab_sz = 0UL;
    int best_init_rank = 0, best_exit_rank = 0;
    size_t init_target_off = 0UL, exit_target_off = 0UL;
    bool has_init = false, has_exit = false;
    __u32 plt_count = 0U;
    size_t mapped_pages = 0UL;
    __u32 pending_ipi = 0U;
    long rc = 0;

    if (!io_req)
        return -EINVAL;
    req = *io_req;

    req.out_mod_id = 0U;
    req.out_init_rc = 0;
    req.out_hyp_va = 0ULL;
    req.out_nr_pages = 0U;
    memset(req.out_err_msg, 0, sizeof(req.out_err_msg));
    req.mod_name[sizeof(req.mod_name) - 1] = '\0';

    if (!img ||
        img_sz < sizeof(Elf64_Ehdr) ||
        img_sz > RURIHV_EL2_MAX_IMAGE_BYTES) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "invalid image size");
        *io_req = req;
        return -EINVAL;
    }

    wk = kzalloc(sizeof(*wk), GFP_KERNEL);
    if (!wk) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "out of EL1 staging memory");
        *io_req = req;
        return -ENOMEM;
    }

    ehdr = (const Elf64_Ehdr *)img;
    if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr->e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr->e_ident[EI_DATA] != ELFDATA2LSB ||
        ehdr->e_type != ET_REL ||
        ehdr->e_machine != EM_AARCH64 ||
        ehdr->e_shentsize != sizeof(Elf64_Shdr) ||
        ehdr->e_shnum == 0 || ehdr->e_shnum > 512 ||
        ehdr->e_shstrndx >= ehdr->e_shnum) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "not an AArch64 ELF64 ET_REL .ko/.o");
        rc = -ENOEXEC;
        goto out_free_stage;
    }

    if (ehdr->e_shoff > img_sz ||
        (size_t)ehdr->e_shnum * sizeof(Elf64_Shdr) > img_sz - (size_t)ehdr->e_shoff) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "corrupt ELF section header table");
        rc = -ENOEXEC;
        goto out_free_stage;
    }

    shdrs = (const Elf64_Shdr *)(img + ehdr->e_shoff);
    for (i = 0; i < ehdr->e_shnum; ++i) {
        if (shdrs[i].sh_type != SHT_NOBITS) {
            if (shdrs[i].sh_offset > img_sz ||
                shdrs[i].sh_size > img_sz - (size_t)shdrs[i].sh_offset) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "section %u exceeds file size", i);
                rc = -ENOEXEC;
                goto out_free_stage;
            }
        } else if (shdrs[i].sh_size > RURIHV_EL2_MAX_IMAGE_BYTES) {
            scnprintf(req.out_err_msg, sizeof(req.out_err_msg), ".bss section too large");
            rc = -EFBIG;
            goto out_free_stage;
        }
        if (shdrs[i].sh_type == SHT_SYMTAB)
            symtab_sec = &shdrs[i];
    }

    if (shdrs[ehdr->e_shstrndx].sh_type != SHT_STRTAB ||
        shdrs[ehdr->e_shstrndx].sh_size == 0) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "invalid shstrtab");
        rc = -ENOEXEC;
        goto out_free_stage;
    }
    shstrtab = (const char *)(img + shdrs[ehdr->e_shstrndx].sh_offset);
    shstr_sz = (size_t)shdrs[ehdr->e_shstrndx].sh_size;
    if (shstrtab[shstr_sz - 1] != '\0') {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "unterminated shstrtab");
        rc = -ENOEXEC;
        goto out_free_stage;
    }

    if (!symtab_sec || symtab_sec->sh_entsize != sizeof(Elf64_Sym) ||
        symtab_sec->sh_link >= ehdr->e_shnum ||
        shdrs[symtab_sec->sh_link].sh_type != SHT_STRTAB ||
        shdrs[symtab_sec->sh_link].sh_size == 0) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "missing ELF .symtab/.strtab");
        rc = -ENOEXEC;
        goto out_free_stage;
    }
    syms = (const Elf64_Sym *)(img + symtab_sec->sh_offset);
    nr_syms = (size_t)symtab_sec->sh_size / sizeof(Elf64_Sym);
    strtab = (const char *)(img + shdrs[symtab_sec->sh_link].sh_offset);
    strtab_sz = (size_t)shdrs[symtab_sec->sh_link].sh_size;
    if (strtab[strtab_sz - 1] != '\0') {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "unterminated strtab");
        rc = -ENOEXEC;
        goto out_free_stage;
    }

    for (i = 1; i < ehdr->e_shnum; ++i) {
        const char *sname;
        if (shdrs[i].sh_name >= shstr_sz)
            continue;
        sname = shstrtab + shdrs[i].sh_name;
        if ((shdrs[i].sh_flags & SHF_ALLOC) &&
            (shdrs[i].sh_flags & SHF_EXECINSTR) &&
            shdrs[i].sh_size > 0 &&
            (strcmp(sname, ".hyp.text") == 0 || strncmp(sname, ".hyp.text.", 10) == 0)) {
            hyp_only = true;
            break;
        }
    }

    for (i = 1; i < ehdr->e_shnum; ++i) {
        const char *sname;
        if (!(shdrs[i].sh_flags & SHF_ALLOC))
            continue;
        if (shdrs[i].sh_name >= shstr_sz) {
            scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "corrupt section name");
            rc = -ENOEXEC;
            goto out_free_stage;
        }
        sname = shstrtab + shdrs[i].sh_name;
        if (rurihv_is_skipped_meta_section(sname))
            continue;
        if (hyp_only && strncmp(sname, ".hyp.", 5) != 0)
            continue;

        wk->sec_loaded[i] = true;
        if (shdrs[i].sh_flags & SHF_EXECINSTR)
            wk->sec_prot[i] = RURIHV_EL2_PROT_EXEC;
        else if (shdrs[i].sh_flags & SHF_WRITE)
            wk->sec_prot[i] = RURIHV_EL2_PROT_RW;
        else
            wk->sec_prot[i] = RURIHV_EL2_PROT_RO;
    }

    cur_off = 0UL;
    for (i = 1; i < ehdr->e_shnum; ++i) {
        size_t align;
        if (!wk->sec_loaded[i] || wk->sec_prot[i] != RURIHV_EL2_PROT_EXEC)
            continue;
        align = (size_t)shdrs[i].sh_addralign;
        if (align < 4UL)
            align = 4UL;
        if (align > PAGE_SIZE)
            align = PAGE_SIZE;
        cur_off = ALIGN(cur_off, align);
        wk->sec_mod_off[i] = cur_off;
        cur_off += (size_t)shdrs[i].sh_size;
    }
    if (cur_off == 0UL) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "no executable EL2 code section");
        rc = -ENOEXEC;
        goto out_free_stage;
    }
    plt_base_off = ALIGN(cur_off, 8UL);
    init_stub_off = plt_base_off + (size_t)RURIHV_EL2_MAX_EXT_PLT * 16UL;
    exit_stub_off = init_stub_off + 8UL;
    cur_off = exit_stub_off + 8UL;
    exec_pages = PAGE_ALIGN(cur_off) >> PAGE_SHIFT;

    ro_base_off = exec_pages << PAGE_SHIFT;
    cur_off = ro_base_off;
    for (i = 1; i < ehdr->e_shnum; ++i) {
        size_t align;
        if (!wk->sec_loaded[i] || wk->sec_prot[i] != RURIHV_EL2_PROT_RO)
            continue;
        align = (size_t)shdrs[i].sh_addralign;
        if (align < 8UL)
            align = 8UL;
        if (align > PAGE_SIZE)
            align = PAGE_SIZE;
        cur_off = ALIGN(cur_off, align);
        wk->sec_mod_off[i] = cur_off;
        cur_off += (size_t)shdrs[i].sh_size;
    }
    ro_pages = PAGE_ALIGN(cur_off - ro_base_off) >> PAGE_SHIFT;

    rw_base_off = (exec_pages + ro_pages) << PAGE_SHIFT;
    cur_off = rw_base_off;
    for (i = 1; i < ehdr->e_shnum; ++i) {
        size_t align;
        if (!wk->sec_loaded[i] || wk->sec_prot[i] != RURIHV_EL2_PROT_RW)
            continue;
        align = (size_t)shdrs[i].sh_addralign;
        if (align < 8UL)
            align = 8UL;
        if (align > PAGE_SIZE)
            align = PAGE_SIZE;
        cur_off = ALIGN(cur_off, align);
        wk->sec_mod_off[i] = cur_off;
        cur_off += (size_t)shdrs[i].sh_size;
    }
    rw_pages = PAGE_ALIGN(cur_off - rw_base_off) >> PAGE_SHIFT;

    total_pages = exec_pages + ro_pages + rw_pages;
    if (total_pages == 0UL || total_pages > RURIHV_MAX_EL2_MOD_PAGES) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg),
                  "module pages (%zu) exceeds limit %u",
                  total_pages, RURIHV_MAX_EL2_MOD_PAGES);
        rc = -EFBIG;
        goto out_free_stage;
    }
    total_bytes = total_pages << PAGE_SHIFT;

    {
        size_t si;
        for (si = 1; si < nr_syms; ++si) {
            const Elf64_Sym *sym = &syms[si];
            const char *sname;
            int ir, er;

            if (sym->st_name >= strtab_sz ||
                sym->st_shndx == SHN_UNDEF ||
                sym->st_shndx >= ehdr->e_shnum ||
                !wk->sec_loaded[sym->st_shndx] ||
                wk->sec_prot[sym->st_shndx] != RURIHV_EL2_PROT_EXEC)
                continue;
            if (sym->st_value >= shdrs[sym->st_shndx].sh_size)
                continue;
            sname = strtab + sym->st_name;
            ir = rurihv_init_sym_rank(sname, hyp_only);
            if (ir > best_init_rank) {
                best_init_rank = ir;
                init_target_off = wk->sec_mod_off[sym->st_shndx] + (size_t)sym->st_value;
                has_init = true;
            }
            er = rurihv_exit_sym_rank(sname, hyp_only);
            if (er > best_exit_rank) {
                best_exit_rank = er;
                exit_target_off = wk->sec_mod_off[sym->st_shndx] + (size_t)sym->st_value;
                has_exit = true;
            }
        }
    }

    if (!has_init) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "missing el2_mod_init symbol");
        rc = -ENOENT;
        goto out_free_stage;
    }

    {
        size_t pi;
        for (pi = 0; pi < total_pages; ++pi) {
            unsigned long pva = get_zeroed_page(GFP_KERNEL);
            if (!pva) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "page alloc failed");
                rc = -ENOMEM;
                goto out_free_pages;
            }
            wk->page_vas[pi] = pva;
            wk->page_pfns[pi] = virt_to_phys((void *)pva) >> PAGE_SHIFT;
        }
    }

    for (i = 1; i < ehdr->e_shnum; ++i) {
        if (!wk->sec_loaded[i] || shdrs[i].sh_type == SHT_NOBITS || shdrs[i].sh_size == 0)
            continue;
        rurihv_mod_buf_write(wk->page_vas,
                              wk->sec_mod_off[i],
                              img + shdrs[i].sh_offset,
                              (size_t)shdrs[i].sh_size);
    }

    mutex_lock(&g_drv.lock);

    /* Reject duplicate `mod_name` so idempotent auto-load never double-loads the same module! */
    if (req.mod_name[0] != '\0') {
        for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
            if (g_el1_mods[i].active && strcmp(g_el1_mods[i].mod_name, req.mod_name) == 0) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "module already loaded");
                req.out_mod_id = g_el1_mods[i].mod_id;
                req.out_hyp_va = g_el1_mods[i].hyp_va;
                req.out_nr_pages = g_el1_mods[i].nr_pages;
                rc = -EEXIST;
                goto out_unlock;
            }
        }
    }

    for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        if (!g_el1_mods[i].active) {
            slot_idx = (int)i;
            break;
        }
    }
    if (slot_idx < 0) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "all %u EL2 module slots busy",
                  RURIHV_MAX_EL2_MODS);
        rc = -ENOSPC;
        goto out_unlock;
    }

    if (req.mod_name[0] == '\0')
        scnprintf(req.mod_name, sizeof(req.mod_name), "el2_mod_%d", slot_idx);

    hyp_va_base = (__u64)rurihv_hvc_call(RURIHV_HVC_OP_MOD_ALLOC,
                                          (unsigned long)slot_idx,
                                          (unsigned long)total_pages,
                                          (unsigned long)exec_pages);
    if (hyp_va_base == 0ULL || IS_ERR_VALUE((unsigned long)hyp_va_base)) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "EL2 VA allocation failed");
        rc = -ENOMEM;
        goto out_unlock;
    }

    for (i = 1; i < ehdr->e_shnum; ++i) {
        const Elf64_Rela *relas;
        size_t nr_relas, ri;
        u32 target_sec;

        if (shdrs[i].sh_type != SHT_RELA)
            continue;
        target_sec = shdrs[i].sh_info;
        if (target_sec >= ehdr->e_shnum || !wk->sec_loaded[target_sec])
            continue;
        if (shdrs[i].sh_entsize != sizeof(Elf64_Rela)) {
            scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "invalid Elf64_Rela entsize");
            rc = -ENOEXEC;
            goto out_unlock;
        }

        relas = (const Elf64_Rela *)(img + shdrs[i].sh_offset);
        nr_relas = (size_t)shdrs[i].sh_size / sizeof(Elf64_Rela);
        for (ri = 0; ri < nr_relas; ++ri) {
            u32 r_type = (u32)ELF64_R_TYPE(relas[ri].r_info);
            u32 r_sym = (u32)ELF64_R_SYM(relas[ri].r_info);
            const Elf64_Sym *sym;
            __u64 S = 0ULL;
            size_t loc_off;
            int rel_rc;

            if (r_type == 0U || r_type == 256U)
                continue;
            if (r_sym >= nr_syms || relas[ri].r_offset >= shdrs[target_sec].sh_size) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "out-of-bounds relocation");
                rc = -ENOEXEC;
                goto out_unlock;
            }
            sym = &syms[r_sym];
            if (sym->st_shndx == SHN_ABS) {
                S = sym->st_value;
            } else if (sym->st_shndx == SHN_COMMON) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "SHN_COMMON unsupported");
                rc = -ENOEXEC;
                goto out_unlock;
            } else if (sym->st_shndx != SHN_UNDEF) {
                if (sym->st_shndx >= ehdr->e_shnum || !wk->sec_loaded[sym->st_shndx]) {
                    scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "reloc refs non-EL2 section");
                    rc = -ENOEXEC;
                    goto out_unlock;
                }
                S = hyp_va_base + (__u64)wk->sec_mod_off[sym->st_shndx] + sym->st_value;
            } else {
                const char *sname = (sym->st_name < strtab_sz) ? (strtab + sym->st_name) : "?";
                __u32 ext_id = rurihv_lookup_ext_el2_sym_id(sname);
                if (ext_id == 0U) {
                    scnprintf(req.out_err_msg, sizeof(req.out_err_msg),
                              "unresolved EL2 sym: %.32s", sname);
                    rc = -ENOENT;
                    goto out_unlock;
                }
                S = (__u64)rurihv_hvc_call(RURIHV_HVC_OP_MOD_QUERY_SYM, ext_id, 0, 0);
                if (S == 0ULL) {
                    scnprintf(req.out_err_msg, sizeof(req.out_err_msg),
                              "EL2 sym unavailable: %.30s", sname);
                    rc = -ENOENT;
                    goto out_unlock;
                }
            }

            loc_off = wk->sec_mod_off[target_sec] + (size_t)relas[ri].r_offset;
            rel_rc = rurihv_apply_one_rela(
                wk->page_vas,
                hyp_va_base,
                total_bytes,
                loc_off,
                r_type,
                S,
                relas[ri].r_addend,
                plt_base_off,
                wk->plts,
                &plt_count,
                req.out_err_msg);
            if (rel_rc != 0) {
                rc = rel_rc;
                goto out_unlock;
            }
        }
    }

    rc = rurihv_emit_bti_branch_stub(wk->page_vas, init_stub_off, init_target_off);
    if (rc != 0) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "init stub branch out of range");
        goto out_unlock;
    }
    if (has_exit) {
        rc = rurihv_emit_bti_branch_stub(wk->page_vas, exit_stub_off, exit_target_off);
        if (rc != 0) {
            scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "exit stub branch out of range");
            goto out_unlock;
        }
    }

    {
        size_t pi;
        for (pi = 0; pi < total_pages; ++pi)
            rurihv_clean_inval_dcache_page(wk->page_vas[pi]);

        for (pi = 0; pi < total_pages; ++pi) {
            __u32 prot = (pi < exec_pages)
                ? RURIHV_EL2_PROT_EXEC
                : ((pi < exec_pages + ro_pages) ? RURIHV_EL2_PROT_RO : RURIHV_EL2_PROT_RW);
            int mrc = rurihv_map_mod_page_with_topup(
                wk->page_pfns[pi],
                hyp_va_base + (__u64)pi * PAGE_SIZE,
                prot);
            if (mrc != 0) {
                scnprintf(req.out_err_msg, sizeof(req.out_err_msg),
                          "EL2 map_module_pages failed (%d)", mrc);
                rc = mrc;
                goto out_unmap_donated;
            }
            mapped_pages++;
        }
    }

    {
        __u64 init_stub_va = hyp_va_base + (__u64)init_stub_off;
        __u64 exit_stub_va = has_exit ? (hyp_va_base + (__u64)exit_stub_off) : 0ULL;
        __s32 init_rc = 0;
        __u32 mod_id = 0U;
        __u32 hflags = 0U;

        memset(g_drv.aux_virt, 0, 16);
        rc = rurihv_hvc_call(RURIHV_HVC_OP_MOD_FINALIZE,
                              (unsigned long)slot_idx,
                              (unsigned long)init_stub_va,
                              (unsigned long)exit_stub_va);
        memcpy(&init_rc, g_drv.aux_virt, sizeof(init_rc));
        memcpy(&mod_id, (const u8 *)g_drv.aux_virt + 4, sizeof(mod_id));
        memcpy(&hflags, (const u8 *)g_drv.aux_virt + 8, sizeof(hflags));
        req.out_init_rc = init_rc;

        if (rc != 0 || init_rc != 0) {
            scnprintf(req.out_err_msg, sizeof(req.out_err_msg),
                      "el2_mod_init returned %d", (int)init_rc);
            if (rc == 0)
                rc = -ENOEXEC;
            goto out_unmap_donated;
        }

        {
            struct rurihv_el1_mod_record *rec = &g_el1_mods[slot_idx];
            size_t pi;

            rec->active = true;
            rec->mod_id = mod_id;
            rec->nr_pages = (__u32)total_pages;
            rec->exec_pages = (__u32)exec_pages;
            rec->ro_pages = (__u32)ro_pages;
            rec->hook_flags = hflags;
            rec->hyp_va = hyp_va_base;
            rec->init_hyp_va = hyp_va_base + (__u64)init_target_off;
            rec->exit_hyp_va = has_exit ? (hyp_va_base + (__u64)exit_target_off) : 0ULL;
            strscpy(rec->mod_name, req.mod_name, sizeof(rec->mod_name));
            for (pi = 0; pi < total_pages; ++pi) {
                rec->page_vas[pi] = wk->page_vas[pi];
                rec->page_pfns[pi] = wk->page_pfns[pi];
                wk->page_vas[pi] = 0UL;
            }
        }

        pending_ipi = rurihv_consume_el2_watch_sync_locked();
        req.out_mod_id = mod_id;
        req.out_hyp_va = hyp_va_base;
        req.out_nr_pages = (__u32)total_pages;
    }

    mutex_unlock(&g_drv.lock);
    rurihv_run_pending_ipi_and_wake(pending_ipi);
    goto out_free_stage;

out_unmap_donated:
    while (mapped_pages > 0UL) {
        --mapped_pages;
        (void)rurihv_hvc_call(RURIHV_HVC_OP_MOD_UNMAP_PAGE,
                               (unsigned long)wk->page_pfns[mapped_pages],
                               (unsigned long)(hyp_va_base + (__u64)mapped_pages * PAGE_SIZE),
                               0);
    }
out_unlock:
    mutex_unlock(&g_drv.lock);
out_free_pages:
    if (wk) {
        size_t pi;
        for (pi = 0; pi < total_pages; ++pi) {
            if (wk->page_vas[pi] != 0UL)
                free_page(wk->page_vas[pi]);
        }
    }
out_free_stage:
    kfree(wk);
    *io_req = req;
    return rc;
}

static long rurihv_el2_insmod(struct rurihv_el2_insmod_req __user *ureq)
{
    struct rurihv_el2_insmod_req req;
    u8 *img = NULL;
    size_t img_sz;
    long rc;

    if (!ureq || copy_from_user(&req, ureq, sizeof(req)))
        return -EFAULT;

    req.out_mod_id = 0U;
    req.out_init_rc = 0;
    req.out_hyp_va = 0ULL;
    req.out_nr_pages = 0U;
    memset(req.out_err_msg, 0, sizeof(req.out_err_msg));

    if (req.image_user_ptr == 0ULL ||
        req.image_size < sizeof(Elf64_Ehdr) ||
        req.image_size > RURIHV_EL2_MAX_IMAGE_BYTES) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "invalid image size");
        rc = -EINVAL;
        goto out_copy;
    }

    img_sz = (size_t)req.image_size;
    img = (u8 *)vmalloc(img_sz);
    if (!img) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "out of EL1 staging memory");
        rc = -ENOMEM;
        goto out_copy;
    }
    if (copy_from_user(img, (const void __user *)(uintptr_t)req.image_user_ptr, img_sz)) {
        scnprintf(req.out_err_msg, sizeof(req.out_err_msg), "EFAULT reading ELF image");
        vfree(img);
        rc = -EFAULT;
        goto out_copy;
    }

    rc = rurihv_el2_insmod_kernel(&req, img, img_sz);
    vfree(img);
out_copy:
    (void)copy_to_user(ureq, &req, sizeof(req));
    return rc;
}

static long rurihv_el2_rmmod(__u32 mod_id)
{
    int slot_idx = -1;
    __u32 i, p, nr_pages;
    __u64 hyp_va;
    __u32 pending_ipi;
    struct rurihv_el1_mod_record *rec;
    long rc;

    if (mod_id == 0U)
        return -EINVAL;

    mutex_lock(&g_drv.lock);
    for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        if (g_el1_mods[i].active && g_el1_mods[i].mod_id == mod_id) {
            slot_idx = (int)i;
            break;
        }
    }
    if (slot_idx < 0) {
        mutex_unlock(&g_drv.lock);
        return -ENOENT;
    }

    rec = &g_el1_mods[slot_idx];
    rc = rurihv_hvc_call(RURIHV_HVC_OP_MOD_EXIT, (unsigned long)slot_idx, 0, 0);
    if (rc != 0) {
        mutex_unlock(&g_drv.lock);
        return rc;
    }

    pending_ipi = rurihv_consume_el2_watch_sync_locked();
    nr_pages = rec->nr_pages;
    hyp_va = rec->hyp_va;
    mutex_unlock(&g_drv.lock);

    /* Ensure all CPUs disarm traps / VMID 1 before unmapping & freeing module pages */
    rurihv_run_pending_ipi_and_wake(pending_ipi);

    mutex_lock(&g_drv.lock);
    for (p = 0; p < nr_pages; ++p) {
        long urc = rurihv_hvc_call(RURIHV_HVC_OP_MOD_UNMAP_PAGE,
                                    (unsigned long)rec->page_pfns[p],
                                    (unsigned long)(hyp_va + (__u64)p * PAGE_SIZE),
                                    0);
        if (urc == 0 && rec->page_vas[p] != 0UL)
            free_page(rec->page_vas[p]);
        rec->page_vas[p] = 0UL;
        rec->page_pfns[p] = 0ULL;
    }
    rec->active = false;
    rec->mod_id = 0U;
    rec->nr_pages = 0U;
    rec->exec_pages = 0U;
    rec->ro_pages = 0U;
    rec->hook_flags = 0U;
    rec->hyp_va = 0ULL;
    rec->init_hyp_va = 0ULL;
    rec->exit_hyp_va = 0ULL;
    rec->mod_name[0] = '\0';
    mutex_unlock(&g_drv.lock);
    return 0;
}

static long rurihv_el2_lsmod(struct rurihv_el2_mod_info __user *ubuf, size_t max_items)
{
    size_t count = 0UL;
    __u32 live_flags[RURIHV_MAX_EL2_MODS];
    __u32 i;
    long err = 0;

    if (max_items > 0UL && !ubuf)
        return -EFAULT;

    memset(live_flags, 0, sizeof(live_flags));
    mutex_lock(&g_drv.lock);
    if (rurihv_hvc_call(RURIHV_HVC_OP_CORE_QUERY, 0, 0, 0) == 0 && g_drv.aux_virt)
        memcpy(live_flags, g_drv.aux_virt, sizeof(live_flags));

    for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        struct rurihv_el2_mod_info info;
        if (!g_el1_mods[i].active)
            continue;
        g_el1_mods[i].hook_flags = live_flags[i];
        if (max_items > 0UL && count < max_items) {
            memset(&info, 0, sizeof(info));
            info.mod_id = g_el1_mods[i].mod_id;
            info.nr_pages = g_el1_mods[i].nr_pages;
            info.hyp_va = g_el1_mods[i].hyp_va;
            info.init_hyp_va = g_el1_mods[i].init_hyp_va;
            info.hook_flags = g_el1_mods[i].hook_flags;
            info.exec_pages = g_el1_mods[i].exec_pages;
            strscpy(info.mod_name, g_el1_mods[i].mod_name, sizeof(info.mod_name));
            if (copy_to_user(ubuf + count, &info, sizeof(info))) {
                err = -EFAULT;
                break;
            }
        }
        if (max_items == 0UL || count < max_items)
            count++;
    }
    mutex_unlock(&g_drv.lock);

    return err != 0 ? err : (long)count;
}

static long rurihv_el2_mod_call(struct rurihv_el2_mod_call __user *ucall)
{
    struct rurihv_el2_mod_call call;
    __u32 pending_ipi = 0U;
    long rc;

    if (!ucall || copy_from_user(&call, ucall, sizeof(call)))
        return -EFAULT;
    if (call.mod_id == 0U)
        return -EINVAL;
    if (call.aux_len > RURIHV_EL2_MAX_AUX_BYTES)
        return -EINVAL;
    if (call.aux_flags != RURIHV_AUX_NONE &&
        (call.aux_len == 0U || call.aux_user_ptr == 0ULL))
        return -EINVAL;

    mutex_lock(&g_drv.lock);
    if ((call.aux_flags & RURIHV_AUX_IN) != 0U) {
        if (copy_from_user(g_drv.aux_virt,
                           (const void __user *)(uintptr_t)call.aux_user_ptr,
                           call.aux_len)) {
            mutex_unlock(&g_drv.lock);
            return -EFAULT;
        }
    }
    memcpy((u8 *)g_drv.aux_virt + 4032, call.args, 32);

    rc = rurihv_hvc_call(RURIHV_HVC_OP_MOD_CALL,
                          (unsigned long)call.mod_id,
                          (unsigned long)call.cmd,
                          (unsigned long)call.aux_len);
    if (rc == 0) {
        __u32 hflags = 0U;
        __u32 i;
        memcpy(call.result, (const u8 *)g_drv.aux_virt + 4064, 16);
        memcpy(&call.status, (const u8 *)g_drv.aux_virt + 4080, 8);
        memcpy(&hflags, (const u8 *)g_drv.aux_virt + 4088, 4);
        for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
            if (g_el1_mods[i].active && g_el1_mods[i].mod_id == call.mod_id) {
                g_el1_mods[i].hook_flags = hflags;
                break;
            }
        }
        if ((call.aux_flags & RURIHV_AUX_OUT) != 0U) {
            if (copy_to_user((void __user *)(uintptr_t)call.aux_user_ptr,
                             g_drv.aux_virt,
                             call.aux_len)) {
                pending_ipi = rurihv_consume_el2_watch_sync_locked();
                mutex_unlock(&g_drv.lock);
                rurihv_run_pending_ipi_and_wake(pending_ipi);
                return -EFAULT;
            }
        }
    }
    pending_ipi = rurihv_consume_el2_watch_sync_locked();
    mutex_unlock(&g_drv.lock);

    rurihv_run_pending_ipi_and_wake(pending_ipi);

    if (rc != 0)
        return rc;
    if (copy_to_user(ucall, &call, sizeof(call)))
        return -EFAULT;
    return 0;
}

static long rurihv_query_core_info(struct rurihv_core_info __user *uinfo)
{
    struct rurihv_core_info info;
    const struct rurihv_ring_hdr *hdr;
    __u32 i;

    if (!uinfo)
        return -EFAULT;

    memset(&info, 0, sizeof(info));
    info.abi_version = RURIHV_CORE_ABI_VERSION;

    mutex_lock(&g_drv.lock);
    (void)rurihv_hvc_call(RURIHV_HVC_OP_CORE_QUERY, 0, 0, 0);
    for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        if (g_el1_mods[i].active) {
            info.active_modules++;
            info.donated_pages += g_el1_mods[i].nr_pages;
        }
    }
    if (g_drv.cfg_virt) {
        info.s2_pool_used = g_drv.cfg_virt->s2_pool_used_out;
        info.s2_pool_total = g_drv.cfg_virt->s2_pool_pages;
        info.scope_uid_count = g_drv.cfg_virt->scope_uid_count;
    }
#ifndef MODULE
    info.watch_active = READ_ONCE(rurihv_watch_active) ? 1U : 0U;
#endif
    info.watch_cold_uid = (__u32)READ_ONCE(g_drv.cold_watch_uid);
    info.watch_pgd_pa = (__u64)READ_ONCE(g_drv.target_pgd_pa);
    hdr = (const struct rurihv_ring_hdr *)g_drv.ring_virt;
    if (hdr)
        info.dropped_events = READ_ONCE(hdr->dropped_events);
    info.boot_strikes = READ_ONCE(g_drv.boot_strikes);
    info.safe_mode = READ_ONCE(g_drv.safe_mode);
    info.early_autoloaded = READ_ONCE(g_drv.early_autoloaded);
    info.boot_completed = READ_ONCE(g_drv.boot_completed);
    mutex_unlock(&g_drv.lock);

    if (copy_to_user(uinfo, &info, sizeof(info)))
        return -EFAULT;
    return 0;
}

static long rurihv_set_scope_uids(const __u32 __user *uuids, size_t count)
{
    __u32 tmp[RURIHV_MAX_SCOPE_UIDS];

    if (count > RURIHV_MAX_SCOPE_UIDS)
        return -EINVAL;
    if (count > 0UL) {
        if (!uuids || copy_from_user(tmp, uuids, count * sizeof(__u32)))
            return -EFAULT;
    }

    mutex_lock(&g_drv.lock);
    if (g_drv.cfg_virt) {
        memset(g_drv.cfg_virt->scope_uids, 0, sizeof(g_drv.cfg_virt->scope_uids));
        if (count > 0UL)
            memcpy(g_drv.cfg_virt->scope_uids, tmp, count * sizeof(__u32));
        smp_wmb();
        g_drv.cfg_virt->scope_uid_count = (__u32)count;
    }
    mutex_unlock(&g_drv.lock);
    return 0;
}

#endif /* RURIHV_DRIVER_EL2_LOADER_H */
