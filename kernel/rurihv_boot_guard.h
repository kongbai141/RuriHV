/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * RuriHV Rootless Early-Boot Module Autoloader & 3-Strike Anti-Brick Watchdog
 * (`kernel/rurihv_boot_guard.h`, included by `kernel/rurihv_drv.c`).
 *
 * Loads enabled NS-EL2 `.ko` modules, applies module `sepolicy.rule`, and runs
 * optional module companion lifecycle scripts (`post-fs-data.sh` / `service.sh`)
 * without KernelSU / Magisk / `/data/adb`, while automatically engaging Safe
 * Mode (disabling all modules) after 3 consecutive failed boot attempts.
 */
#ifndef RURIHV_DRIVER_BOOT_GUARD_H
#define RURIHV_DRIVER_BOOT_GUARD_H

#include <linux/workqueue.h>

#define RURIHV_BOOT_GUARD_PATH    "/data/unencrypted/.rurihv_boot_guard"
#define RURIHV_BOOT_BUNDLE_PATH   "/data/unencrypted/.rurihv_boot_bundle"
#define RURIHV_SEPOLICY_MAX_BYTES (256UL * 1024UL)
#define RURIHV_SERVICE_DELAY_MS   100UL
#define RURIHV_AUTO_OK_DELAY_MS   75000UL

struct rurihv_boot_guard_disk {
    __u32 magic;
    __u32 strike_count;
    __u32 safe_mode_latched;
    __u32 last_mod_count;
};

static DEFINE_MUTEX(g_boot_io_lock);

static const struct cred *rurihv_get_init_cred_ref(void)
{
    struct pid *pid1;
    struct task_struct *init_tsk;
    const struct cred *icred = NULL;

    pid1 = find_get_pid(1);
    if (!pid1)
        return NULL;
    init_tsk = get_pid_task(pid1, PIDTYPE_PID);
    put_pid(pid1);
    if (!init_tsk)
        return NULL;

    icred = get_task_cred(init_tsk);
    put_task_struct(init_tsk);
    return icred;
}

#include "rurihv_sepolicy.h"

static bool rurihv_is_safe_mod_id(const char *s)
{
    size_t i;

    if (!s || !s[0] || s[0] == '.')
        return false;
    for (i = 0; i < 63 && s[i]; ++i) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') ||
              c == '_' || c == '.' || c == '-'))
            return false;
    }
    return s[i] == '\0';
}

static int rurihv_read_disk_file(const char *path, void *dst, size_t max_len, size_t *out_read)
{
    const struct cred *icred, *old_cred;
    struct file *filp;
    loff_t pos = 0;
    ssize_t n;

    if (out_read)
        *out_read = 0UL;

    icred = rurihv_get_init_cred_ref();
    if (!icred)
        return -ESRCH;

    old_cred = override_creds(icred);
    filp = filp_open(path, O_RDONLY | O_LARGEFILE, 0);
    if (IS_ERR(filp)) {
        int err = (int)PTR_ERR(filp);
        revert_creds(old_cred);
        put_cred(icred);
        return err;
    }

    n = kernel_read(filp, dst, max_len, &pos);
    filp_close(filp, NULL);
    revert_creds(old_cred);
    put_cred(icred);

    if (n < 0)
        return (int)n;
    if (out_read)
        *out_read = (size_t)n;
    return 0;
}

static int rurihv_write_disk_file_sync(const char *path, const void *src, size_t len)
{
    const struct cred *icred, *old_cred;
    struct file *filp;
    loff_t pos = 0;
    ssize_t n;
    int fsync_rc;

    icred = rurihv_get_init_cred_ref();
    if (!icred)
        return -ESRCH;

    old_cred = override_creds(icred);
    filp = filp_open(path, O_WRONLY | O_CREAT | O_TRUNC | O_LARGEFILE, 0600);
    if (IS_ERR(filp)) {
        int err = (int)PTR_ERR(filp);
        revert_creds(old_cred);
        put_cred(icred);
        return err;
    }

    n = kernel_write(filp, src, len, &pos);
    fsync_rc = vfs_fsync(filp, 0);
    filp_close(filp, NULL);
    revert_creds(old_cred);
    put_cred(icred);

    if (n < 0)
        return (int)n;
    if ((size_t)n != len)
        return -EIO;
    return fsync_rc;
}

