// SPDX-License-Identifier: GPL-2.0-only
/*
 * RuriHV Pure NS-EL2 Hypervisor Framework EL1 Companion Driver (`kernel/rurihv_drv.c`).
 *
 * Provides SELinux-compatible `prctl(RURIHV_PRCTL_OPTION, ...)` supercall transport,
 * dynamic NS-EL2 `.ko` ELF64 relocation & page donation, shared SPSC event ring draining,
 * generic VMA base resolution, and targeted task-switch watch routing.
 */

#ifdef __KERNEL__

#include <linux/arm-smccc.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/percpu.h>
#include <linux/pid.h>
#include <linux/random.h>
#include <linux/rcupdate.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/uidgid.h>
#include <linux/version.h>
#include <linux/wait.h>
#if IS_ENABLED(CONFIG_RURIHV_MISCDEV)
#include <linux/miscdevice.h>
#endif
#include <asm/kvm_host.h>
#include <asm/kvm_mmu.h>
#include <asm/kvm_pkvm_module.h>
#include <asm/memory.h>

#ifdef MODULE
#include <linux/moduleparam.h>
#else
#include <asm/kvm_pkvm.h>
#include <asm/sections.h>
#endif

#include "rurihv_internal.h"

#ifndef ARM_SMCCC_OWNER_VENDOR_HYP
#define ARM_SMCCC_OWNER_VENDOR_HYP 6
#endif

#ifdef MODULE
static bool s2_xom_supported = IS_ENABLED(CONFIG_RURIHV_XOM_S2);
module_param(s2_xom_supported, bool, 0444);
#else
static const bool s2_xom_supported = true;
#endif

extern int kvm_nvhe_sym(rurihv_el2_module_init)(const struct pkvm_module_ops *ops);
extern void kvm_nvhe_sym(rurihv_el2_hvc_handler)(struct user_pt_regs *regs);
#ifndef MODULE
extern const struct pkvm_module_ops kvm_nvhe_sym(module_ops);
bool rurihv_watch_active;
void rurihv_on_task_switch(struct task_struct *prev, struct task_struct *next);
void rurihv_on_primary_zygote_exec(void);
#endif
int rurihv_handle_prctl(int option,
                         unsigned long arg2,
                         unsigned long arg3,
                         unsigned long arg4,
                         unsigned long arg5,
                         long *out_ret);

#define RURIHV_S2_POOL_ORDER 6U

struct rurihv_drv_state {
    struct mutex lock;
    wait_queue_head_t event_wq;
    struct rurihv_shared_cfg *cfg_virt;
    void *ring_virt;
    size_t ring_bytes;
    __u32 ring_slots;
    void *aux_virt;
    void *s2_pool_virt;
    unsigned long pkvm_token;
    unsigned long ops_hyp_va;
    int hvc_call_id;
    bool ready;
    bool uid_bound;
    uid_t owner_uid;
    unsigned long target_pgd_pa;
    uid_t cold_watch_uid;
    __u32 last_watch_sync_seq;
    __u32 boot_strikes;
    __u32 safe_mode;
    __u32 early_autoloaded;
    __u32 boot_completed;
};

static struct rurihv_drv_state g_drv = {
    .hvc_call_id = -1,
};

static inline bool ring_has_pending_events(void)
{
    const struct rurihv_ring_hdr *hdr = (const struct rurihv_ring_hdr *)g_drv.ring_virt;
    if (!hdr)
        return false;
    return READ_ONCE(hdr->write_idx) != READ_ONCE(hdr->read_idx);
}

static long rurihv_hvc_call(unsigned long op, unsigned long a1, unsigned long a2, unsigned long a3)
{
    struct arm_smccc_res res;

    if (g_drv.hvc_call_id < 0)
        return -ENODEV;

    arm_smccc_1_1_hvc(
        ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_64,
                           ARM_SMCCC_OWNER_VENDOR_HYP, g_drv.hvc_call_id),
        op, a1, a2, a3, 0, 0, 0, &res);
    return (long)res.a0;
}

