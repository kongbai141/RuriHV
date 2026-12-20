/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * rurictl.c - Static ARM64 CLI for the RuriHV NS-EL2 Hypervisor Framework
 *
 * Transport: Built-in GKI prctl(0x52555249, subcmd, arg3, arg4, arg5)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../uapi/abi.h"

static long ruri_prctl(unsigned long subcmd,
                       unsigned long a3,
                       unsigned long a4,
                       unsigned long a5)
{
    errno = 0;
    long rc = prctl((int)RURIHV_PRCTL_OPTION, subcmd, a3, a4, a5);
    if (rc == -1 && errno != 0) {
        int err = errno;
        if (err == EINVAL) {
            int fd = open(RURIHV_DEV_PATH, O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                struct rurihv_ioctl_supercall sc;
                memset(&sc, 0, sizeof(sc));
                sc.subcmd = (__u64)subcmd;
                sc.arg3 = (__u64)a3;
                sc.arg4 = (__u64)a4;
                sc.arg5 = (__u64)a5;
                errno = 0;
                int irc = ioctl(fd, RURIHV_IOC_SUPERCALL, &sc);
                int ierr = errno;
                close(fd);
                if (irc == 0)
                    return (long)sc.result;
                return ierr != 0 ? -ierr : (long)sc.result;
            }
        }
        return -err;
    }
    return rc;
}

static uint64_t parse_u64(const char *s)
{
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 0);
    if (errno != 0 || end == s || *end != '\0') {
        fprintf(stderr, "invalid numeric argument: '%s'\n", s);
        exit(2);
    }
    return (uint64_t)v;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

static int cmd_info(void)
{
    struct rurihv_core_info info;
    memset(&info, 0, sizeof(info));
    long rc = ruri_prctl(RURIHV_PR_CORE_INFO, (unsigned long)(uintptr_t)&info, 0, 0);
    if (rc < 0) {
        fprintf(stderr, "RURIHV_PR_CORE_INFO failed: %ld (%s)\n", rc, strerror((int)-rc));
        return 1;
    }
    printf("abi_version    : v%u\n", info.abi_version);
    printf("active_modules : %u\n", info.active_modules);
    printf("donated_pages  : %u (%u KB)\n", info.donated_pages, info.donated_pages * 4U);
    printf("s2_pool        : %u / %u pages\n", info.s2_pool_used, info.s2_pool_total);
    printf("watch_active   : %u\n", info.watch_active);
    printf("watch_pgd_pa   : 0x%012llx\n", (unsigned long long)info.watch_pgd_pa);
    printf("watch_cold_uid : %u\n", info.watch_cold_uid);
    printf("scope_uids     : %u\n", info.scope_uid_count);
    printf("dropped_events : %llu\n", (unsigned long long)info.dropped_events);
    printf("boot_strikes   : %u / %u\n", info.boot_strikes, RURIHV_BOOT_MAX_STRIKES);
    printf("safe_mode      : %u%s\n", info.safe_mode,
           info.safe_mode ? " (AUTO-DISABLED AFTER 3 BOOT FAILURES)" : "");
    printf("early_autoload : %u module(s)\n", info.early_autoloaded);
    printf("boot_completed : %u\n", info.boot_completed);
    return 0;
}

static int cmd_lsmod(void)
{
    struct rurihv_el2_mod_info mods[RURIHV_MAX_EL2_MODS];
    memset(mods, 0, sizeof(mods));
    long n = ruri_prctl(RURIHV_PR_EL2_LSMOD,
                        (unsigned long)(uintptr_t)mods,
                        RURIHV_MAX_EL2_MODS,
                        0);
    if (n < 0) {
        fprintf(stderr, "RURIHV_PR_EL2_LSMOD failed: %ld (%s)\n", n, strerror((int)-n));
        return 1;
    }
    if (n == 0) {
        printf("(no NS-EL2 modules loaded)\n");
        return 0;
    }
    printf("%-4s %-24s %-16s %-6s %-6s %s\n",
           "ID", "NAME", "HYP_VA", "PAGES", "EXEC", "HOOKS");
    for (long i = 0; i < n; ++i) {
        uint32_t hf = mods[i].hook_flags;
        printf("%-4u %-24.63s 0x%014llx %-6u %-6u %s%s%s%s\n",
               mods[i].mod_id,
               mods[i].mod_name,
               (unsigned long long)mods[i].hyp_va,
               mods[i].nr_pages,
               mods[i].exec_pages,
               (hf & RURIHV_MOD_HOOK_TRAP) ? "TRAP " : "",
               (hf & RURIHV_MOD_HOOK_S2_PERM) ? "S2 " : "",
               (hf & RURIHV_MOD_HOOK_CTX_SW) ? "CTX " : "",
               (hf & RURIHV_MOD_HOOK_CALL) ? "CALL" : "");
    }
    return 0;
}