static void rurihv_read_guard_locked(struct rurihv_boot_guard_disk *out)
{
    size_t got = 0UL;

    memset(out, 0, sizeof(*out));
    if (rurihv_read_disk_file(RURIHV_BOOT_GUARD_PATH, out, sizeof(*out), &got) != 0 ||
        got != sizeof(*out) ||
        out->magic != RURIHV_BOOT_GUARD_MAGIC) {
        memset(out, 0, sizeof(*out));
        out->magic = RURIHV_BOOT_GUARD_MAGIC;
    }
}

static int rurihv_write_guard_locked(const struct rurihv_boot_guard_disk *in)
{
    return rurihv_write_disk_file_sync(RURIHV_BOOT_GUARD_PATH, in, sizeof(*in));
}

static void rurihv_unload_all_el2_mods(void)
{
    __u32 ids[RURIHV_MAX_EL2_MODS];
    __u32 count = 0U, i;

    mutex_lock(&g_drv.lock);
    for (i = 0; i < RURIHV_MAX_EL2_MODS; ++i) {
        if (g_el1_mods[i].active && g_el1_mods[i].mod_id != 0U)
            ids[count++] = g_el1_mods[i].mod_id;
    }
    mutex_unlock(&g_drv.lock);

    for (i = 0; i < count; ++i)
        (void)rurihv_el2_rmmod(ids[i]);
}

static int rurihv_validate_boot_bundle(const u8 *buf, size_t len)
{
    const struct rurihv_boot_bundle_hdr *hdr;
    size_t off;
    __u32 i, ko_cnt = 0U;

    if (!buf || len < sizeof(*hdr) || len > RURIHV_BOOT_BUNDLE_MAX_BYTES)
        return -EINVAL;

    hdr = (const struct rurihv_boot_bundle_hdr *)buf;
    if (hdr->magic != RURIHV_BOOT_BUNDLE_MAGIC || hdr->version != 1U)
        return -EINVAL;
    if (hdr->scope_uid_count > RURIHV_MAX_SCOPE_UIDS ||
        hdr->mod_count > RURIHV_MAX_BUNDLE_ENTRIES)
        return -EINVAL;

    off = sizeof(*hdr);
    for (i = 0; i < hdr->mod_count; ++i) {
        struct rurihv_boot_bundle_entry ent;
        __u32 kind;

        if (len - off < sizeof(ent))
            return -EINVAL;
        memcpy(&ent, buf + off, sizeof(ent));
        off += sizeof(ent);

        ent.mod_name[sizeof(ent.mod_name) - 1] = '\0';
        if (!rurihv_is_safe_mod_id(ent.mod_name))
            return -EINVAL;

        if (len - off < (size_t)ent.image_size)
            return -EINVAL;

        kind = ent.flags & RURIHV_BUNDLE_KIND_MASK;
        if (kind == RURIHV_BUNDLE_KIND_EL2_KO) {
            if (ent.image_size < sizeof(Elf64_Ehdr) ||
                ent.image_size > RURIHV_EL2_MAX_IMAGE_BYTES ||
                ++ko_cnt > RURIHV_MAX_EL2_MODS)
                return -EINVAL;
        } else if (kind == RURIHV_BUNDLE_KIND_SEPOLICY) {
            if (ent.image_size == 0U || ent.image_size > RURIHV_SEPOLICY_MAX_BYTES)
                return -EINVAL;
        } else if (kind == RURIHV_BUNDLE_KIND_USERSPACE) {
            if (ent.image_size > 256U)
                return -EINVAL;
        } else {
            return -EINVAL;
        }
        off += (size_t)ent.image_size;
    }
    if (off != len)
        return -EINVAL;
    return 0;
}

