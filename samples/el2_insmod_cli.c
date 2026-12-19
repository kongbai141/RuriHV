// SPDX-License-Identifier: GPL-2.0-only
/*
 * RuriHV NS-EL2 Dynamic Module CLI (`samples/el2_insmod_cli.c`).
 *
 * Usage:
 *   ./el2_insmod_cli core
 *   ./el2_insmod_cli insmod <path.ko> [mod_name]
 *   ./el2_insmod_cli lsmod
 *   ./el2_insmod_cli call <mod_id> <cmd> [arg0_hex]
 *   ./el2_insmod_cli rmmod <mod_id>
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../uapi/abi.h"

static int init_session_if_needed(void)
{
    struct rurihv_core_info info;
    __u8 key[32];
    int fd;

    if (prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_CORE_INFO,
              (unsigned long)&info, 0UL, 0UL) >= 0)
        return 0;

    memset(key, 0x5A, sizeof(key));
    fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        (void)read(fd, key, sizeof(key));
        close(fd);
    }
    if (prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_INIT_KEY,
              (unsigned long)key, 0UL, 0UL) < 0)
        return -errno;
    return 0;
}

static int cmd_core(void)
{
    struct rurihv_core_info info;

    memset(&info, 0, sizeof(info));
    if (prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_CORE_INFO,
              (unsigned long)&info, 0UL, 0UL) < 0) {
        perror("EL2 core_info");
        return 1;
    }
    printf("RuriHV NS-EL2 Framework Core (ABI v%u)\n", info.abi_version);
    printf("  Active EL2 Modules : %u (%u donated 4KB pages)\n",
           info.active_modules, info.donated_pages);
    printf("  Stage-2 Linear Pool: %u / %u pages\n",
           info.s2_pool_used, info.s2_pool_total);
    printf("  Context Watch Bus  : %s (PGD=0x%llx, cold_uid=%u)\n",
           info.watch_active ? "ACTIVE" : "IDLE",
           (unsigned long long)info.watch_pgd_pa,
           info.watch_cold_uid);
    printf("  Scope UID Whitelist: %u UIDs%s\n",
           info.scope_uid_count,
           info.scope_uid_count ? " (enforced)" : " (unrestricted)");
    printf("  Dropped Ring Events: %llu\n",
           (unsigned long long)info.dropped_events);
    return 0;
}

static int cmd_insmod(const char *path, const char *opt_name)
{
    struct stat st;
    int fd;
    unsigned char *buf;
    ssize_t nread;
    struct rurihv_el2_insmod_req req;
    const char *base;
    int rc;

    if (stat(path, &st) < 0 || st.st_size <= 0) {
        perror("stat");
        return 1;
    }
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror("open");
        return 1;
    }
    buf = (unsigned char *)malloc((size_t)st.st_size);
    if (!buf) {
        close(fd);
        return 1;
    }
    nread = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (nread != st.st_size) {
        free(buf);
        fprintf(stderr, "short read\n");
        return 1;
    }

    memset(&req, 0, sizeof(req));
    req.image_user_ptr = (__u64)(uintptr_t)buf;
    req.image_size = (__u64)st.st_size;
    base = opt_name ? opt_name : strrchr(path, '/');
    base = (opt_name || !base) ? (opt_name ? opt_name : path) : (base + 1);
    snprintf(req.mod_name, sizeof(req.mod_name), "%s", base);
    {
        char *dot = strstr(req.mod_name, ".ko");
        if (dot && dot[3] == '\0')
            *dot = '\0';
    }

    rc = prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_EL2_INSMOD,
               (unsigned long)&req, 0UL, 0UL);
    free(buf);
    if (rc < 0) {
        fprintf(stderr, "[FAIL] EL2 insmod failed: errno=%d init_rc=%d msg=\"%s\"\n",
                errno, (int)req.out_init_rc, req.out_err_msg);
        return 1;
    }
    printf("[OK] EL2 module loaded: id=%u name=\"%s\" hyp_va=0x%llx pages=%u init_rc=%d\n",
           req.out_mod_id, req.mod_name, (unsigned long long)req.out_hyp_va,
           req.out_nr_pages, (int)req.out_init_rc);
    return 0;
}

static int cmd_lsmod(void)
{
    struct rurihv_el2_mod_info list[RURIHV_MAX_EL2_MODS];
    int count = prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_EL2_LSMOD,
                      (unsigned long)list, (unsigned long)RURIHV_MAX_EL2_MODS, 0UL);
    int i;

    if (count < 0) {
        perror("EL2 lsmod");
        return 1;
    }
    printf("Active NS-EL2 modules: %d\n", count);
    for (i = 0; i < count && i < (int)RURIHV_MAX_EL2_MODS; ++i) {
        printf("  #%u  %-20s  hyp_va=0x%llx  init=0x%llx  pages=%u (exec=%u)  hooks=0x%x\n",
               list[i].mod_id,
               list[i].mod_name,
               (unsigned long long)list[i].hyp_va,
               (unsigned long long)list[i].init_hyp_va,
               list[i].nr_pages,
               list[i].exec_pages,
               list[i].hook_flags);
    }
    return 0;
}

static int cmd_call(__u32 mod_id, __u32 cmd, __u64 arg0)
{
    struct rurihv_el2_mod_call call;

    memset(&call, 0, sizeof(call));
    call.mod_id = mod_id;
    call.cmd = cmd;
    call.args[0] = arg0;
    if (prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_EL2_MOD_CALL,
              (unsigned long)&call, 0UL, 0UL) < 0) {
        perror("EL2 mod_call");
        return 1;
    }
    printf("[OK] EL2 mod_call(#%u, cmd=%u, arg0=0x%llx) -> status=%lld result[0]=0x%llx result[1]=0x%llx\n",
           mod_id, cmd, (unsigned long long)arg0,
           (long long)call.status,
           (unsigned long long)call.result[0],
           (unsigned long long)call.result[1]);
    return 0;
}

static int cmd_rmmod(__u32 mod_id)
{
    if (prctl((int)RURIHV_PRCTL_OPTION, RURIHV_PR_EL2_RMMOD,
              (unsigned long)mod_id, 0UL, 0UL) < 0) {
        perror("EL2 rmmod");
        return 1;
    }
    printf("[OK] Unloaded EL2 module #%u\n", mod_id);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "Usage:\n"
                "  %s core\n"
                "  %s insmod <path.ko> [name]\n"
                "  %s lsmod\n"
                "  %s call <mod_id> <cmd> [arg0_hex]\n"
                "  %s rmmod <mod_id>\n",
                argv[0], argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    if (init_session_if_needed() != 0) {
        fprintf(stderr, "Failed to bind RuriHV prctl session\n");
        return 1;
    }
    if (strcmp(argv[1], "core") == 0)
        return cmd_core();
    if (strcmp(argv[1], "insmod") == 0 && argc >= 3)
        return cmd_insmod(argv[2], argc >= 4 ? argv[3] : NULL);
    if (strcmp(argv[1], "lsmod") == 0)
        return cmd_lsmod();
    if (strcmp(argv[1], "call") == 0 && argc >= 4) {
        __u32 id = (__u32)strtoul(argv[2], NULL, 0);
        __u32 cmd = (__u32)strtoul(argv[3], NULL, 0);
        __u64 a0 = argc >= 5 ? (__u64)strtoull(argv[4], NULL, 0) : 0ULL;
        return cmd_call(id, cmd, a0);
    }
    if (strcmp(argv[1], "rmmod") == 0 && argc >= 3)
        return cmd_rmmod((__u32)strtoul(argv[2], NULL, 0));

    fprintf(stderr, "Invalid arguments\n");
    return 1;
}
