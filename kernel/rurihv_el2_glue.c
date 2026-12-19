// SPDX-License-Identifier: GPL-2.0-only
/*
 * RuriHV Pure NS-EL2 Hypervisor Module Framework Core (`kernel/rurihv_el2_glue.c`).
 *
 * Compiled directly into `vmlinux` `.hyp.text` (`kvm_nvhe.o`). Provides dynamic
 * `.ko` VA allocation & page mapping, multi-module
 * trap / Stage-2 / context-switch / RPC hook dispatch, Stage-2 page pool management,
 * and cycle-exact PMUv3 + `CNTVOFF_EL2` timing compensation services to loaded EL2 modules.
 */

#include "rurihv_internal.h"
#if defined(MODULE) && defined(__KERNEL__)
#include <asm/kvm_pkvm_module.h>
#endif

struct pkvm_module_ops;
int rurihv_el2_module_init(const struct pkvm_module_ops *ops);
int rurihv_el2_perm_fault_handler(struct user_pt_regs *regs, __u64 esr, __u64 ipa);
bool rurihv_el2_default_trap_handler(struct user_pt_regs *regs);
void rurihv_el2_hvc_handler(struct user_pt_regs *regs);
bool rurihv_el2_resolve_user_fault_ipa(__u64 far_el2, __u64 *out_ipa);
void rurihv_el2_on_host_s2_fault(__u64 ipa);

typedef int (*pkvm_perm_fault_cb_t)(struct user_pt_regs *regs, __u64 esr, __u64 ipa);
typedef bool (*pkvm_default_trap_cb_t)(struct user_pt_regs *regs);

#define HFGWTR_EL2_TTBR0_EL1_BIT (1ULL << 36)

struct rurihv_el2_runtime {
    const void *ops_table;
    bool initialized;
    __s64 physvirt_offset;
    __u64 kimage_voffset;
    __s64 memstart_addr;
    __u64 page_offset;
    __u64 init_task_kva;
    __u64 kimage_start_kva;
    __u64 kimage_end_kva;
    struct rurihv_shared_cfg *cfg_hyp;
    __u8 *ring_hyp;
    __u64 ring_bytes;
    __u32 ring_slots;
    __u8 *aux_hyp;
    __u8 *s2_pool_hyp;
    __u64 s2_pool_pa;
    __u32 s2_pool_pages;
    __u32 s2_pool_used;
};

static struct rurihv_el2_runtime g_rt;

#undef memcpy
#undef memset
#undef memcmp
#undef memmove

__attribute__((weak)) void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; ++i)
        d[i] = s[i];
    return dst;
}

__attribute__((weak)) void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    unsigned char v = (unsigned char)c;
    for (size_t i = 0; i < n; ++i)
        d[i] = v;
    return dst;
}

__attribute__((weak)) int memcmp(const void *s1, const void *s2, size_t n)
{
    const unsigned char *a = (const unsigned char *)s1;
    const unsigned char *b = (const unsigned char *)s2;
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return (int)a[i] - (int)b[i];
    }
    return 0;
}

__attribute__((weak)) void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0)
        return dst;
    if (d < s) {
        for (size_t i = 0; i < n; ++i)
            d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; --i)
            d[i - 1] = s[i - 1];
    }
    return dst;
}

static inline const void *ops_slot_fn(unsigned int byte_off)
{
    const unsigned char *base = (const unsigned char *)g_rt.ops_table;
    if (!base)
        return NULL;
    return *(const void *const *)(base + byte_off);
}

static inline void *pa_to_hyp_va(__u64 pa)
{
    return (void *)(uintptr_t)((__s64)pa - g_rt.physvirt_offset);
}

static __u32 call_ops_smp_id(void)
{
    typedef int (*fn_t)(void);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_HYP_SMP_PROCESSOR_ID);
    int id = fn ? fn() : 0;
    return id >= 0 ? (__u32)id : 0U;
}

static void *call_ops_hyp_alloc(size_t bytes)
{
    typedef void *(*fn_t)(size_t);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_HYP_ALLOC);
    return fn ? fn(bytes) : NULL;
}

static void call_ops_hyp_free(void *addr)
{
    typedef void (*fn_t)(void *);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_HYP_FREE);
    if (fn && addr)
        fn(addr);
}

static void *call_ops_fixmap_map(__u64 phys)
{
    typedef void *(*fn_t)(__u64);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_FIXMAP_MAP);
    return fn ? fn(phys) : NULL;
}

static void call_ops_fixmap_unmap(void)
{
    typedef void (*fn_t)(void);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_FIXMAP_UNMAP);
    if (fn)
        fn();
}

static void call_ops_flush_dcache(void *addr, size_t size)
{
    typedef void (*fn_t)(void *, size_t);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_FLUSH_DCACHE_TO_POC);
    if (fn)
        fn(addr, size);
}

#ifdef MODULE
static void call_ops_update_hfgwtr(__u64 set_mask, __u64 clear_mask)
{
    typedef void (*fn_t)(__u64, __u64);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_UPDATE_HFGWTR_EL2);
    if (fn)
        fn(set_mask, clear_mask);
}
#endif

static int call_ops_pin_shared(void *from, size_t bytes)
{
    typedef int (*pin_fn_t)(void *, void *);
    typedef int (*share_fn_t)(__u64);
    pin_fn_t pin_fn = (pin_fn_t)ops_slot_fn(RURIHV_OPS_OFF_PIN_SHARED_MEM);
    int rc;

    if (!pin_fn || !from || bytes == 0)
        return -38;

    rc = pin_fn(from, (unsigned char *)from + bytes);
    if (rc == -1) {
        share_fn_t share_fn = (share_fn_t)ops_slot_fn(RURIHV_OPS_OFF_HOST_SHARE_HYP);
        if (share_fn) {
            __u64 base_pa = (__u64)((__s64)(uintptr_t)from + g_rt.physvirt_offset);
            __u64 base_pfn = base_pa >> 12;
            size_t nr_pages = (bytes + 4095U) >> 12;
            size_t i;
            for (i = 0; i < nr_pages; ++i) {
                int s_rc = share_fn(base_pfn + (__u64)i);
                if (s_rc != 0)
                    return s_rc;
            }
            rc = pin_fn(from, (unsigned char *)from + bytes);
        }
    }
    return rc;
}

static void call_ops_unpin_shared(void *from, size_t bytes)
{
    typedef void (*fn_t)(void *, void *);
    fn_t fn = (fn_t)ops_slot_fn(RURIHV_OPS_OFF_UNPIN_SHARED_MEM);
    if (fn && from && bytes > 0)
        fn(from, (unsigned char *)from + bytes);
}

static bool core_read_phys(__u64 pa, __u8 *dst, size_t len)
{
    size_t done = 0;

    while (done < len) {
        __u64 cur_pa = pa + (__u64)done;
        size_t page_rem = (size_t)(0x1000ULL - (cur_pa & 0xFFFULL));
        size_t step = (len - done) < page_rem ? (len - done) : page_rem;
        __u8 *mapped = (__u8 *)call_ops_fixmap_map(cur_pa & ~0xFFFULL);
        if (!mapped)
            return false;
        for (size_t i = 0; i < step; ++i)
            dst[done + i] = mapped[(cur_pa & 0xFFFULL) + i];
        call_ops_fixmap_unmap();
        done += step;
    }
    return true;
}

static bool core_write_phys(__u64 pa, const __u8 *src, size_t len)
{
    size_t done = 0;

    while (done < len) {
        __u64 cur_pa = pa + (__u64)done;
        size_t page_rem = (size_t)(0x1000ULL - (cur_pa & 0xFFFULL));
        size_t step = (len - done) < page_rem ? (len - done) : page_rem;
        __u8 *mapped = (__u8 *)call_ops_fixmap_map(cur_pa & ~0xFFFULL);
        if (!mapped)
            return false;
        for (size_t i = 0; i < step; ++i)
            mapped[(cur_pa & 0xFFFULL) + i] = src[done + i];
        call_ops_flush_dcache(mapped + (cur_pa & 0xFFFULL), step);
        call_ops_fixmap_unmap();
        done += step;
    }
    return true;
}