static void rurihv_apply_bundle_sepolicy(const u8 *buf)
{
    const struct rurihv_boot_bundle_hdr *hdr =
        (const struct rurihv_boot_bundle_hdr *)buf;
    size_t off = sizeof(*hdr);
    bool has_userspace = false;
    __u32 i;

    if (hdr->autoload_enabled == 0U || READ_ONCE(g_drv.safe_mode) != 0U)
        return;

    for (i = 0; i < hdr->mod_count; ++i) {
        struct rurihv_boot_bundle_entry ent;
        __u32 kind;

        memcpy(&ent, buf + off, sizeof(ent));
        off += sizeof(ent);
        kind = ent.flags & RURIHV_BUNDLE_KIND_MASK;

        if (kind == RURIHV_BUNDLE_KIND_USERSPACE)
            has_userspace = true;
        else if (kind == RURIHV_BUNDLE_KIND_SEPOLICY)
            (void)rurihv_sepolicy_apply_text((const char *)(buf + off),
                                             (size_t)ent.image_size,
                                             true);
        off += (size_t)ent.image_size;
    }

    if (has_userspace)
        (void)rurihv_sepolicy_apply_text(NULL, 0, true);
}

static long rurihv_sync_boot_bundle(const void __user *ubuf, size_t len)
{
    u8 *kbuf;
    int rc;

    if (!ubuf || len < sizeof(struct rurihv_boot_bundle_hdr) ||
        len > RURIHV_BOOT_BUNDLE_MAX_BYTES)
        return -EINVAL;

    kbuf = (u8 *)vmalloc(len);
    if (!kbuf)
        return -ENOMEM;

    if (copy_from_user(kbuf, ubuf, len)) {
        vfree(kbuf);
        return -EFAULT;
    }

    rc = rurihv_validate_boot_bundle(kbuf, len);
    if (rc == 0) {
        mutex_lock(&g_boot_io_lock);
        rc = rurihv_write_disk_file_sync(RURIHV_BOOT_BUNDLE_PATH, kbuf, len);
        mutex_unlock(&g_boot_io_lock);
        if (rc == 0 && READ_ONCE(g_drv.safe_mode) == 0U)
            rurihv_apply_bundle_sepolicy(kbuf);
    }

    vfree(kbuf);
    return rc;
}

static long rurihv_boot_guard_ctl(unsigned long cmd)
{
    struct rurihv_boot_guard_disk guard;
    long rc = 0;

    mutex_lock(&g_boot_io_lock);
    rurihv_read_guard_locked(&guard);

    switch (cmd) {
    case RURIHV_BOOT_CMD_MARK_OK:
        guard.strike_count = 0U;
        rc = rurihv_write_guard_locked(&guard);
        if (rc == 0) {
            WRITE_ONCE(g_drv.boot_strikes, 0U);
            WRITE_ONCE(g_drv.boot_completed, 1U);
        }
        break;

    case RURIHV_BOOT_CMD_CLEAR_SAFE:
        guard.strike_count = 0U;
        guard.safe_mode_latched = 0U;
        rc = rurihv_write_guard_locked(&guard);
        if (rc == 0) {
            WRITE_ONCE(g_drv.boot_strikes, 0U);
            WRITE_ONCE(g_drv.safe_mode, 0U);
        }
        break;

    case RURIHV_BOOT_CMD_GET_STATE:
        WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
        if (guard.safe_mode_latched != 0U)
            WRITE_ONCE(g_drv.safe_mode, 1U);
        rc = (long)(((READ_ONCE(g_drv.safe_mode) & 0xFFU) << 16) |
                    ((READ_ONCE(g_drv.boot_completed) & 0xFFU) << 8) |
                    (guard.strike_count & 0xFFU));
        break;

    case RURIHV_BOOT_CMD_SIMULATE_STRIKE:
        guard.strike_count++;
        if (guard.strike_count >= RURIHV_BOOT_MAX_STRIKES)
            guard.safe_mode_latched = 1U;
        rc = rurihv_write_guard_locked(&guard);
        if (rc == 0) {
            WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
            if (guard.safe_mode_latched != 0U)
                WRITE_ONCE(g_drv.safe_mode, 1U);
            rc = (long)guard.strike_count;
        }
        break;

    default:
        rc = -EINVAL;
        break;
    }

    mutex_unlock(&g_boot_io_lock);
    return rc;
}