static int cmd_insmod(int argc, char **argv)
{
    if (argc < 1) {
        fprintf(stderr, "usage: rurictl insmod <el2_module.ko> [mod_name]\n");
        return 2;
    }
    const char *path = argv[0];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        perror(path);
        return 1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        perror("fstat");
        close(fd);
        return 1;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        close(fd);
        return 1;
    }
    size_t off = 0;
    while (off < sz) {
        ssize_t n = read(fd, buf + off, sz - off);
        if (n <= 0) {
            perror("read");
            free(buf);
            close(fd);
            return 1;
        }
        off += (size_t)n;
    }
    close(fd);

    struct rurihv_el2_insmod_req req;
    memset(&req, 0, sizeof(req));
    req.image_user_ptr = (uint64_t)(uintptr_t)buf;
    req.image_size = (uint64_t)sz;
    if (argc >= 2) {
        snprintf(req.mod_name, sizeof(req.mod_name), "%s", argv[1]);
    } else {
        const char *base = strrchr(path, '/');
        base = base ? (base + 1) : path;
        snprintf(req.mod_name, sizeof(req.mod_name), "%s", base);
        char *dot = strrchr(req.mod_name, '.');
        if (dot)
            *dot = '\0';
    }

    long rc = ruri_prctl(RURIHV_PR_EL2_INSMOD, (unsigned long)(uintptr_t)&req, 0, 0);
    free(buf);
    if (rc < 0) {
        fprintf(stderr, "EL2 insmod failed: rc=%ld init_rc=%d err='%s'\n",
                rc, req.out_init_rc, req.out_err_msg);
        return 1;
    }
    printf("loaded '%s': mod_id=%u hyp_va=0x%llx pages=%u init_rc=%d\n",
           req.mod_name,
           req.out_mod_id,
           (unsigned long long)req.out_hyp_va,
           req.out_nr_pages,
           req.out_init_rc);
    return 0;
}

static int cmd_rmmod(int argc, char **argv)
{
    if (argc < 1) {
        fprintf(stderr, "usage: rurictl rmmod <mod_id>\n");
        return 2;
    }
    uint32_t mod_id = (uint32_t)parse_u64(argv[0]);
    long rc = ruri_prctl(RURIHV_PR_EL2_RMMOD, (unsigned long)mod_id, 0, 0);
    if (rc < 0) {
        fprintf(stderr, "EL2 rmmod(%u) failed: %ld (%s)\n", mod_id, rc, strerror((int)-rc));
        return 1;
    }
    printf("unloaded mod_id=%u\n", mod_id);
    return 0;
}