static bool core_kva_to_pa(__u64 kva, __u64 *out_pa)
{
    __u64 kimg_start;
    __u64 kimg_end;

    if (!out_pa)
        return false;

    if ((kva >> 55) & 1ULL)
        kva |= (0xFFULL << 56);

    kimg_start = g_rt.kimage_start_kva != 0ULL ? g_rt.kimage_start_kva : RURIHV_KIMAGE_BASE;
    kimg_end = g_rt.kimage_end_kva != 0ULL ? g_rt.kimage_end_kva : (RURIHV_KIMAGE_BASE + RURIHV_KIMAGE_SIZE);

    if (kva >= kimg_start && kva < kimg_end) {
        if (g_rt.kimage_voffset == 0)
            return false;
        *out_pa = kva - g_rt.kimage_voffset;
        return true;
    }
    if (g_rt.page_offset != 0 && kva >= g_rt.page_offset && kva < 0xffffffc000000000ULL) {
        *out_pa = (__u64)((__s64)(kva - g_rt.page_offset) + g_rt.memstart_addr);
        return true;
    }
    return false;
}

static bool core_read_kva(__u64 kva, __u8 *dst, size_t len)
{
    size_t done = 0;
    while (done < len) {
        __u64 cur_kva = kva + (__u64)done;
        __u64 pa = 0;
        size_t page_rem = (size_t)(0x1000ULL - (cur_kva & 0xFFFULL));
        size_t step = (len - done) < page_rem ? (len - done) : page_rem;
        if (!core_kva_to_pa(cur_kva, &pa))
            return false;
        if (!core_read_phys(pa, dst + done, step))
            return false;
        done += step;
    }
    return true;
}

static bool core_alloc_s2_pages(__u32 count, __u64 **out_va, __u64 *out_pa)
{
    size_t bytes = (size_t)count * 4096U;
    __u64 *va;
    if (!out_va || !out_pa || count == 0U)
        return false;

    if (g_rt.s2_pool_hyp && g_rt.s2_pool_pages > 0U) {
        __u32 align = count > 1U ? count : 1U;
        __u32 idx = (g_rt.s2_pool_used + (align - 1U)) & ~(align - 1U);
        if (idx + count <= g_rt.s2_pool_pages) {
            __u64 pa = g_rt.s2_pool_pa + (__u64)idx * 4096ULL;
            va = (__u64 *)(void *)(g_rt.s2_pool_hyp + (size_t)idx * 4096U);
            g_rt.s2_pool_used = idx + count;
            if (g_rt.cfg_hyp)
                g_rt.cfg_hyp->s2_pool_used_out = g_rt.s2_pool_used;
            memset(va, 0, bytes);
            *out_va = va;
            *out_pa = pa;
            return true;
        }
        return false;
    }

    va = (__u64 *)call_ops_hyp_alloc(bytes);
    if (!va)
        return false;
    memset(va, 0, bytes);
    *out_va = va;
    *out_pa = (__u64)((__s64)(uintptr_t)va + g_rt.physvirt_offset);
    return true;
}

#if defined(__aarch64__)
static inline __u64 read_esr_el2(void)
{
    __u64 val;
    __asm__ volatile("mrs %0, esr_el2" : "=r"(val));
    return val;
}

static inline __u64 read_far_el2(void)
{
    __u64 val;
    __asm__ volatile("mrs %0, far_el2" : "=r"(val));
    return val;
}

static inline __u64 read_sp_el1(void)
{
    __u64 val;
    __asm__ volatile("mrs %0, sp_el1" : "=r"(val));
    return val;
}

static inline __u64 read_vttbr_el2(void)
{
    __u64 val;
    __asm__ volatile("mrs %0, vttbr_el2" : "=r"(val));
    return val;
}

static inline __u64 read_vtcr_el2(void)
{
    __u64 val;
    __asm__ volatile("mrs %0, vtcr_el2" : "=r"(val));
    return val;
}

static inline __u64 read_cntpct_el0(void)
{
    __u64 val;
    __asm__ volatile("isb\nmrs %0, cntpct_el0" : "=r"(val));
    return val;
}

static inline void wake_parked_cores(void)
{
    __asm__ volatile("dsb ish\nsev" ::: "memory");
}

static inline void flush_icache_all_is(void)
{
    __asm__ volatile("ic ialluis\ndsb ish\nisb" ::: "memory");
}

static inline void sync_host_regs_from_hw(struct user_pt_regs *regs)
{
    __u64 elr;
    __u64 spsr;
    __u64 sp0;
    __asm__ volatile(
        "mrs %0, elr_el2\n"
        "mrs %1, spsr_el2\n"
        "mrs %2, sp_el0"
        : "=r"(elr), "=r"(spsr), "=r"(sp0));
    regs->pc = elr;
    regs->pstate = spsr;
    regs->sp = sp0;
}

static inline void sync_host_regs_to_hw(const struct user_pt_regs *regs)
{
    __asm__ volatile(
        "msr elr_el2, %0\n"
        "msr spsr_el2, %1\n"
        "msr sp_el0, %2\n"
        "isb"
        :: "r"(regs->pc), "r"(regs->pstate), "r"(regs->sp)
        : "memory");
}

static void reflect_sync_exception_to_el1(struct user_pt_regs *regs, __u64 esr)
{
    bool from_el1 = ((regs->pstate & 0x10ULL) == 0ULL) &&
                    (((regs->pstate & 0xFULL) == 0x4ULL) ||
                     ((regs->pstate & 0xFULL) == 0x5ULL));
    __u32 ec = (__u32)((esr >> 26) & 0x3FULL);
    __u32 el1_ec = ec;
    __u64 esr_el1;
    __u64 vec_off;
    __u64 hcr_el2;
    __u64 vbar_el1;
    __u64 sctlr_el1;
    __u64 pfr1_el1;
    __u64 new_pstate;
    bool need_far;

    if (from_el1 &&
        (ec == 0x20U || ec == 0x24U || ec == 0x30U || ec == 0x32U || ec == 0x34U))
        el1_ec = ec | 1U;

    esr_el1 = (esr & ~(0x3FULL << 26)) | ((__u64)el1_ec << 26);
    need_far = (el1_ec == 0x20U || el1_ec == 0x21U || el1_ec == 0x22U ||
                el1_ec == 0x24U || el1_ec == 0x25U || el1_ec == 0x34U || el1_ec == 0x35U);

    __asm__ volatile("mrs %0, hcr_el2" : "=r"(hcr_el2));
    if ((hcr_el2 & (1ULL << 34)) != 0ULL) {
        __asm__ volatile("msr s3_5_c4_c0_1, %0" :: "r"(regs->pc));
        __asm__ volatile("msr s3_5_c4_c0_0, %0" :: "r"(regs->pstate));
        __asm__ volatile("msr s3_5_c5_c2_0, %0" :: "r"(esr_el1));
        if (need_far) {
            __u64 far_val = read_far_el2();
            __asm__ volatile("msr s3_5_c6_c0_0, %0" :: "r"(far_val));
        }
        __asm__ volatile("mrs %0, s3_5_c12_c0_0" : "=r"(vbar_el1));
        __asm__ volatile("mrs %0, s3_5_c1_c0_0" : "=r"(sctlr_el1));
    } else {
        __asm__ volatile("msr elr_el1, %0" :: "r"(regs->pc));
        __asm__ volatile("msr spsr_el1, %0" :: "r"(regs->pstate));
        __asm__ volatile("msr esr_el1, %0" :: "r"(esr_el1));
        if (need_far) {
            __u64 far_val = read_far_el2();
            __asm__ volatile("msr far_el1, %0" :: "r"(far_val));
        }
        __asm__ volatile("mrs %0, vbar_el1" : "=r"(vbar_el1));
        __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr_el1));
    }
    __asm__ volatile("mrs %0, id_aa64pfr1_el1" : "=r"(pfr1_el1));

    if (from_el1)
        vec_off = ((regs->pstate & 0x1ULL) != 0ULL) ? 0x200ULL : 0x000ULL;
    else
        vec_off = ((regs->pstate & 0x10ULL) == 0ULL) ? 0x400ULL : 0x600ULL;

    new_pstate = (regs->pstate & (0xF0000000ULL | (1ULL << 24) | (1ULL << 22))) | 0x3C5ULL;
    if ((sctlr_el1 & (1ULL << 23)) == 0ULL)
        new_pstate |= (1ULL << 22);
    if ((sctlr_el1 & (1ULL << 44)) != 0ULL)
        new_pstate |= (1ULL << 12);
    if (((pfr1_el1 >> 8) & 0xFULL) >= 2ULL)
        new_pstate |= (1ULL << 25);

    regs->pc = vbar_el1 + vec_off;
    regs->pstate = new_pstate;
    __asm__ volatile("isb" ::: "memory");
}
#else
static inline __u64 read_esr_el2(void) { return 0; }
static inline __u64 read_far_el2(void) { return 0; }
static inline __u64 read_sp_el1(void) { return 0; }
static inline __u64 read_vttbr_el2(void) { return 0; }
static inline __u64 read_vtcr_el2(void) { return 0; }
static inline __u64 read_cntpct_el0(void) { return 0; }
static inline void wake_parked_cores(void) {}
static inline void flush_icache_all_is(void) {}
static inline void sync_host_regs_from_hw(struct user_pt_regs *regs) { (void)regs; }
static inline void sync_host_regs_to_hw(const struct user_pt_regs *regs) { (void)regs; }
static inline void reflect_sync_exception_to_el1(struct user_pt_regs *regs, __u64 esr)
{
    (void)regs;
    (void)esr;
}
#endif