#ifndef MODULE
static DEFINE_PER_CPU(bool, rurihv_cpu_armed);
#endif

static void rurihv_cpu_sync_ipi(void *info)
{
    unsigned long enable = (unsigned long)info;
#ifndef MODULE
    unsigned long target_pgd = READ_ONCE(g_drv.target_pgd_pa);
    struct mm_struct *cur_mm = current ? READ_ONCE(current->mm) : NULL;
    unsigned long cur_pgd = cur_mm
        ? ((unsigned long)virt_to_phys(READ_ONCE(cur_mm->pgd)) & 0x0000FFFFFFFFFFFEUL)
        : 0UL;
    bool now_armed = (enable != 0UL) && (target_pgd != 0UL) && (cur_pgd == target_pgd);
    unsigned long target_hint = now_armed ? 1UL : 0UL;
#else
    unsigned long target_hint = 2UL;
#endif

    (void)rurihv_hvc_call(RURIHV_HVC_OP_CPU_SYNC, enable, target_hint, 0);
#ifndef MODULE
    __this_cpu_write(rurihv_cpu_armed, now_armed);
#endif
}

#ifndef MODULE
void rurihv_on_task_switch(struct task_struct *prev, struct task_struct *next)
{
    unsigned long target_pgd;
    uid_t cold_uid;
    bool was_armed = __this_cpu_read(rurihv_cpu_armed);
    struct mm_struct *prev_mm;
    struct mm_struct *next_mm;
    unsigned long prev_pgd = 0UL;
    unsigned long next_pgd = 0UL;
    uid_t next_uid = 0;
    bool prev_hit = was_armed;
    bool next_hit = false;
    unsigned long next_tid;
    unsigned long uid_tgid;
    long bound_pgd;

    if (unlikely(!READ_ONCE(g_drv.ready)))
        return;

    target_pgd = READ_ONCE(g_drv.target_pgd_pa);
    cold_uid = READ_ONCE(g_drv.cold_watch_uid);
    if (unlikely(!was_armed && target_pgd == 0UL && cold_uid == 0))
        return;

    prev_mm = prev ? (READ_ONCE(prev->mm) ? READ_ONCE(prev->mm) : READ_ONCE(prev->active_mm)) : NULL;
    next_mm = next ? READ_ONCE(next->mm) : NULL;

    if (!prev_hit && prev_mm) {
        prev_pgd = (unsigned long)virt_to_phys(READ_ONCE(prev_mm->pgd)) & 0x0000FFFFFFFFFFFEUL;
        if (target_pgd != 0UL && prev_pgd == target_pgd)
            prev_hit = true;
    }
    if (next_mm) {
        next_pgd = (unsigned long)virt_to_phys(READ_ONCE(next_mm->pgd)) & 0x0000FFFFFFFFFFFEUL;
        if (target_pgd != 0UL && next_pgd == target_pgd)
            next_hit = true;
        if (cold_uid != 0) {
            const struct cred *nc = rcu_dereference_raw(next->cred);
            next_uid = nc ? __kuid_val(nc->uid) : 0;
            if (next_uid == cold_uid)
                next_hit = true;
        }
    }
    if (!next_hit && cold_uid != 0 && prev && READ_ONCE(prev->mm) != NULL && prev_mm) {
        prev_pgd = (unsigned long)virt_to_phys(READ_ONCE(prev_mm->pgd)) & 0x0000FFFFFFFFFFFEUL;
        if (prev_pgd != 0UL) {
            const struct cred *pc = rcu_dereference_raw(prev->cred);
            uid_t prev_uid = pc ? __kuid_val(pc->uid) : 0;
            if (prev_uid == cold_uid) {
                unsigned long prev_ut = (((unsigned long)(__u32)prev->tgid) << 32) | (__u32)prev_uid;
                bound_pgd = rurihv_hvc_call(RURIHV_HVC_OP_CTX_SWITCH, prev_pgd,
                                             (unsigned long)task_stack_page(prev), prev_ut);
                if (bound_pgd > 0) {
                    WRITE_ONCE(g_drv.target_pgd_pa, (unsigned long)bound_pgd);
                    WRITE_ONCE(g_drv.cold_watch_uid, 0);
                    target_pgd = (unsigned long)bound_pgd;
                    if (next_pgd == target_pgd)
                        next_hit = true;
                }
                prev_hit = true;
            }
        }
    }

    if (likely(!prev_hit && !next_hit))
        return;

    next_tid = next ? (unsigned long)task_stack_page(next) : 1UL;
    uid_tgid = next ? ((((unsigned long)(__u32)next->tgid) << 32) | (__u32)next_uid) : 0UL;
    bound_pgd = rurihv_hvc_call(RURIHV_HVC_OP_CTX_SWITCH, next_pgd, next_tid, uid_tgid);
    if (unlikely(cold_uid != 0 && bound_pgd > 0)) {
        WRITE_ONCE(g_drv.target_pgd_pa, (unsigned long)bound_pgd);
        WRITE_ONCE(g_drv.cold_watch_uid, 0);
    }
    __this_cpu_write(rurihv_cpu_armed, next_hit);
}
#endif