#ifndef MODULE
static bool g_rurihv_de_phase_done;
static __u32 g_rurihv_zygote_starts;
static char g_rurihv_us_mods[RURIHV_MAX_EL2_MODS][64];
static __u32 g_rurihv_us_mod_cnt;

static bool rurihv_is_system_server_alive(void)
{
    struct task_struct *p;
    bool found = false;

    rcu_read_lock();
    for_each_process(p) {
        if (__kuid_val(task_uid(p)) == 1000U &&
            strncmp(p->comm, "system_server", TASK_COMM_LEN) == 0) {
            found = true;
            break;
        }
    }
    rcu_read_unlock();
    return found;
}

static void rurihv_service_stage_work_fn(struct work_struct *work)
{
    char mods[RURIHV_MAX_EL2_MODS][64];
    __u32 cnt, i;

    (void)work;
    if (READ_ONCE(g_drv.safe_mode) != 0U)
        return;

    mutex_lock(&g_boot_io_lock);
    cnt = g_rurihv_us_mod_cnt;
    if (cnt > RURIHV_MAX_EL2_MODS)
        cnt = RURIHV_MAX_EL2_MODS;
    memcpy(mods, g_rurihv_us_mods, (size_t)cnt * sizeof(mods[0]));
    mutex_unlock(&g_boot_io_lock);

    for (i = 0; i < cnt; ++i)
        (void)rurihv_run_module_script(mods[i], "service.sh", true);
}

static void rurihv_boot_health_work_fn(struct work_struct *work)
{
    (void)work;
    if (READ_ONCE(g_drv.boot_completed) != 0U || READ_ONCE(g_drv.safe_mode) != 0U)
        return;
    if (!rurihv_is_system_server_alive())
        return;
    if (rurihv_boot_guard_ctl(RURIHV_BOOT_CMD_MARK_OK) == 0)
        pr_info("rurihv: system_server healthy - boot strike counter reset to 0\n");
}

static DECLARE_DELAYED_WORK(g_rurihv_service_stage_work, rurihv_service_stage_work_fn);
static DECLARE_DELAYED_WORK(g_rurihv_boot_health_work, rurihv_boot_health_work_fn);

/*
 * Phase 1 (DE storage unlocked, prior to primary `zygote` fork):
 * Triggered once on `/system/bin/apexd --snapshotde` (or lazily on the first
 * primary `zygote` exec if `apexd --snapshotde` was skipped).
 *
 * Evaluates the 3-strike Anti-Brick Watchdog FIRST (`vfs_fsync` persisted prior
 * to any `.ko` / `sepolicy.rule` / `post-fs-data.sh` execution).
 */