static inline __u64 current_el0_thread_id(void)
{
    __u64 sp = read_sp_el1();
    return (sp != 0ULL) ? ((sp - 1ULL) & ~0x3FFFULL) : 1ULL;
}

#if !defined(MODULE) && defined(__aarch64__)
extern void rurihv_read_hyp_entry_t0(__u64 *out_pct, __u64 *out_cyc);
extern void rurihv_arm_hyp_exit_t0(__u64 pct0, __u64 cyc0);
extern void rurihv_reset_hyp_cntvoff_state(void);
extern void rurihv_set_cpu_pmu_armed(bool armed);
extern void rurihv_bind_target_cntvoff_ptr(__u64 *ptr);
extern __u64 rurihv_hyp_mod_alloc_va(__u64 nr_pages);
extern int rurihv_hyp_mod_map_page(__u64 pfn, __u64 hyp_va, __u32 prot_kind);
extern int rurihv_hyp_mod_unmap_page(__u64 pfn, __u64 hyp_va);
#else
static inline void rurihv_read_hyp_entry_t0(__u64 *out_pct, __u64 *out_cyc)
{
    if (out_pct)
        *out_pct = read_cntpct_el0();
    if (out_cyc)
        *out_cyc = 0ULL;
}
static inline void rurihv_arm_hyp_exit_t0(__u64 pct0, __u64 cyc0)
{
    (void)pct0;
    (void)cyc0;
}
static inline void rurihv_reset_hyp_cntvoff_state(void) {}
static inline void rurihv_set_cpu_pmu_armed(bool armed) { (void)armed; }
static inline void rurihv_bind_target_cntvoff_ptr(__u64 *ptr) { (void)ptr; }
static inline __u64 rurihv_hyp_mod_alloc_va(__u64 nr_pages)
{
#if defined(MODULE) && defined(__KERNEL__)
    const struct pkvm_module_ops *ops = (const struct pkvm_module_ops *)g_rt.ops_table;
    if (ops && ops->alloc_module_va)
        return (__u64)(uintptr_t)ops->alloc_module_va(nr_pages);
#else
    (void)nr_pages;
#endif
    return 0ULL;
}
static inline int rurihv_hyp_mod_map_page(__u64 pfn, __u64 hyp_va, __u32 prot_kind)
{
#if defined(MODULE) && defined(__KERNEL__)
    const struct pkvm_module_ops *ops = (const struct pkvm_module_ops *)g_rt.ops_table;
    enum kvm_pgtable_prot prot = (prot_kind == 0U)
        ? PAGE_HYP_EXEC
        : ((prot_kind == 1U) ? PAGE_HYP_RO : PAGE_HYP);
    if (ops && ops->map_module_pages)
        return ops->map_module_pages(pfn, (void *)(uintptr_t)hyp_va, 1ULL, prot, false);
#else
    (void)pfn;
    (void)hyp_va;
    (void)prot_kind;
#endif
    return -38;
}
static inline int rurihv_hyp_mod_unmap_page(__u64 pfn, __u64 hyp_va)
{
#if defined(MODULE) && defined(__KERNEL__)
    const struct pkvm_module_ops *ops = (const struct pkvm_module_ops *)g_rt.ops_table;
    if (ops && ops->unmap_module_pages) {
        int ret = ops->unmap_module_pages(pfn, (void *)(uintptr_t)hyp_va, 1ULL);
        if (!ret && ops->hyp_donate_host)
            ret = ops->hyp_donate_host(pfn, 1ULL);
        return ret;
    }
#else
    (void)pfn;
    (void)hyp_va;
#endif
    return -38;
}
#endif

struct rurihv_trap_stamp {
    __u64 pct;
    __u64 cyc;
};

static struct rurihv_trap_stamp g_cur_trap_in[16];

struct rurihv_el2_mod_slot {
    bool active;
    __u32 mod_id;
    __u64 alloc_hyp_va;
    __u32 alloc_va_pages;
    __u64 hyp_va;
    __u32 nr_pages;
    __u32 exec_pages;
    __u64 init_hyp_va;
    __u64 exit_hyp_va;
    rurihv_el2_trap_hook_t trap_hook;
    rurihv_el2_s2_perm_hook_t s2_perm_hook;
    rurihv_el2_resolve_ipa_hook_t resolve_ipa_hook;
    rurihv_el2_host_s2_sync_hook_t host_s2_sync_hook;
    rurihv_el2_ctx_switch_hook_t ctx_switch_hook;
    rurihv_el2_cpu_sync_hook_t cpu_sync_hook;
    rurihv_el2_call_hook_t call_hook;
    struct rurihv_el2_mod_api api;
};

static struct rurihv_el2_mod_slot g_el2_mods[RURIHV_MAX_EL2_MODS];
static __u32 g_active_trap_hook_mask;
static __u32 g_active_s2_perm_mask;
static __u32 g_active_ctx_hook_mask;
static __u32 g_next_el2_mod_id = 1U;

static int find_el2_mod_slot_by_id(__u32 mod_id)
{
    if (mod_id == 0U)
        return -1;
    for (__u32 i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        if (g_el2_mods[i].active && g_el2_mods[i].mod_id == mod_id)
            return (int)i;
    }
    return -1;
}

static __u32 slot_hook_flags(const struct rurihv_el2_mod_slot *slot)
{
    __u32 flags = 0U;
    if (!slot || !slot->active)
        return 0U;
    if (slot->trap_hook)
        flags |= RURIHV_MOD_HOOK_TRAP;
    if (slot->s2_perm_hook || slot->resolve_ipa_hook || slot->host_s2_sync_hook)
        flags |= RURIHV_MOD_HOOK_S2_PERM;
    if (slot->ctx_switch_hook || slot->cpu_sync_hook)
        flags |= RURIHV_MOD_HOOK_CTX_SW;
    if (slot->call_hook)
        flags |= RURIHV_MOD_HOOK_CALL;
    return flags;
}

static bool is_valid_mod_bti_target(const struct rurihv_el2_mod_slot *slot, __u64 fn_va)
{
    __u64 exec_end;
    __u32 insn;

    if (!slot || (fn_va & 3ULL) != 0ULL)
        return false;
    exec_end = slot->hyp_va + (__u64)slot->exec_pages * 4096ULL;
    if (fn_va < slot->hyp_va || fn_va + 4ULL > exec_end)
        return false;
#if defined(__aarch64__)
    insn = *(const __u32 *)(uintptr_t)fn_va;
    return (insn == 0xd503245fU || insn == 0xd50324dfU ||
            insn == 0xd503233fU || insn == 0xd503237fU ||
            insn == 0xd503231fU || insn == 0xd503239fU ||
            insn == 0xd50323bfU);
#else
    (void)insn;
    return true;
#endif
}

static int api_register_trap_hook(__u32 mod_id, rurihv_el2_trap_hook_t fn)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0 || !fn || !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)fn))
        return -22;
    g_el2_mods[idx].trap_hook = fn;
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_active_trap_hook_mask |= (1U << (__u32)idx);
    return 0;
}

static void api_unregister_trap_hook(__u32 mod_id)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0)
        return;
    g_active_trap_hook_mask &= ~(1U << (__u32)idx);
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_el2_mods[idx].trap_hook = NULL;
}