static bool rurihv_uid_has_live_task(uid_t uid)
{
    struct task_struct *p;
    bool alive = false;

    rcu_read_lock();
    for_each_process(p) {
        if (__kuid_val(task_uid(p)) == uid && READ_ONCE(p->mm) != NULL) {
            alive = true;
            break;
        }
    }
    rcu_read_unlock();
    return alive;
}

static int rurihv_resolve_target_module(struct rurihv_mod_query *q)
{
    struct task_struct *task = NULL;
    struct mm_struct *mm;
    struct vm_area_struct *vma;
    __u64 lowest = 0;
    bool found = false;

    q->module_name[sizeof(q->module_name) - 1] = '\0';
    if ((q->tgid == 0 && q->reserved == 0) || q->module_name[0] == '\0')
        return -EINVAL;

    if (q->tgid != 0) {
        struct pid *pid_struct = find_get_pid((pid_t)q->tgid);
        if (pid_struct) {
            task = get_pid_task(pid_struct, PIDTYPE_PID);
            put_pid(pid_struct);
        }
    }

    if (!task && q->reserved != 0) {
        struct task_struct *p;
        uid_t want_uid = (uid_t)q->reserved;
        rcu_read_lock();
        for_each_process(p) {
            if (__kuid_val(task_uid(p)) == want_uid && READ_ONCE(p->mm) != NULL) {
                get_task_struct(p);
                task = p;
                break;
            }
        }
        rcu_read_unlock();
    }

    if (!task)
        return -ESRCH;

    mm = get_task_mm(task);
    put_task_struct(task);
    if (!mm)
        return -EINVAL;

    mmap_read_lock(mm);
    {
        VMA_ITERATOR(vmi, mm, 0);
        for_each_vma(vmi, vma) {
            const char *dname;
            if (!vma->vm_file || !vma->vm_file->f_path.dentry)
                continue;
            dname = (const char *)vma->vm_file->f_path.dentry->d_name.name;
            if (dname && strcmp(dname, q->module_name) == 0) {
                if (!found || vma->vm_start < lowest) {
                    lowest = (__u64)vma->vm_start;
                    found = true;
                }
            }
        }
    }
    mmap_read_unlock(mm);
    mmput(mm);

    if (!found)
        return -ENOENT;
    q->base_gva = lowest;
    return 0;
}

