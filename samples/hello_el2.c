// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sample standalone NS-EL2 extension module (`samples/hello_el2.c`).
 *
 * Build with Clang:
 *   clang -target aarch64-linux-gnu -O2 -Wall -Wextra \
 *     -ffreestanding -fno-builtin -fno-pic -mcmodel=small \
 *     -mgeneral-regs-only -mbranch-protection=standard -fno-stack-protector \
 *     -I../uapi -c hello_el2.c -o hello_el2.ko
 */

#include "el2_module.h"

static const struct rurihv_el2_mod_api *g_api;
static __u64 g_call_count;
static __u32 g_init_el;
static __u32 g_init_cpu;

static inline __u32 read_current_el(void)
{
    __u64 el = 0;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    return (__u32)((el >> 2) & 0x3ULL);
}

static __s64 hello_el2_on_call(__u32 cmd,
                               const __u64 args[4],
                               __u64 out_result[2],
                               __u8 *aux_buf,
                               __u32 aux_len)
{
    __u32 cur_el = read_current_el();
    __u32 cpu = g_api ? g_api->smp_processor_id() : 0U;

    (void)aux_buf;
    (void)aux_len;

    g_call_count++;
    switch (cmd) {
    case 0U: /* Query runtime EL2 state */
        out_result[0] = ((__u64)cur_el << 32) | (__u64)cpu;
        out_result[1] = g_call_count;
        return 0;
    case 1U: /* Echo arithmetic verification in EL2 */
        out_result[0] = args[0] ^ 0x5255524948560002ULL;
        out_result[1] = ((__u64)g_init_el << 32) | (__u64)g_init_cpu;
        return (__s64)cur_el;
    default:
        return -22;
    }
}

int el2_mod_init(const struct pkvm_module_ops *ops, const struct rurihv_el2_mod_api *api)
{
    (void)ops;
    if (!api || api->abi_version != RURIHV_EL2_MOD_ABI_VERSION)
        return -22;

    g_init_el = read_current_el();
    if (g_init_el != 2U)
        return -1;

    g_api = api;
    g_init_cpu = api->smp_processor_id();
    g_call_count = 0ULL;
    return api->register_call_hook(api->mod_id, hello_el2_on_call);
}

void el2_mod_exit(void)
{
    if (g_api)
        g_api->unregister_call_hook(g_api->mod_id);
    g_api = (const struct rurihv_el2_mod_api *)0;
}