static int api_register_s2_perm_hook(__u32 mod_id,
                                     rurihv_el2_s2_perm_hook_t perm_fn,
                                     rurihv_el2_resolve_ipa_hook_t resolve_ipa_fn,
                                     rurihv_el2_host_s2_sync_hook_t host_sync_fn)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0 || !perm_fn)
        return -22;
    if (!is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)perm_fn))
        return -22;
    if (resolve_ipa_fn &&
        !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)resolve_ipa_fn))
        return -22;
    if (host_sync_fn &&
        !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)host_sync_fn))
        return -22;

    g_el2_mods[idx].s2_perm_hook = perm_fn;
    g_el2_mods[idx].resolve_ipa_hook = resolve_ipa_fn;
    g_el2_mods[idx].host_s2_sync_hook = host_sync_fn;
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_active_s2_perm_mask |= (1U << (__u32)idx);
    return 0;
}

static void api_unregister_s2_perm_hook(__u32 mod_id)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0)
        return;
    g_active_s2_perm_mask &= ~(1U << (__u32)idx);
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_el2_mods[idx].s2_perm_hook = NULL;
    g_el2_mods[idx].resolve_ipa_hook = NULL;
    g_el2_mods[idx].host_s2_sync_hook = NULL;
}

static int api_register_ctx_switch_hook(__u32 mod_id,
                                        rurihv_el2_ctx_switch_hook_t ctx_fn,
                                        rurihv_el2_cpu_sync_hook_t sync_fn)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0 || (!ctx_fn && !sync_fn))
        return -22;
    if (ctx_fn && !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)ctx_fn))
        return -22;
    if (sync_fn && !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)sync_fn))
        return -22;
    g_el2_mods[idx].ctx_switch_hook = ctx_fn;
    g_el2_mods[idx].cpu_sync_hook = sync_fn;
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_active_ctx_hook_mask |= (1U << (__u32)idx);
    return 0;
}

static void api_unregister_ctx_switch_hook(__u32 mod_id)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0)
        return;
    g_active_ctx_hook_mask &= ~(1U << (__u32)idx);
#if defined(__aarch64__)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
    g_el2_mods[idx].ctx_switch_hook = NULL;
    g_el2_mods[idx].cpu_sync_hook = NULL;
}

static int api_register_call_hook(__u32 mod_id, rurihv_el2_call_hook_t fn)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0 || !fn || !is_valid_mod_bti_target(&g_el2_mods[idx], (__u64)(uintptr_t)fn))
        return -22;
    g_el2_mods[idx].call_hook = fn;
    return 0;
}

static void api_unregister_call_hook(__u32 mod_id)
{
    int idx = find_el2_mod_slot_by_id(mod_id);
    if (idx < 0)
        return;
    g_el2_mods[idx].call_hook = NULL;
}

static void api_get_core_env(struct rurihv_el2_core_env *out_env)
{
    if (!out_env)
        return;
    memset(out_env, 0, sizeof(*out_env));
    out_env->init_task_kva = g_rt.init_task_kva;
    out_env->kimage_start_kva = g_rt.kimage_start_kva;
    out_env->kimage_end_kva = g_rt.kimage_end_kva;
    out_env->ring_slots = g_rt.ring_slots;
    out_env->ring_hyp_base = g_rt.ring_hyp;
    if (g_rt.cfg_hyp) {
        out_env->vmid0_pgd_pa = g_rt.cfg_hyp->vmid0_pgd_pa;
        out_env->s2_ia_bits = g_rt.cfg_hyp->s2_ia_bits;
        out_env->s2_start_level = g_rt.cfg_hyp->s2_start_level;
        out_env->s2_xom_supported = g_rt.cfg_hyp->s2_xom_supported;
        memcpy(out_env->session_key, g_rt.cfg_hyp->session_key, 32);
    }
}

static bool api_kva_to_pa(__u64 kva, __u64 *out_pa)
{
    return core_kva_to_pa(kva, out_pa);
}

static bool api_read_phys(__u64 pa, void *dst, __u64 len)
{
    if (!dst && len != 0ULL)
        return false;
    return core_read_phys(pa, (__u8 *)dst, (size_t)len);
}

static bool api_write_phys(__u64 pa, const void *src, __u64 len)
{
    if (!src && len != 0ULL)
        return false;
    return core_write_phys(pa, (const __u8 *)src, (size_t)len);
}

static bool api_read_kva(__u64 kva, void *dst, __u64 len)
{
    if (!dst && len != 0ULL)
        return false;
    return core_read_kva(kva, (__u8 *)dst, (size_t)len);
}

static void *api_pa_to_hyp_va(__u64 pa)
{
    return pa_to_hyp_va(pa);
}

static bool api_alloc_s2_pages(__u32 count, __u64 **out_hyp_va, __u64 *out_pa)
{
    return core_alloc_s2_pages(count, out_hyp_va, out_pa);
}

static void api_reset_s2_pool(void)
{
    g_rt.s2_pool_used = 0U;
    if (g_rt.cfg_hyp)
        g_rt.cfg_hyp->s2_pool_used_out = 0U;
}

static void api_reflect_sync_to_el1(struct user_pt_regs *regs, __u64 esr_el2)
{
    if (regs)
        reflect_sync_exception_to_el1(regs, esr_el2);
}

static void api_update_context_watch(__u64 target_pgd_pa, __u32 cold_uid, bool active)
{
    if (!g_rt.cfg_hyp)
        return;
    g_rt.cfg_hyp->watch_pgd_pa = target_pgd_pa;
    g_rt.cfg_hyp->watch_cold_uid = cold_uid;
    g_rt.cfg_hyp->watch_active = active ? 1U : 0U;
    g_rt.cfg_hyp->watch_sync_seq++;
}

static void api_request_cpu_sync_ipi(bool enable)
{
    if (!g_rt.cfg_hyp)
        return;
    g_rt.cfg_hyp->ipi_sync_req = enable ? 2U : 1U;
}

static bool api_is_uid_in_scope(__u32 uid)
{
    __u32 cnt, i;
    if (!g_rt.cfg_hyp)
        return true;
    cnt = g_rt.cfg_hyp->scope_uid_count;
    if (cnt == 0U)
        return true;
    if (cnt > RURIHV_MAX_SCOPE_UIDS)
        cnt = RURIHV_MAX_SCOPE_UIDS;
    for (i = 0U; i < cnt; ++i) {
        if (g_rt.cfg_hyp->scope_uids[i] == uid)
            return true;
    }
    return false;
}

static __u32 api_smp_processor_id(void)
{
    return call_ops_smp_id();
}

static __u64 api_current_el0_thread_id(void)
{
    return current_el0_thread_id();
}

static void api_notify_parked_thread(__u64 tid)
{
    if (g_rt.cfg_hyp)
        g_rt.cfg_hyp->parked_thread_id = tid;
}

static void api_wake_parked_cores(void)
{
    wake_parked_cores();
}

static void api_flush_icache_all_is(void)
{
    flush_icache_all_is();
}

static __u64 *g_bound_cntvoff_ptr;

static void api_bind_target_cntvoff_ptr(__u64 *cntvoff_ptr)
{
    g_bound_cntvoff_ptr = cntvoff_ptr;
    rurihv_bind_target_cntvoff_ptr(cntvoff_ptr);
}

static void api_set_cpu_pmu_armed(bool armed)
{
    rurihv_set_cpu_pmu_armed(armed);
}

static void api_get_trap_entry_stamp(__u64 *out_pct, __u64 *out_cyc)
{
    __u32 cpu = call_ops_smp_id();
    if (cpu < 16U && g_cur_trap_in[cpu].pct != 0ULL) {
        if (out_pct)
            *out_pct = g_cur_trap_in[cpu].pct;
        if (out_cyc)
            *out_cyc = g_cur_trap_in[cpu].cyc;
        return;
    }
    rurihv_read_hyp_entry_t0(out_pct, out_cyc);
    if (out_pct && *out_pct == 0ULL)
        *out_pct = read_cntpct_el0();
}

static void api_commit_trap_exit_stamp(__u64 pct0, __u64 cyc0)
{
    if (pct0 != 0ULL)
        rurihv_arm_hyp_exit_t0(pct0, cyc0);
}

static void api_reset_cntvoff_tracker(void)
{
    rurihv_reset_hyp_cntvoff_state();
}