static int cmd_call(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: rurictl call <mod_id> <cmd> [arg0] [arg1] [arg2] [arg3] [--aux <hex>]\n");
        return 2;
    }
    struct rurihv_el2_mod_call call;
    memset(&call, 0, sizeof(call));
    call.mod_id = (uint32_t)parse_u64(argv[0]);
    call.cmd = (uint32_t)parse_u64(argv[1]);

    uint8_t aux_buf[4032];
    size_t aux_len = 0;
    int arg_idx = 0;

    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--aux") == 0 && (i + 1) < argc) {
            const char *hex = argv[++i];
            if (hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X'))
                hex += 2;
            size_t hlen = strlen(hex);
            if ((hlen % 2) != 0 || (hlen / 2) > sizeof(aux_buf)) {
                fprintf(stderr, "invalid --aux hex payload (max 4032 bytes)\n");
                return 2;
            }
            aux_len = hlen / 2;
            for (size_t b = 0; b < aux_len; ++b) {
                int hi = hex_nibble(hex[b * 2]);
                int lo = hex_nibble(hex[b * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    fprintf(stderr, "invalid hex character in --aux\n");
                    return 2;
                }
                aux_buf[b] = (uint8_t)((hi << 4) | lo);
            }
            call.aux_user_ptr = (uint64_t)(uintptr_t)aux_buf;
            call.aux_len = (uint32_t)aux_len;
            call.aux_flags = RURIHV_AUX_INOUT;
        } else if (arg_idx < 4) {
            call.args[arg_idx++] = parse_u64(argv[i]);
        }
    }

    long rc = ruri_prctl(RURIHV_PR_EL2_MOD_CALL, (unsigned long)(uintptr_t)&call, 0, 0);
    if (rc < 0) {
        fprintf(stderr, "EL2 mod_call failed: %ld (%s)\n", rc, strerror((int)-rc));
        return 1;
    }
    printf("status=%lld res0=0x%016llx res1=0x%016llx\n",
           (long long)call.status,
           (unsigned long long)call.result[0],
           (unsigned long long)call.result[1]);
    if (aux_len > 0) {
        printf("aux_out (%zu B): ", aux_len);
        for (size_t b = 0; b < aux_len; ++b)
            printf("%02x", aux_buf[b]);
        printf("\n");
    }
    return 0;
}

static int cmd_resolve(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: rurictl resolve <pid> <module.so>\n");
        return 2;
    }
    struct rurihv_mod_query q;
    memset(&q, 0, sizeof(q));
    q.tgid = (uint32_t)parse_u64(argv[0]);
    snprintf(q.module_name, sizeof(q.module_name), "%s", argv[1]);

    long rc = ruri_prctl(RURIHV_PR_RESOLVE_MOD, (unsigned long)(uintptr_t)&q, 0, 0);
    if (rc < 0) {
        fprintf(stderr, "resolve '%s' in pid %u failed: %ld (%s)\n",
                q.module_name, q.tgid, rc, strerror((int)-rc));
        return 1;
    }
    printf("pid=%u module=%s base_gva=0x%016llx\n",
           q.tgid, q.module_name, (unsigned long long)q.base_gva);
    return 0;
}

static int cmd_scope(int argc, char **argv)
{
    if (argc < 1 || strcmp(argv[0], "clear") == 0) {
        long rc = ruri_prctl(RURIHV_PR_SET_SCOPE, 0, 0, 0);
        if (rc < 0) {
            fprintf(stderr, "clear scope failed: %ld (%s)\n", rc, strerror((int)-rc));
            return 1;
        }
        printf("UID scope cleared (unrestricted)\n");
        return 0;
    }
    if ((size_t)argc > RURIHV_MAX_SCOPE_UIDS) {
        fprintf(stderr, "too many UIDs (max %u)\n", RURIHV_MAX_SCOPE_UIDS);
        return 2;
    }
    uint32_t uids[RURIHV_MAX_SCOPE_UIDS];
    for (int i = 0; i < argc; ++i)
        uids[i] = (uint32_t)parse_u64(argv[i]);
    long rc = ruri_prctl(RURIHV_PR_SET_SCOPE,
                         (unsigned long)(uintptr_t)uids,
                         (unsigned long)argc,
                         0);
    if (rc < 0) {
        fprintf(stderr, "set scope failed: %ld (%s)\n", rc, strerror((int)-rc));
        return 1;
    }
    printf("UID scope updated (%d entries)\n", argc);
    return 0;
}

static void print_event(const struct rurihv_event *ev)
{
    printf("[ts=%llu] tag=%u ec=0x%02x tid=0x%llx pc=0x%016llx far=0x%016llx sp=0x%016llx flags=0x%x\n",
           (unsigned long long)ev->timestamp,
           ev->tag,
           ev->esr_ec,
           (unsigned long long)ev->thread_id,
           (unsigned long long)ev->pc,
           (unsigned long long)ev->fault_addr,
           (unsigned long long)ev->sp_el0,
           ev->flags);
}