static long rurihv_drain_events(struct rurihv_event __user *ubuf,
                                 size_t max_items,
                                 __u64 __user *out_dropped)
{
    struct rurihv_ring_hdr *hdr;
    const struct rurihv_event *slots;
    __u64 mask;
    __u64 w;
    __u64 r;
    __u64 dropped;
    size_t limit;
    size_t count = 0;
    long err = 0;

    if (!g_drv.ring_virt || g_drv.ring_slots < 2U)
        return -ENODEV;
    if (max_items > 0 && !ubuf)
        return -EFAULT;

    hdr = (struct rurihv_ring_hdr *)g_drv.ring_virt;
    slots = (const struct rurihv_event *)((const __u8 *)g_drv.ring_virt + sizeof(struct rurihv_ring_hdr));
    mask = (__u64)(g_drv.ring_slots - 1U);
    limit = max_items < (size_t)g_drv.ring_slots ? max_items : (size_t)g_drv.ring_slots;

    mutex_lock(&g_drv.lock);
    w = smp_load_acquire(&hdr->write_idx);
    r = READ_ONCE(hdr->read_idx);

    while (count < limit && r != w) {
        size_t idx = (size_t)(r & mask);
        if (copy_to_user(ubuf + count, &slots[idx], sizeof(struct rurihv_event))) {
            err = -EFAULT;
            break;
        }
        r++;
        count++;
    }

    if (count > 0)
        smp_store_release(&hdr->read_idx, r);
    dropped = READ_ONCE(hdr->dropped_events);
    mutex_unlock(&g_drv.lock);

    if (count == 0 && err != 0)
        return err;
    if (out_dropped && copy_to_user(out_dropped, &dropped, sizeof(dropped)))
        return count > 0 ? (long)count : -EFAULT;
    return (long)count;
}

static long rurihv_wait_events(unsigned long timeout_ms)
{
    unsigned long clamped_ms = (timeout_ms == 0 || timeout_ms > 1000UL) ? 25UL : timeout_ms;
    long ret = wait_event_interruptible_timeout(
        g_drv.event_wq, ring_has_pending_events(), msecs_to_jiffies(clamped_ms));
    const struct rurihv_ring_hdr *hdr;

    if (ret < 0)
        return ret;
    if (!g_drv.ring_virt)
        return 0;
    hdr = (const struct rurihv_ring_hdr *)g_drv.ring_virt;
    return (long)(__u32)(READ_ONCE(hdr->write_idx) - READ_ONCE(hdr->read_idx));
}

#include "rurihv_el2_loader.h"
#include "rurihv_boot_guard.h"