static void init_el2_mod_api(struct rurihv_el2_mod_api *api, __u32 mod_id)
{
    api->abi_version = RURIHV_EL2_MOD_ABI_VERSION;
    api->mod_id = mod_id;
    api->pkvm_ops = (const struct pkvm_module_ops *)g_rt.ops_table;
    api->register_trap_hook = api_register_trap_hook;
    api->unregister_trap_hook = api_unregister_trap_hook;
    api->register_s2_perm_hook = api_register_s2_perm_hook;
    api->unregister_s2_perm_hook = api_unregister_s2_perm_hook;
    api->register_ctx_switch_hook = api_register_ctx_switch_hook;
    api->unregister_ctx_switch_hook = api_unregister_ctx_switch_hook;
    api->register_call_hook = api_register_call_hook;
    api->unregister_call_hook = api_unregister_call_hook;
    api->get_core_env = api_get_core_env;
    api->kva_to_pa = api_kva_to_pa;
    api->read_phys = api_read_phys;
    api->write_phys = api_write_phys;
    api->read_kva = api_read_kva;
    api->pa_to_hyp_va = api_pa_to_hyp_va;
    api->alloc_s2_pages = api_alloc_s2_pages;
    api->reset_s2_pool = api_reset_s2_pool;
    api->reflect_sync_to_el1 = api_reflect_sync_to_el1;
    api->update_context_watch = api_update_context_watch;
    api->request_cpu_sync_ipi = api_request_cpu_sync_ipi;
    api->is_uid_in_scope = api_is_uid_in_scope;
    api->smp_processor_id = api_smp_processor_id;
    api->current_el0_thread_id = api_current_el0_thread_id;
    api->notify_parked_thread = api_notify_parked_thread;
    api->wake_parked_cores = api_wake_parked_cores;
    api->flush_icache_all_is = api_flush_icache_all_is;
    api->bind_target_cntvoff_ptr = api_bind_target_cntvoff_ptr;
    api->set_cpu_pmu_armed = api_set_cpu_pmu_armed;
    api->get_trap_entry_stamp = api_get_trap_entry_stamp;
    api->commit_trap_exit_stamp = api_commit_trap_exit_stamp;
    api->reset_cntvoff_tracker = api_reset_cntvoff_tracker;
}

/*
 * KCFI-exempt inline-assembly indirect callers into dynamically loaded NS-EL2 `.ko` pages.
 */
static int call_mod_init_nokcfi(__u64 fn_va,
                                const void *ops,
                                const struct rurihv_el2_mod_api *api)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)(uintptr_t)ops;
    register __u64 x1 __asm__("x1") = (__u64)(uintptr_t)api;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %2"
        : "+r"(x0), "+r"(x1), "+r"(x8)
        :
        : "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
    return (int)(__s32)x0;
#else
    typedef int (*init_fn_t)(const void *, const struct rurihv_el2_mod_api *);
    return ((init_fn_t)(uintptr_t)fn_va)(ops, api);
#endif
}

static void call_mod_exit_nokcfi(__u64 fn_va)
{
#if defined(__aarch64__)
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %0"
        : "+r"(x8)
        :
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
#else
    typedef void (*exit_fn_t)(void);
    ((exit_fn_t)(uintptr_t)fn_va)();
#endif
}

static bool call_mod_trap_hook_nokcfi(__u64 fn_va,
                                      struct user_pt_regs *regs,
                                      __u64 esr,
                                      __u64 far_val)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)(uintptr_t)regs;
    register __u64 x1 __asm__("x1") = esr;
    register __u64 x2 __asm__("x2") = far_val;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %3"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x8)
        :
        : "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
    return (x0 & 0xFFULL) != 0ULL;
#else
    return ((rurihv_el2_trap_hook_t)(uintptr_t)fn_va)(regs, esr, far_val);
#endif
}

static int call_mod_s2_perm_nokcfi(__u64 fn_va,
                                   struct user_pt_regs *regs,
                                   __u64 esr,
                                   __u64 ipa)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)(uintptr_t)regs;
    register __u64 x1 __asm__("x1") = esr;
    register __u64 x2 __asm__("x2") = ipa;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %3"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x8)
        :
        : "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
    return (int)(__s32)x0;
#else
    return ((rurihv_el2_s2_perm_hook_t)(uintptr_t)fn_va)(regs, esr, ipa);
#endif
}

static bool call_mod_resolve_ipa_nokcfi(__u64 fn_va, __u64 far_el2, __u64 *out_ipa)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = far_el2;
    register __u64 x1 __asm__("x1") = (__u64)(uintptr_t)out_ipa;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %2"
        : "+r"(x0), "+r"(x1), "+r"(x8)
        :
        : "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
    return (x0 & 0xFFULL) != 0ULL;
#else
    return ((rurihv_el2_resolve_ipa_hook_t)(uintptr_t)fn_va)(far_el2, out_ipa);
#endif
}

static void call_mod_host_s2_sync_nokcfi(__u64 fn_va, __u64 ipa)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = ipa;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %1"
        : "+r"(x0), "+r"(x8)
        :
        : "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
#else
    ((rurihv_el2_host_s2_sync_hook_t)(uintptr_t)fn_va)(ipa);
#endif
}

static void call_mod_ctx_switch_nokcfi(__u64 fn_va,
                                       __u32 cpu,
                                       __u64 next_pgd,
                                       __u64 next_tid,
                                       __u32 next_uid,
                                       __u32 next_tgid,
                                       __u64 *out_bound)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)cpu;
    register __u64 x1 __asm__("x1") = next_pgd;
    register __u64 x2 __asm__("x2") = next_tid;
    register __u64 x3 __asm__("x3") = (__u64)next_uid;
    register __u64 x4 __asm__("x4") = (__u64)next_tgid;
    register __u64 x5 __asm__("x5") = (__u64)(uintptr_t)out_bound;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %6"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x8)
        :
        : "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
#else
    ((rurihv_el2_ctx_switch_hook_t)(uintptr_t)fn_va)(
        cpu, next_pgd, next_tid, next_uid, next_tgid, out_bound);
#endif
}

static void call_mod_cpu_sync_nokcfi(__u64 fn_va,
                                     __u32 cpu,
                                     __u64 cur_tid,
                                     bool enable,
                                     __u32 target_hint)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)cpu;
    register __u64 x1 __asm__("x1") = cur_tid;
    register __u64 x2 __asm__("x2") = enable ? 1ULL : 0ULL;
    register __u64 x3 __asm__("x3") = (__u64)target_hint;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %4"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x8)
        :
        : "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
#else
    ((rurihv_el2_cpu_sync_hook_t)(uintptr_t)fn_va)(cpu, cur_tid, enable, target_hint);
#endif
}

static __s64 call_mod_call_hook_nokcfi(__u64 fn_va,
                                       __u32 cmd,
                                       const __u64 args[4],
                                       __u64 out_res[2],
                                       __u8 *aux_buf,
                                       __u32 aux_len)
{
#if defined(__aarch64__)
    register __u64 x0 __asm__("x0") = (__u64)cmd;
    register __u64 x1 __asm__("x1") = (__u64)(uintptr_t)args;
    register __u64 x2 __asm__("x2") = (__u64)(uintptr_t)out_res;
    register __u64 x3 __asm__("x3") = (__u64)(uintptr_t)aux_buf;
    register __u64 x4 __asm__("x4") = (__u64)aux_len;
    register __u64 x8 __asm__("x8") = fn_va;
    __asm__ volatile(
        "blr %5"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x8)
        :
        : "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x30", "cc", "memory");
    return (__s64)x0;
#else
    return ((rurihv_el2_call_hook_t)(uintptr_t)fn_va)(cmd, args, out_res, aux_buf, aux_len);
#endif
}

static inline void capture_cpu_trap_stamp(__u32 cpu)
{
    if (cpu < 16U) {
        __u64 pct = 0ULL;
        __u64 cyc = 0ULL;
        rurihv_read_hyp_entry_t0(&pct, &cyc);
        if (pct == 0ULL)
            pct = read_cntpct_el0();
        g_cur_trap_in[cpu].pct = pct;
        g_cur_trap_in[cpu].cyc = cyc;
    }
}

static inline void clear_cpu_trap_stamp(__u32 cpu)
{
    if (cpu < 16U) {
        g_cur_trap_in[cpu].pct = 0ULL;
        g_cur_trap_in[cpu].cyc = 0ULL;
    }
}

