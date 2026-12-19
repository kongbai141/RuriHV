/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RURIHV_KERNEL_INTERNAL_H
#define RURIHV_KERNEL_INTERNAL_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/stddef.h>
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#endif

#ifdef RURIHV_IN_TREE_BUNDLE
#include "uapi/abi.h"
#include "uapi/el2_module.h"
#else
#include "../uapi/abi.h"
#include "../uapi/el2_module.h"
#endif
#include "pkvm_offsets.h"

/*
 * Shared configuration page pinned into NS-EL2 via `ops->pin_shared_mem`.
 * Populated by EL1 (`rurihv_drv.c`) prior to `RURIHV_HVC_OP_BOOTSTRAP` and
 * used for bidirectional framework watch/scope synchronization.
 */
struct rurihv_shared_cfg {
    __u64 magic;
    __s64 hyp_physvirt_offset;
    __u64 kimage_voffset;
    __s64 memstart_addr;
    __u64 page_offset;
    __u64 ring_pa;
    __u64 ring_bytes;
    __u32 ring_slots;
    __u32 s2_xom_supported;
    __u64 aux_buf_pa;
    __u64 s2_pool_pa;
    __u32 s2_pool_pages;
    __u32 s2_pool_used_out;
    __u64 vmid0_pgd_pa;
    __u32 s2_ia_bits;
    __u32 s2_start_level;
    __u8  session_key[32];
    __u64 parked_thread_id;
    __u64 init_task_kva;
    __u64 kimage_start_kva;
    __u64 kimage_end_kva;

    /* Generic EL2 Module -> EL1 Task-Switch Watch & Cross-CPU IPI Sync Bus */
    __u32 watch_sync_seq;
    __u32 watch_active;
    __u32 watch_cold_uid;
    __u32 ipi_sync_req; /* 0 = none, 1 = sync_off (0UL), 2 = sync_on (1UL) */
    __u64 watch_pgd_pa;

    /* Framework Scope Authorization Table (0 entries = unrestricted) */
    __u32 scope_uid_count;
    __u32 scope_reserved;
    __u32 scope_uids[RURIHV_MAX_SCOPE_UIDS];
};

#define RURIHV_CFG_MAGIC             0x5255524948563032ULL
#define RURIHV_HVC_OP_BOOTSTRAP      1UL
#define RURIHV_HVC_OP_CORE_QUERY     2UL
#define RURIHV_HVC_OP_CPU_SYNC       3UL
#define RURIHV_HVC_OP_TEARDOWN       4UL
#define RURIHV_HVC_OP_CTX_SWITCH     5UL
#define RURIHV_HVC_OP_MOD_ALLOC      6UL
#define RURIHV_HVC_OP_MOD_QUERY_SYM  7UL
#define RURIHV_HVC_OP_MOD_MAP_PAGE   8UL
#define RURIHV_HVC_OP_MOD_FINALIZE   9UL
#define RURIHV_HVC_OP_MOD_EXIT       10UL
#define RURIHV_HVC_OP_MOD_UNMAP_PAGE 11UL
#define RURIHV_HVC_OP_MOD_CALL       12UL

#define RURIHV_EL2_PROT_EXEC 0U
#define RURIHV_EL2_PROT_RO   1U
#define RURIHV_EL2_PROT_RW   2U

#define RURIHV_EL2_SYM_MODULE_OPS 1U
#define RURIHV_EL2_SYM_MEMCPY     2U
#define RURIHV_EL2_SYM_MEMSET     3U
#define RURIHV_EL2_SYM_MEMCMP     4U
#define RURIHV_EL2_SYM_MEMMOVE    5U

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__KERNEL__)
_Static_assert(sizeof(struct user_pt_regs) == 272, "user_pt_regs size mismatch");
_Static_assert(sizeof(struct rurihv_shared_cfg) <= 4096, "rurihv_shared_cfg exceeds 4KB page");
#endif

#endif /* RURIHV_KERNEL_INTERNAL_H */