int rurihv_handle_prctl(int option,
                         unsigned long arg2,
                         unsigned long arg3,
                         unsigned long arg4,
                         unsigned long arg5,
                         long *out_ret)
{
    uid_t caller_uid;

    if (likely((unsigned int)option != (unsigned int)RURIHV_PRCTL_OPTION))
        return 0;
    if (unlikely(!READ_ONCE(g_drv.ready) || !out_ret))
        return 0;

    caller_uid = __kuid_val(current_uid());

    if (arg2 == RURIHV_PR_INIT_KEY) {
        __u8 new_key[32];
        long rc;

        if (arg3 == 0 || arg4 != 0 || arg5 != 0)
            return 0;
        if (copy_from_user(new_key, (const void __user *)arg3, sizeof(new_key))) {
            memzero_explicit(new_key, sizeof(new_key));
            return 0;
        }

        mutex_lock(&g_drv.lock);
        if (g_drv.uid_bound &&
            caller_uid != g_drv.owner_uid &&
            caller_uid != 0 &&
            rurihv_uid_has_live_task(g_drv.owner_uid)) {
            mutex_unlock(&g_drv.lock);
            memzero_explicit(new_key, sizeof(new_key));
            return 0;
        }
        memcpy(g_drv.cfg_virt->session_key, new_key, sizeof(new_key));
        rc = rurihv_hvc_call(
            RURIHV_HVC_OP_BOOTSTRAP,
            (unsigned long)virt_to_phys(g_drv.cfg_virt),
            (unsigned long)g_drv.cfg_virt->hyp_physvirt_offset,
            g_drv.ops_hyp_va);
        if (rc == 0 && caller_uid != 0) {
            g_drv.owner_uid = caller_uid;
            g_drv.uid_bound = true;
        }
        mutex_unlock(&g_drv.lock);
        memzero_explicit(new_key, sizeof(new_key));

        *out_ret = rc;
        return 1;
    }

    mutex_lock(&g_drv.lock);
    if (caller_uid != 0 && (!g_drv.uid_bound || caller_uid != g_drv.owner_uid)) {
        mutex_unlock(&g_drv.lock);
        return 0;
    }
    mutex_unlock(&g_drv.lock);

    switch (arg2) {
    case RURIHV_PR_CORE_INFO:
        *out_ret = rurihv_query_core_info((struct rurihv_core_info __user *)arg3);
        return 1;
    case RURIHV_PR_DRAIN_EVENTS:
        *out_ret = rurihv_drain_events(
            (struct rurihv_event __user *)arg3,
            (size_t)arg4,
            (__u64 __user *)arg5);
        return 1;
    case RURIHV_PR_WAIT_EVENT:
        *out_ret = rurihv_wait_events(arg3);
        return 1;
    case RURIHV_PR_RESOLVE_MOD: {
        struct rurihv_mod_query q;
        int rc;
        if (arg3 == 0 || copy_from_user(&q, (const void __user *)arg3, sizeof(q))) {
            *out_ret = -EFAULT;
            return 1;
        }
        rc = rurihv_resolve_target_module(&q);
        if (rc == 0 && copy_to_user((void __user *)arg3, &q, sizeof(q))) {
            *out_ret = -EFAULT;
            return 1;
        }
        *out_ret = rc;
        return 1;
    }
    case RURIHV_PR_EL2_INSMOD:
        *out_ret = rurihv_el2_insmod((struct rurihv_el2_insmod_req __user *)arg3);
        return 1;
    case RURIHV_PR_EL2_RMMOD:
        *out_ret = rurihv_el2_rmmod((__u32)arg3);
        return 1;
    case RURIHV_PR_EL2_LSMOD:
        *out_ret = rurihv_el2_lsmod((struct rurihv_el2_mod_info __user *)arg3, (size_t)arg4);
        return 1;
    case RURIHV_PR_EL2_MOD_CALL:
        *out_ret = rurihv_el2_mod_call((struct rurihv_el2_mod_call __user *)arg3);
        return 1;
    case RURIHV_PR_SET_SCOPE:
        *out_ret = rurihv_set_scope_uids((const __u32 __user *)arg3, (size_t)arg4);
        return 1;
    case RURIHV_PR_SYNC_BOOT_BUNDLE:
        *out_ret = rurihv_sync_boot_bundle((const void __user *)arg3, (size_t)arg4);
        return 1;
    case RURIHV_PR_BOOT_GUARD:
        *out_ret = rurihv_boot_guard_ctl(arg3);
        return 1;
    default:
        *out_ret = -EINVAL;
        return 1;
    }
}

#if IS_ENABLED(CONFIG_RURIHV_MISCDEV)
static long rurihv_misc_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct rurihv_ioctl_supercall sc;
    long ret = -EINVAL;

    (void)filp;
    if (cmd != RURIHV_IOC_SUPERCALL)
        return -ENOTTY;
    if (copy_from_user(&sc, (const void __user *)arg, sizeof(sc)))
        return -EFAULT;

    if (!rurihv_handle_prctl((int)RURIHV_PRCTL_OPTION,
                             (unsigned long)sc.subcmd,
                             (unsigned long)sc.arg3,
                             (unsigned long)sc.arg4,
                             (unsigned long)sc.arg5,
                             &ret))
        return -EACCES;

    sc.result = (__s64)ret;
    if (copy_to_user((void __user *)arg, &sc, sizeof(sc)))
        return -EFAULT;
    return ret < 0 ? ret : 0;
}

static const struct file_operations rurihv_misc_fops = {
    .owner          = THIS_MODULE,
    .unlocked_ioctl = rurihv_misc_ioctl,
    .compat_ioctl   = compat_ptr_ioctl,
};

static struct miscdevice rurihv_miscdev = {
    .minor = MISC_DYNAMIC_MINOR,
    .name  = RURIHV_DEV_NAME,
    .fops  = &rurihv_misc_fops,
    .mode  = 0600,
};

static bool g_misc_registered;
#endif