int rurihv_el2_perm_fault_handler(struct user_pt_regs *regs, __u64 esr, __u64 ipa)
{
    __u32 mask = g_active_s2_perm_mask;
    __u32 cpu;

    if (!g_rt.initialized || mask == 0U)
        return -1;

    cpu = call_ops_smp_id();
    capture_cpu_trap_stamp(cpu);
    sync_host_regs_from_hw(regs);

    for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
        if ((mask & (1U << i)) != 0U) {
            mask &= ~(1U << i);
            if (g_el2_mods[i].active && g_el2_mods[i].s2_perm_hook) {
                int rc = call_mod_s2_perm_nokcfi(
                    (__u64)(uintptr_t)g_el2_mods[i].s2_perm_hook, regs, esr, ipa);
                if (rc == 0) {
                    clear_cpu_trap_stamp(cpu);
                    sync_host_regs_to_hw(regs);
                    return 0;
                }
            }
        }
    }

    clear_cpu_trap_stamp(cpu);
    return -1;
}

bool rurihv_el2_resolve_user_fault_ipa(__u64 far_el2, __u64 *out_ipa)
{
    __u32 mask = g_active_s2_perm_mask;
    if (!g_rt.initialized || !out_ipa || mask == 0U)
        return false;

    for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
        if ((mask & (1U << i)) != 0U) {
            mask &= ~(1U << i);
            if (g_el2_mods[i].active && g_el2_mods[i].resolve_ipa_hook) {
                if (call_mod_resolve_ipa_nokcfi(
                        (__u64)(uintptr_t)g_el2_mods[i].resolve_ipa_hook,
                        far_el2,
                        out_ipa))
                    return true;
            }
        }
    }
    return false;
}

void rurihv_el2_on_host_s2_fault(__u64 ipa)
{
    __u32 mask = g_active_s2_perm_mask;
    if (!g_rt.initialized || mask == 0U)
        return;

    for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
        if ((mask & (1U << i)) != 0U) {
            mask &= ~(1U << i);
            if (g_el2_mods[i].active && g_el2_mods[i].host_s2_sync_hook) {
                call_mod_host_s2_sync_nokcfi(
                    (__u64)(uintptr_t)g_el2_mods[i].host_s2_sync_hook, ipa);
            }
        }
    }
}

bool rurihv_el2_default_trap_handler(struct user_pt_regs *regs)
{
    __u32 mask = g_active_trap_hook_mask;
    __u32 cpu;
    __u64 esr;
    __u64 far_val;

    if (!g_rt.initialized || mask == 0U)
        return false;

    cpu = call_ops_smp_id();
    capture_cpu_trap_stamp(cpu);
    sync_host_regs_from_hw(regs);
    esr = read_esr_el2();
    far_val = read_far_el2();

    for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
        if ((mask & (1U << i)) != 0U) {
            mask &= ~(1U << i);
            if (g_el2_mods[i].active && g_el2_mods[i].trap_hook) {
                if (call_mod_trap_hook_nokcfi(
                        (__u64)(uintptr_t)g_el2_mods[i].trap_hook,
                        regs,
                        esr,
                        far_val)) {
                    clear_cpu_trap_stamp(cpu);
                    sync_host_regs_to_hw(regs);
                    return true;
                }
            }
        }
    }

    clear_cpu_trap_stamp(cpu);
    return false;
}

static __s64 bootstrap_shared_memory(__u64 cfg_pa, __s64 physvirt_offset, __u64 ops_hyp_va)
{
    struct rurihv_shared_cfg *cfg;
    int rc;

    if (!g_rt.ops_table) {
        if (ops_hyp_va == 0ULL)
            return -38;
        rc = rurihv_el2_module_init((const struct pkvm_module_ops *)(uintptr_t)ops_hyp_va);
        if (rc != 0)
            return rc;
    }

    if (g_rt.initialized && g_rt.cfg_hyp)
        return 0;

#if defined(__aarch64__)
    if (physvirt_offset == 0) {
        void *probe = call_ops_hyp_alloc(16U);
        if (!probe)
            return -12;
        {
            __u64 par = 1ULL;
            __u64 v = (__u64)(uintptr_t)probe;
            __asm__ volatile(
                "at s1e2r, %1\n"
                "isb\n"
                "mrs %0, par_el1"
                : "=r"(par)
                : "r"(v)
                : "memory");
            call_ops_hyp_free(probe);
            if ((par & 1ULL) != 0ULL)
                return -14;
            physvirt_offset = (__s64)((par & 0x0000FFFFFFFFF000ULL) | (v & 0xFFFULL)) - (__s64)v;
        }
    }
#endif

    g_rt.physvirt_offset = physvirt_offset;
    cfg = (struct rurihv_shared_cfg *)pa_to_hyp_va(cfg_pa);
    rc = call_ops_pin_shared(cfg, 4096U);
    if (rc != 0)
        return rc;

    if (cfg->magic != RURIHV_CFG_MAGIC) {
        call_ops_unpin_shared(cfg, 4096U);
        return -22;
    }

    g_rt.cfg_hyp = cfg;
    g_rt.kimage_voffset = cfg->kimage_voffset;
    g_rt.memstart_addr = cfg->memstart_addr;
    g_rt.page_offset = cfg->page_offset;
    g_rt.init_task_kva = cfg->init_task_kva;
    g_rt.kimage_start_kva = cfg->kimage_start_kva;
    g_rt.kimage_end_kva = cfg->kimage_end_kva;
    g_rt.ring_slots = cfg->ring_slots;
    g_rt.ring_bytes = cfg->ring_bytes;
    g_rt.ring_hyp = (__u8 *)pa_to_hyp_va(cfg->ring_pa);
    g_rt.aux_hyp = (__u8 *)pa_to_hyp_va(cfg->aux_buf_pa);
    g_rt.s2_pool_pa = cfg->s2_pool_pa;
    g_rt.s2_pool_pages = cfg->s2_pool_pages;
    g_rt.s2_pool_used = 0U;
    g_rt.s2_pool_hyp = (cfg->s2_pool_pa != 0 && cfg->s2_pool_pages > 0U)
        ? (__u8 *)pa_to_hyp_va(cfg->s2_pool_pa)
        : NULL;

    rc = call_ops_pin_shared(g_rt.ring_hyp, (size_t)g_rt.ring_bytes);
    if (rc != 0)
        return rc;
    rc = call_ops_pin_shared(g_rt.aux_hyp, 4096U);
    if (rc != 0)
        return rc;
    if (g_rt.s2_pool_hyp) {
        rc = call_ops_pin_shared(g_rt.s2_pool_hyp, (size_t)g_rt.s2_pool_pages * 4096U);
        if (rc != 0)
            return rc;
    }

    if (cfg->vmid0_pgd_pa == 0ULL) {
        __u64 vttbr = read_vttbr_el2();
        __u64 vtcr = read_vtcr_el2();
        __u32 t0sz = (__u32)(vtcr & 0x3FULL);
        __u32 sl0 = (__u32)((vtcr >> 6) & 0x3ULL);
        __u32 sl2 = (__u32)((vtcr >> 33) & 0x1ULL);
        cfg->vmid0_pgd_pa = vttbr & 0x0000FFFFFFFFF001ULL;
        cfg->s2_ia_bits = (t0sz > 0U && t0sz <= 48U) ? (64U - t0sz) : 40U;
        cfg->s2_start_level = (sl2 == 0U && sl0 <= 2U) ? (2U - sl0) : 1U;
    }

    g_rt.initialized = true;
    return 0;
}