static void rurihv_run_early_autoload_once(void)
{
    struct rurihv_boot_guard_disk guard;
    const struct rurihv_boot_bundle_hdr *hdr;
    char post_mods[RURIHV_MAX_EL2_MODS][64];
    __u32 post_cnt = 0U;
    u8 *buf = NULL;
    size_t got = 0UL, off;
    __u32 i, loaded = 0U;

    if (!READ_ONCE(g_drv.ready))
        return;

    mutex_lock(&g_boot_io_lock);
    if (g_rurihv_de_phase_done) {
        mutex_unlock(&g_boot_io_lock);
        return;
    }
    g_rurihv_de_phase_done = true;

    rurihv_read_guard_locked(&guard);
    WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
    if (guard.safe_mode_latched != 0U)
        WRITE_ONCE(g_drv.safe_mode, 1U);

    buf = (u8 *)vmalloc(RURIHV_BOOT_BUNDLE_MAX_BYTES);
    if (!buf) {
        mutex_unlock(&g_boot_io_lock);
        return;
    }

    if (rurihv_read_disk_file(RURIHV_BOOT_BUNDLE_PATH,
                              buf,
                              RURIHV_BOOT_BUNDLE_MAX_BYTES,
                              &got) != 0 ||
        rurihv_validate_boot_bundle(buf, got) != 0) {
        mutex_unlock(&g_boot_io_lock);
        vfree(buf);
        return;
    }

    hdr = (const struct rurihv_boot_bundle_hdr *)buf;
    if (hdr->autoload_enabled == 0U || hdr->mod_count == 0U) {
        mutex_unlock(&g_boot_io_lock);
        vfree(buf);
        return;
    }

    if (guard.safe_mode_latched != 0U || guard.strike_count >= RURIHV_BOOT_MAX_STRIKES) {
        guard.safe_mode_latched = 1U;
        (void)rurihv_write_guard_locked(&guard);
        WRITE_ONCE(g_drv.safe_mode, 1U);
        WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
        g_rurihv_us_mod_cnt = 0U;
        mutex_unlock(&g_boot_io_lock);

        rurihv_unload_all_el2_mods();
        pr_warn("rurihv: SAFE MODE engaged (%u/%u consecutive boot failures) - all modules auto-disabled\n",
                guard.strike_count, RURIHV_BOOT_MAX_STRIKES);
        vfree(buf);
        return;
    }

    if (READ_ONCE(g_drv.boot_completed) == 0U) {
        guard.strike_count++;
        guard.last_mod_count = hdr->mod_count;
        (void)rurihv_write_guard_locked(&guard);
        WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
    }
    g_rurihv_us_mod_cnt = 0U;
    mutex_unlock(&g_boot_io_lock);

    mutex_lock(&g_drv.lock);
    if (g_drv.cfg_virt) {
        memset(g_drv.cfg_virt->scope_uids, 0, sizeof(g_drv.cfg_virt->scope_uids));
        if (hdr->scope_enforced != 0U && hdr->scope_uid_count > 0U) {
            memcpy(g_drv.cfg_virt->scope_uids,
                   hdr->scope_uids,
                   (size_t)hdr->scope_uid_count * sizeof(__u32));
            smp_wmb();
            g_drv.cfg_virt->scope_uid_count = hdr->scope_uid_count;
        } else {
            smp_wmb();
            g_drv.cfg_virt->scope_uid_count = 0U;
        }
    }
    mutex_unlock(&g_drv.lock);

    /* 1. Apply enabled modules' sepolicy.rule entries */
    rurihv_apply_bundle_sepolicy(buf);

    /* 2. Load enabled NS-EL2 .ko entries and record user-space companion modules */
    off = sizeof(*hdr);
    for (i = 0; i < hdr->mod_count; ++i) {
        struct rurihv_boot_bundle_entry ent;
        __u32 kind;

        memcpy(&ent, buf + off, sizeof(ent));
        off += sizeof(ent);
        ent.mod_name[sizeof(ent.mod_name) - 1] = '\0';
        kind = ent.flags & RURIHV_BUNDLE_KIND_MASK;

        if (kind == RURIHV_BUNDLE_KIND_EL2_KO) {
            struct rurihv_el2_insmod_req req;
            long irc;

            memset(&req, 0, sizeof(req));
            strscpy(req.mod_name, ent.mod_name, sizeof(req.mod_name));
            req.image_size = ent.image_size;
            req.flags = 0U;

            irc = rurihv_el2_insmod_kernel(&req, buf + off, (size_t)ent.image_size);
            if (irc == 0 || irc == -EEXIST) {
                loaded++;
                pr_info("rurihv: early-boot loaded EL2 module '%s' (id=%u, pages=%u)\n",
                        req.mod_name, req.out_mod_id, req.out_nr_pages);
            } else {
                pr_warn("rurihv: early-boot failed to load '%s': %ld (%s)\n",
                        req.mod_name, irc, req.out_err_msg);
            }
        } else if (kind == RURIHV_BUNDLE_KIND_USERSPACE) {
            if (post_cnt < RURIHV_MAX_EL2_MODS)
                strscpy(post_mods[post_cnt++], ent.mod_name, sizeof(post_mods[0]));
        }

        off += (size_t)ent.image_size;
    }

    WRITE_ONCE(g_drv.early_autoloaded, loaded);
    vfree(buf);

    mutex_lock(&g_boot_io_lock);
    g_rurihv_us_mod_cnt = post_cnt;
    if (post_cnt > 0U)
        memcpy(g_rurihv_us_mods, post_mods, (size_t)post_cnt * sizeof(post_mods[0]));
    mutex_unlock(&g_boot_io_lock);

    /* 3. Execute enabled modules' post-fs-data.sh prior to primary zygote spawn */
    for (i = 0; i < post_cnt; ++i)
        (void)rurihv_run_module_script(post_mods[i], "post-fs-data.sh", true);
}