static void rurihv_free_buffers(void)
{
    if (g_drv.ring_virt) {
        free_pages_exact(g_drv.ring_virt, g_drv.ring_bytes);
        g_drv.ring_virt = NULL;
    }
    if (g_drv.s2_pool_virt) {
        free_pages((unsigned long)g_drv.s2_pool_virt, RURIHV_S2_POOL_ORDER);
        g_drv.s2_pool_virt = NULL;
    }
    if (g_drv.aux_virt) {
        free_page((unsigned long)g_drv.aux_virt);
        g_drv.aux_virt = NULL;
    }
    if (g_drv.cfg_virt) {
        free_page((unsigned long)g_drv.cfg_virt);
        g_drv.cfg_virt = NULL;
    }
}

#ifndef MODULE
static int rurihv_share_range_with_hyp(void *virt, size_t bytes)
{
    unsigned long base_pfn = virt_to_phys(virt) >> PAGE_SHIFT;
    size_t nr_pages = PAGE_ALIGN(bytes) >> PAGE_SHIFT;
    size_t i;

    for (i = 0; i < nr_pages; ++i) {
        int rc = kvm_call_refill_hyp_nvhe(__pkvm_host_share_hyp, base_pfn + i);
        if (rc) {
            while (i > 0) {
                --i;
                (void)kvm_call_hyp_nvhe(__pkvm_host_unshare_hyp, base_pfn + i);
            }
            return rc;
        }
    }
    return 0;
}

static void rurihv_unshare_range_from_hyp(void *virt, size_t bytes)
{
    unsigned long base_pfn;
    size_t nr_pages;
    size_t i;

    if (!virt || bytes == 0)
        return;
    base_pfn = virt_to_phys(virt) >> PAGE_SHIFT;
    nr_pages = PAGE_ALIGN(bytes) >> PAGE_SHIFT;
    for (i = 0; i < nr_pages; ++i)
        (void)kvm_call_hyp_nvhe(__pkvm_host_unshare_hyp, base_pfn + i);
}

static int rurihv_share_all_buffers(void)
{
    int rc;

    rc = rurihv_share_range_with_hyp(g_drv.cfg_virt, PAGE_SIZE);
    if (rc)
        return rc;
    rc = rurihv_share_range_with_hyp(g_drv.aux_virt, PAGE_SIZE);
    if (rc)
        goto err_cfg;
    rc = rurihv_share_range_with_hyp(g_drv.s2_pool_virt, (1UL << RURIHV_S2_POOL_ORDER) * PAGE_SIZE);
    if (rc)
        goto err_aux;
    rc = rurihv_share_range_with_hyp(g_drv.ring_virt, g_drv.ring_bytes);
    if (rc)
        goto err_s2;
    return 0;

err_s2:
    rurihv_unshare_range_from_hyp(g_drv.s2_pool_virt, (1UL << RURIHV_S2_POOL_ORDER) * PAGE_SIZE);
err_aux:
    rurihv_unshare_range_from_hyp(g_drv.aux_virt, PAGE_SIZE);
err_cfg:
    rurihv_unshare_range_from_hyp(g_drv.cfg_virt, PAGE_SIZE);
    return rc;
}

static void rurihv_unshare_all_buffers(void)
{
    rurihv_unshare_range_from_hyp(g_drv.ring_virt, g_drv.ring_bytes);
    rurihv_unshare_range_from_hyp(g_drv.s2_pool_virt, (1UL << RURIHV_S2_POOL_ORDER) * PAGE_SIZE);
    rurihv_unshare_range_from_hyp(g_drv.aux_virt, PAGE_SIZE);
    rurihv_unshare_range_from_hyp(g_drv.cfg_virt, PAGE_SIZE);
}