void rurihv_el2_hvc_handler(struct user_pt_regs *regs)
{
    unsigned long op = (unsigned long)regs->regs[1];

    switch (op) {
    case RURIHV_HVC_OP_BOOTSTRAP: {
        __s64 rc = bootstrap_shared_memory(regs->regs[2], (__s64)regs->regs[3], regs->regs[4]);
        regs->regs[0] = (__u64)rc;
        break;
    }
    case RURIHV_HVC_OP_CORE_QUERY: {
        __u32 flags_out[RURIHV_MAX_EL2_MODS];
        if (!g_rt.initialized) {
            regs->regs[0] = (__u64)-19LL;
            break;
        }
        if (g_rt.cfg_hyp)
            g_rt.cfg_hyp->s2_pool_used_out = g_rt.s2_pool_used;
        for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS; ++i)
            flags_out[i] = slot_hook_flags(&g_el2_mods[i]);
        if (g_rt.aux_hyp)
            memcpy(g_rt.aux_hyp, flags_out, sizeof(flags_out));
        regs->regs[0] = 0ULL;
        break;
    }
    case RURIHV_HVC_OP_CPU_SYNC: {
        bool enable = regs->regs[2] != 0ULL;
        __u32 target_hint = (__u32)regs->regs[3];
        __u32 sync_cpu = call_ops_smp_id();
        __u64 cur_tid = current_el0_thread_id();
        __u32 mask = g_active_ctx_hook_mask;
#ifdef MODULE
        if (enable)
            call_ops_update_hfgwtr(HFGWTR_EL2_TTBR0_EL1_BIT, 0);
        else
            call_ops_update_hfgwtr(0, HFGWTR_EL2_TTBR0_EL1_BIT);
#endif
        if (!enable || mask == 0U)
            rurihv_set_cpu_pmu_armed(false);

        for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
            if ((mask & (1U << i)) != 0U) {
                mask &= ~(1U << i);
                if (g_el2_mods[i].active && g_el2_mods[i].cpu_sync_hook) {
                    call_mod_cpu_sync_nokcfi(
                        (__u64)(uintptr_t)g_el2_mods[i].cpu_sync_hook,
                        sync_cpu,
                        cur_tid,
                        enable,
                        target_hint);
                }
            }
        }
        regs->regs[0] = 0ULL;
        break;
    }
    case RURIHV_HVC_OP_TEARDOWN: {
#ifdef MODULE
        call_ops_update_hfgwtr(0, HFGWTR_EL2_TTBR0_EL1_BIT);
#endif
        g_active_trap_hook_mask = 0U;
        g_active_s2_perm_mask = 0U;
        g_active_ctx_hook_mask = 0U;
        g_bound_cntvoff_ptr = NULL;
        rurihv_bind_target_cntvoff_ptr(NULL);
        rurihv_reset_hyp_cntvoff_state();
        rurihv_set_cpu_pmu_armed(false);
        if (g_rt.initialized) {
            if (g_rt.s2_pool_hyp)
                call_ops_unpin_shared(g_rt.s2_pool_hyp, (size_t)g_rt.s2_pool_pages * 4096U);
            call_ops_unpin_shared(g_rt.aux_hyp, 4096U);
            call_ops_unpin_shared(g_rt.ring_hyp, (size_t)g_rt.ring_bytes);
            call_ops_unpin_shared(g_rt.cfg_hyp, 4096U);
            g_rt.initialized = false;
        }
        regs->regs[0] = 0ULL;
        break;
    }
    case RURIHV_HVC_OP_CTX_SWITCH: {
        __u64 bound_pgd = 0ULL;
        __u32 sw_cpu;
        __u32 mask = g_active_ctx_hook_mask;
        if (!g_rt.initialized || mask == 0U) {
            regs->regs[0] = 0ULL;
            break;
        }
        sw_cpu = call_ops_smp_id();
        clear_cpu_trap_stamp(sw_cpu);
        for (__u32 i = 0U; i < RURIHV_MAX_EL2_MODS && mask != 0U; ++i) {
            if ((mask & (1U << i)) != 0U) {
                mask &= ~(1U << i);
                if (g_el2_mods[i].active && g_el2_mods[i].ctx_switch_hook) {
                    __u64 mod_bound = 0ULL;
                    call_mod_ctx_switch_nokcfi(
                        (__u64)(uintptr_t)g_el2_mods[i].ctx_switch_hook,
                        sw_cpu,
                        regs->regs[2],
                        regs->regs[3],
                        (__u32)(regs->regs[4] & 0xFFFFFFFFULL),
                        (__u32)(regs->regs[4] >> 32),
                        &mod_bound);
                    if (mod_bound != 0ULL)
                        bound_pgd = mod_bound;
                }
            }
        }
        regs->regs[0] = bound_pgd;
        break;
    }
    case RURIHV_HVC_OP_MOD_ALLOC: {
        __u32 slot_idx = (__u32)regs->regs[2];
        __u64 nr_pages = regs->regs[3];
        __u64 exec_pages = regs->regs[4];
        struct rurihv_el2_mod_slot *slot;
        __u64 hyp_va;
        __u32 mod_id;

        if (!g_rt.ops_table ||
            slot_idx >= RURIHV_MAX_EL2_MODS ||
            nr_pages == 0ULL || nr_pages > RURIHV_MAX_EL2_MOD_PAGES ||
            exec_pages == 0ULL || exec_pages > nr_pages) {
            regs->regs[0] = 0ULL;
            break;
        }
        slot = &g_el2_mods[slot_idx];
        if (slot->active) {
            regs->regs[0] = 0ULL;
            break;
        }
        if (slot->alloc_hyp_va != 0ULL && nr_pages <= (__u64)slot->alloc_va_pages) {
            hyp_va = slot->alloc_hyp_va;
        } else {
            hyp_va = rurihv_hyp_mod_alloc_va(nr_pages);
            if (hyp_va == 0ULL) {
                regs->regs[0] = 0ULL;
                break;
            }
            slot->alloc_hyp_va = hyp_va;
            slot->alloc_va_pages = (__u32)nr_pages;
        }
        mod_id = g_next_el2_mod_id++;
        if (g_next_el2_mod_id == 0U || g_next_el2_mod_id >= 0x7FFFFFFFU)
            g_next_el2_mod_id = 1U;
        slot->mod_id = mod_id;
        slot->hyp_va = hyp_va;
        slot->nr_pages = (__u32)nr_pages;
        slot->exec_pages = (__u32)exec_pages;
        slot->init_hyp_va = 0ULL;
        slot->exit_hyp_va = 0ULL;
        slot->trap_hook = NULL;
        slot->s2_perm_hook = NULL;
        slot->resolve_ipa_hook = NULL;
        slot->host_s2_sync_hook = NULL;
        slot->ctx_switch_hook = NULL;
        slot->cpu_sync_hook = NULL;
        slot->call_hook = NULL;
        g_active_trap_hook_mask &= ~(1U << slot_idx);
        g_active_s2_perm_mask &= ~(1U << slot_idx);
        g_active_ctx_hook_mask &= ~(1U << slot_idx);
        init_el2_mod_api(&slot->api, mod_id);
        regs->regs[0] = hyp_va;
        break;
    }
    case RURIHV_HVC_OP_MOD_QUERY_SYM: {
        __u32 sym_id = (__u32)regs->regs[2];
        __u64 addr = 0ULL;
        switch (sym_id) {
        case RURIHV_EL2_SYM_MODULE_OPS:
            addr = (__u64)(uintptr_t)g_rt.ops_table;
            break;
        case RURIHV_EL2_SYM_MEMCPY:
            addr = (__u64)(uintptr_t)&memcpy;
            break;
        case RURIHV_EL2_SYM_MEMSET:
            addr = (__u64)(uintptr_t)&memset;
            break;
        case RURIHV_EL2_SYM_MEMCMP:
            addr = (__u64)(uintptr_t)&memcmp;
            break;
        case RURIHV_EL2_SYM_MEMMOVE:
            addr = (__u64)(uintptr_t)&memmove;
            break;
        default:
            addr = 0ULL;
            break;
        }
        regs->regs[0] = addr;
        break;
    }
    case RURIHV_HVC_OP_MOD_MAP_PAGE: {
        int rc = rurihv_hyp_mod_map_page(regs->regs[2], regs->regs[3], (__u32)regs->regs[4]);
        regs->regs[0] = (__u64)(__s64)rc;
        break;
    }
    case RURIHV_HVC_OP_MOD_FINALIZE: {
        __u32 slot_idx = (__u32)regs->regs[2];
        __u64 init_va = regs->regs[3];
        __u64 exit_va = regs->regs[4];
        struct rurihv_el2_mod_slot *slot;
        __u64 exec_end;
        int init_rc;

        if (!g_rt.ops_table || slot_idx >= RURIHV_MAX_EL2_MODS) {
            regs->regs[0] = (__u64)-22LL;
            break;
        }
        slot = &g_el2_mods[slot_idx];
        exec_end = slot->hyp_va + (__u64)slot->exec_pages * 4096ULL;
        if (slot->active || slot->hyp_va == 0ULL ||
            (init_va & 3ULL) != 0ULL || init_va < slot->hyp_va || init_va + 4ULL > exec_end ||
            (exit_va != 0ULL && ((exit_va & 3ULL) != 0ULL || exit_va < slot->hyp_va || exit_va + 4ULL > exec_end))) {
            regs->regs[0] = (__u64)-22LL;
            break;
        }
        flush_icache_all_is();
        slot->init_hyp_va = init_va;
        slot->exit_hyp_va = exit_va;
        slot->active = true;
        if (g_rt.cfg_hyp)
            g_rt.cfg_hyp->ipi_sync_req = 0U;
        init_rc = call_mod_init_nokcfi(init_va, g_rt.ops_table, &slot->api);
        if (g_rt.aux_hyp) {
            __u32 hflags = slot_hook_flags(slot);
            memcpy(g_rt.aux_hyp, &init_rc, sizeof(init_rc));
            memcpy(g_rt.aux_hyp + 4, &slot->mod_id, sizeof(slot->mod_id));
            memcpy(g_rt.aux_hyp + 8, &hflags, sizeof(hflags));
        }
        if (init_rc != 0) {
            g_active_trap_hook_mask &= ~(1U << slot_idx);
            g_active_s2_perm_mask &= ~(1U << slot_idx);
            g_active_ctx_hook_mask &= ~(1U << slot_idx);
#if defined(__aarch64__)
            __asm__ volatile("dmb ish" ::: "memory");
#endif
            if (g_bound_cntvoff_ptr != NULL &&
                (__u64)(uintptr_t)g_bound_cntvoff_ptr >= slot->hyp_va &&
                (__u64)(uintptr_t)g_bound_cntvoff_ptr < slot->hyp_va + (__u64)slot->nr_pages * 4096ULL) {
                g_bound_cntvoff_ptr = NULL;
                rurihv_bind_target_cntvoff_ptr(NULL);
            }
            slot->trap_hook = NULL;
            slot->s2_perm_hook = NULL;
            slot->resolve_ipa_hook = NULL;
            slot->host_s2_sync_hook = NULL;
            slot->ctx_switch_hook = NULL;
            slot->cpu_sync_hook = NULL;
            slot->call_hook = NULL;
            slot->active = false;
            slot->hyp_va = 0ULL;
            slot->nr_pages = 0U;
            slot->exec_pages = 0U;
            slot->init_hyp_va = 0ULL;
            slot->exit_hyp_va = 0ULL;
            regs->regs[0] = (__u64)(__s64)(init_rc < 0 ? init_rc : -8);
            break;
        }
        regs->regs[0] = 0ULL;
        break;
    }
    case RURIHV_HVC_OP_MOD_EXIT: {
        __u32 slot_idx = (__u32)regs->regs[2];
        struct rurihv_el2_mod_slot *slot;
        __u64 exit_va;
        __u64 mod_start, mod_end;

        if (slot_idx >= RURIHV_MAX_EL2_MODS || !g_el2_mods[slot_idx].active) {
            regs->regs[0] = (__u64)-2LL;
            break;
        }
        slot = &g_el2_mods[slot_idx];
        mod_start = slot->hyp_va;
        mod_end = mod_start + (__u64)slot->nr_pages * 4096ULL;

        g_active_trap_hook_mask &= ~(1U << slot_idx);
        g_active_s2_perm_mask &= ~(1U << slot_idx);
        g_active_ctx_hook_mask &= ~(1U << slot_idx);
#if defined(__aarch64__)
        __asm__ volatile("dsb ish" ::: "memory");
#endif
        slot->trap_hook = NULL;
        slot->s2_perm_hook = NULL;
        slot->resolve_ipa_hook = NULL;
        slot->host_s2_sync_hook = NULL;
        slot->ctx_switch_hook = NULL;
        slot->cpu_sync_hook = NULL;
        slot->call_hook = NULL;

        if (g_bound_cntvoff_ptr != NULL &&
            (__u64)(uintptr_t)g_bound_cntvoff_ptr >= mod_start &&
            (__u64)(uintptr_t)g_bound_cntvoff_ptr < mod_end) {
            g_bound_cntvoff_ptr = NULL;
            rurihv_bind_target_cntvoff_ptr(NULL);
            rurihv_reset_hyp_cntvoff_state();
            rurihv_set_cpu_pmu_armed(false);
        }

        if (g_rt.cfg_hyp)
            g_rt.cfg_hyp->ipi_sync_req = 0U;
        exit_va = slot->exit_hyp_va;
        if (exit_va != 0ULL)
            call_mod_exit_nokcfi(exit_va);

        if (g_active_ctx_hook_mask == 0U && g_rt.cfg_hyp) {
            g_rt.cfg_hyp->watch_pgd_pa = 0ULL;
            g_rt.cfg_hyp->watch_cold_uid = 0U;
            g_rt.cfg_hyp->watch_active = 0U;
            g_rt.cfg_hyp->watch_sync_seq++;
            g_rt.cfg_hyp->ipi_sync_req = 1U;
        }

        slot->active = false;
        slot->hyp_va = 0ULL;
        slot->nr_pages = 0U;
        slot->exec_pages = 0U;
        slot->init_hyp_va = 0ULL;
        slot->exit_hyp_va = 0ULL;
        wake_parked_cores();
        regs->regs[0] = 0ULL;
        break;
    }
    case RURIHV_HVC_OP_MOD_UNMAP_PAGE: {
        int rc = rurihv_hyp_mod_unmap_page(regs->regs[2], regs->regs[3]);
        flush_icache_all_is();
        regs->regs[0] = (__u64)(__s64)rc;
        break;
    }
    case RURIHV_HVC_OP_MOD_CALL: {
        __u32 mod_id = (__u32)regs->regs[2];
        __u32 cmd = (__u32)regs->regs[3];
        __u32 aux_len = (__u32)regs->regs[4];
        __u64 args[4] = {0ULL, 0ULL, 0ULL, 0ULL};
        __u64 res[2] = {0ULL, 0ULL};
        int idx;
        __s64 hook_status;

        if (!g_rt.initialized || !g_rt.aux_hyp || !g_rt.cfg_hyp) {
            regs->regs[0] = (__u64)-19LL;
            break;
        }
        if (aux_len > 4032U)
            aux_len = 4032U;

        /*
         * Layout inside the 4096-byte `aux_hyp` page during `RURIHV_HVC_OP_MOD_CALL`:
         *  - `[0 .. 4031]` (`4032` bytes): module auxiliary RPC payload buffer
         *  - `[4032 .. 4095]` (`64` bytes): `args[4]` (`32B`) + `res[2]` (`16B`) + `status` (`8B`) + `hflags` (`4B`)
         */
        memcpy(args, g_rt.aux_hyp + 4032, 32);
        idx = find_el2_mod_slot_by_id(mod_id);
        if (idx < 0) {
            regs->regs[0] = (__u64)-2LL;
            break;
        }
        if (!g_el2_mods[idx].call_hook) {
            regs->regs[0] = (__u64)-95LL;
            break;
        }
        g_rt.cfg_hyp->ipi_sync_req = 0U;
        hook_status = call_mod_call_hook_nokcfi(
            (__u64)(uintptr_t)g_el2_mods[idx].call_hook,
            cmd,
            args,
            res,
            g_rt.aux_hyp,
            aux_len);
        {
            __u32 hflags = slot_hook_flags(&g_el2_mods[idx]);
            memcpy(g_rt.aux_hyp + 4064, res, 16);
            memcpy(g_rt.aux_hyp + 4080, &hook_status, 8);
            memcpy(g_rt.aux_hyp + 4088, &hflags, 4);
        }
        regs->regs[0] = 0ULL;
        break;
    }
    default:
        regs->regs[0] = (__u64)-38LL;
        break;
    }
}

int rurihv_el2_module_init(const struct pkvm_module_ops *ops)
{
    typedef int (*reg_trap_fn_t)(pkvm_default_trap_cb_t);
    typedef int (*reg_perm_fn_t)(pkvm_perm_fault_cb_t);
    reg_trap_fn_t reg_trap;
    reg_perm_fn_t reg_perm;
    int rc;

    if (!ops)
        return -22;

    g_rt.ops_table = (const void *)ops;
    g_rt.initialized = false;

    reg_trap = (reg_trap_fn_t)ops_slot_fn(RURIHV_OPS_OFF_REG_DEFAULT_TRAP);
    reg_perm = (reg_perm_fn_t)ops_slot_fn(RURIHV_OPS_OFF_REG_HOST_PERM_FAULT);
    if (!reg_trap || !reg_perm)
        return -38;

    rc = reg_trap(rurihv_el2_default_trap_handler);
    if (rc != 0)
        return rc;

    rc = reg_perm(rurihv_el2_perm_fault_handler);
    return rc;
}