void rurihv_on_de_ready_exec(void);
void rurihv_on_de_ready_exec(void)
{
    rurihv_run_early_autoload_once();
}

void rurihv_on_primary_zygote_exec(void)
{
    struct rurihv_boot_guard_disk guard;
    __u32 zstart;

    if (!READ_ONCE(g_drv.ready))
        return;

    cancel_delayed_work_sync(&g_rurihv_service_stage_work);
    cancel_delayed_work_sync(&g_rurihv_boot_health_work);

    /* Fallback if apexd --snapshotde did not fire before first zygote start */
    rurihv_run_early_autoload_once();

    mutex_lock(&g_boot_io_lock);
    zstart = ++g_rurihv_zygote_starts;
    if (zstart > 1U && READ_ONCE(g_drv.boot_completed) == 0U &&
        READ_ONCE(g_drv.safe_mode) == 0U) {
        /* User-space zygote crashed and restarted before boot completed! */
        rurihv_read_guard_locked(&guard);
        if (guard.strike_count >= RURIHV_BOOT_MAX_STRIKES) {
            guard.safe_mode_latched = 1U;
            (void)rurihv_write_guard_locked(&guard);
            WRITE_ONCE(g_drv.safe_mode, 1U);
            WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
            g_rurihv_us_mod_cnt = 0U;
            mutex_unlock(&g_boot_io_lock);

            rurihv_unload_all_el2_mods();
            pr_warn("rurihv: SAFE MODE engaged on zygote crash-loop (%u/%u failures) - all modules auto-disabled\n",
                    guard.strike_count, RURIHV_BOOT_MAX_STRIKES);
            return;
        }
        guard.strike_count++;
        (void)rurihv_write_guard_locked(&guard);
        WRITE_ONCE(g_drv.boot_strikes, guard.strike_count);
    }
    mutex_unlock(&g_boot_io_lock);

    if (READ_ONCE(g_drv.safe_mode) == 0U) {
        schedule_delayed_work(&g_rurihv_service_stage_work,
                              msecs_to_jiffies(RURIHV_SERVICE_DELAY_MS));
        schedule_delayed_work(&g_rurihv_boot_health_work,
                              msecs_to_jiffies(RURIHV_AUTO_OK_DELAY_MS));
    }
}
#endif /* !MODULE */

#endif /* RURIHV_DRIVER_BOOT_GUARD_H */