static int cmd_events(int argc, char **argv)
{
    bool follow = (argc >= 1 && (strcmp(argv[0], "-f") == 0 || strcmp(argv[0], "watch") == 0));
    struct rurihv_event batch[32];
    __u64 dropped = 0;

    do {
        long n = ruri_prctl(RURIHV_PR_DRAIN_EVENTS,
                            (unsigned long)(uintptr_t)batch,
                            32,
                            (unsigned long)(uintptr_t)&dropped);
        if (n < 0) {
            fprintf(stderr, "drain events failed: %ld (%s)\n", n, strerror((int)-n));
            return 1;
        }
        for (long i = 0; i < n; ++i)
            print_event(&batch[i]);
        if (n > 0)
            fflush(stdout);
        if (!follow) {
            if (n == 0)
                printf("(0 pending events, dropped=%llu)\n", (unsigned long long)dropped);
            break;
        }
        if (n == 0)
            (void)ruri_prctl(RURIHV_PR_WAIT_EVENT, 250, 0, 0);
    } while (follow);

    return 0;
}

static int cmd_boot_guard(unsigned long gcmd, const char *label)
{
    long rc = ruri_prctl(RURIHV_PR_BOOT_GUARD, gcmd, 0, 0);
    if (rc < 0) {
        fprintf(stderr, "RURIHV_PR_BOOT_GUARD(%s) failed: %ld (%s)\n",
                label, rc, strerror((int)-rc));
        return 1;
    }
    printf("boot_guard(%s): ok (rc=%ld)\n", label, rc);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
            "rurictl - RuriHV NS-EL2 Hypervisor Framework CLI (prctl 0x52555249)\n"
            "\n"
            "Commands:\n"
            "  info                                                 Show NS-EL2 framework telemetry\n"
            "  lsmod                                                List loaded NS-EL2 modules\n"
            "  insmod <module.ko> [name]                            Load ELF64 ET_REL module into NS-EL2\n"
            "  rmmod <mod_id>                                       Unload NS-EL2 module\n"
            "  call <mod_id> <cmd> [a0] [a1] [a2] [a3] [--aux hex]  Invoke module on_call RPC\n"
            "  resolve <pid> <module.so>                            Resolve user VMA base in kernel\n"
            "  scope <clear | uid1 [uid2 ...]>                      Configure framework UID scope\n"
            "  boot-ok                                              Mark current boot healthy (reset strikes)\n"
            "  clear-safemode                                       Clear latched 3-strike safe mode\n"
            "  simulate-strike                                      Increment boot failure strike counter\n"
            "  events [-f]                                          Drain or follow EL2 ring events\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    const char *sub = argv[1];
    int sub_argc = argc - 2;
    char **sub_argv = argv + 2;

    if (strcmp(sub, "info") == 0)
        return cmd_info();
    if (strcmp(sub, "lsmod") == 0)
        return cmd_lsmod();
    if (strcmp(sub, "insmod") == 0)
        return cmd_insmod(sub_argc, sub_argv);
    if (strcmp(sub, "rmmod") == 0)
        return cmd_rmmod(sub_argc, sub_argv);
    if (strcmp(sub, "call") == 0)
        return cmd_call(sub_argc, sub_argv);
    if (strcmp(sub, "resolve") == 0)
        return cmd_resolve(sub_argc, sub_argv);
    if (strcmp(sub, "scope") == 0)
        return cmd_scope(sub_argc, sub_argv);
    if (strcmp(sub, "boot-ok") == 0)
        return cmd_boot_guard(RURIHV_BOOT_CMD_MARK_OK, "mark_ok");
    if (strcmp(sub, "clear-safemode") == 0)
        return cmd_boot_guard(RURIHV_BOOT_CMD_CLEAR_SAFE, "clear_safe");
    if (strcmp(sub, "simulate-strike") == 0)
        return cmd_boot_guard(RURIHV_BOOT_CMD_SIMULATE_STRIKE, "simulate_strike");
    if (strcmp(sub, "events") == 0)
        return cmd_events(sub_argc, sub_argv);

    usage();
    return 2;
}