static int __init rurihv_early_hvc_init(void)
{
    int rc;

    if (!is_protected_kvm_enabled() || !is_kvm_arm_initialised())
        return 0;

    g_drv.ops_hyp_va = (unsigned long)kern_hyp_va(lm_alias(&kvm_nvhe_sym(module_ops)));
    rc = __pkvm_register_el2_call(
        (unsigned long)kern_hyp_va(lm_alias(kvm_nvhe_sym(rurihv_el2_hvc_handler))));
    if (rc < 0) {
        pr_err("rurihv: early __pkvm_register_el2_call failed (%d)\n", rc);
        return rc;
    }
    g_drv.hvc_call_id = rc;
    return 0;
}
device_initcall(rurihv_early_hvc_init);
#endif

static int __init rurihv_drv_init(void)
{
    int rc;
    struct rurihv_ring_hdr *hdr;
    size_t raw_bytes = sizeof(struct rurihv_ring_hdr) +
                       (size_t)RURIHV_DEFAULT_SLOTS * sizeof(struct rurihv_event);

    if (!is_protected_kvm_enabled())
        return -EOPNOTSUPP;
#ifndef MODULE
    if (g_drv.hvc_call_id < 0)
        return -EOPNOTSUPP;
#endif

    mutex_init(&g_drv.lock);
    init_waitqueue_head(&g_drv.event_wq);
    g_drv.ring_slots = RURIHV_DEFAULT_SLOTS;
    g_drv.ring_bytes = PAGE_ALIGN(raw_bytes);
#ifdef MODULE
    g_drv.hvc_call_id = -1;
    g_drv.ops_hyp_va = 0UL;
#endif
    g_drv.ready = false;
    g_drv.uid_bound = false;

    g_drv.cfg_virt = (struct rurihv_shared_cfg *)get_zeroed_page(GFP_KERNEL);
    g_drv.aux_virt = (void *)get_zeroed_page(GFP_KERNEL);
    g_drv.s2_pool_virt = (void *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, RURIHV_S2_POOL_ORDER);
    g_drv.ring_virt = alloc_pages_exact(g_drv.ring_bytes, GFP_KERNEL | __GFP_ZERO);
    if (!g_drv.cfg_virt || !g_drv.aux_virt || !g_drv.s2_pool_virt || !g_drv.ring_virt) {
        rc = -ENOMEM;
        goto err_free;
    }

    /* Initialize shared lock-free SPSC ring header at framework boot */
    hdr = (struct rurihv_ring_hdr *)g_drv.ring_virt;
    hdr->slot_mask = g_drv.ring_slots - 1U;
    hdr->slot_size = sizeof(struct rurihv_event);

    g_drv.cfg_virt->magic = RURIHV_CFG_MAGIC;
#ifdef MODULE
    g_drv.cfg_virt->hyp_physvirt_offset = 0;
#else
    g_drv.cfg_virt->hyp_physvirt_offset =
        (__s64)(virt_to_phys(g_drv.cfg_virt) - (unsigned long)kern_hyp_va(g_drv.cfg_virt));
#endif
    g_drv.cfg_virt->kimage_voffset = kimage_voffset;
    g_drv.cfg_virt->memstart_addr = memstart_addr;
    g_drv.cfg_virt->page_offset = PAGE_OFFSET;
    g_drv.cfg_virt->init_task_kva = (__u64)(uintptr_t)&init_task;
#ifdef MODULE
    g_drv.cfg_virt->kimage_start_kva =
        ((__u64)(uintptr_t)&init_task > RURIHV_KIMAGE_SIZE &&
         (__u64)(uintptr_t)&init_task - RURIHV_KIMAGE_SIZE >= RURIHV_KIMAGE_BASE)
            ? ((__u64)(uintptr_t)&init_task - RURIHV_KIMAGE_SIZE)
            : RURIHV_KIMAGE_BASE;
    g_drv.cfg_virt->kimage_end_kva = (__u64)(uintptr_t)&init_task + RURIHV_KIMAGE_SIZE;
#else
    g_drv.cfg_virt->kimage_start_kva = (__u64)(uintptr_t)_text;
    g_drv.cfg_virt->kimage_end_kva = (__u64)(uintptr_t)_end;
#endif
    g_drv.cfg_virt->ring_pa = virt_to_phys(g_drv.ring_virt);
    g_drv.cfg_virt->ring_bytes = g_drv.ring_bytes;
    g_drv.cfg_virt->ring_slots = g_drv.ring_slots;
    g_drv.cfg_virt->s2_xom_supported = s2_xom_supported ? 1U : 0U;
    g_drv.cfg_virt->aux_buf_pa = virt_to_phys(g_drv.aux_virt);
    g_drv.cfg_virt->s2_pool_pa = virt_to_phys(g_drv.s2_pool_virt);
    g_drv.cfg_virt->s2_pool_pages = 1U << RURIHV_S2_POOL_ORDER;
    get_random_bytes(g_drv.cfg_virt->session_key, sizeof(g_drv.cfg_virt->session_key));

#ifdef MODULE
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
    rc = pkvm_load_el2_module(kvm_nvhe_sym(rurihv_el2_module_init));
#else
    rc = pkvm_load_el2_module(kvm_nvhe_sym(rurihv_el2_module_init), &g_drv.pkvm_token);
#endif
    if (rc) {
        pr_err("rurihv: pkvm_load_el2_module failed (%d)\n", rc);
        goto err_free;
    }

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
    rc = pkvm_register_el2_mod_call(kvm_nvhe_sym(rurihv_el2_hvc_handler));
#else
    rc = pkvm_register_el2_call(kvm_nvhe_sym(rurihv_el2_hvc_handler));
#endif
    if (rc < 0) {
        pr_err("rurihv: pkvm_register_el2_mod_call failed (%d)\n", rc);
        goto err_free;
    }
    g_drv.hvc_call_id = rc;
#else
    rc = rurihv_share_all_buffers();
    if (rc) {
        pr_err("rurihv: host_share_hyp failed (%d)\n", rc);
        goto err_free;
    }
#endif

    rc = (int)rurihv_hvc_call(
        RURIHV_HVC_OP_BOOTSTRAP,
        (unsigned long)virt_to_phys(g_drv.cfg_virt),
        (unsigned long)g_drv.cfg_virt->hyp_physvirt_offset,
        g_drv.ops_hyp_va);
    if (rc) {
        pr_err("rurihv: EL2 framework bootstrap failed (%d)\n", rc);
        goto err_unshare;
    }

#if IS_ENABLED(CONFIG_RURIHV_MISCDEV)
    rc = misc_register(&rurihv_miscdev);
    if (rc) {
        pr_err("rurihv: misc_register(/dev/%s) failed (%d)\n", RURIHV_DEV_NAME, rc);
        (void)rurihv_hvc_call(RURIHV_HVC_OP_TEARDOWN, 0, 0, 0);
        goto err_unshare;
    }
    g_misc_registered = true;
#endif

    WRITE_ONCE(g_drv.ready, true);
    pr_info("rurihv: NS-EL2 modular framework ready (abi=v%u, hvc=%d, slots=%u)\n",
            RURIHV_CORE_ABI_VERSION, g_drv.hvc_call_id, g_drv.ring_slots);
    return 0;

err_unshare:
#ifndef MODULE
    rurihv_unshare_all_buffers();
#endif
err_free:
    rurihv_free_buffers();
    return rc;
}

#ifdef MODULE
static void __exit rurihv_drv_exit(void)
{
#if IS_ENABLED(CONFIG_RURIHV_MISCDEV)
    if (g_misc_registered) {
        misc_deregister(&rurihv_miscdev);
        g_misc_registered = false;
    }
#endif
    WRITE_ONCE(g_drv.ready, false);
    on_each_cpu(rurihv_cpu_sync_ipi, (void *)0UL, 1);
    (void)rurihv_hvc_call(RURIHV_HVC_OP_TEARDOWN, 0, 0, 0);
    rurihv_free_buffers();
}

module_init(rurihv_drv_init);
module_exit(rurihv_drv_exit);
#else
late_initcall(rurihv_drv_init);
#endif

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("RuriHV ARMv9 NS-EL2 Hypervisor Module Framework");
MODULE_AUTHOR("RuriHV Project");

#endif /* __KERNEL__ */
