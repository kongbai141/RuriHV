/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * RuriHV Built-In Module SELinux Rule Applier & Companion Runner Domain
 * (`kernel/rurihv_sepolicy.h`, included by `kernel/rurihv_boot_guard.h`).
 *
 * Parses standard module `sepolicy.rule` files (`type`, `typeattribute`,
 * `permissive`, `allow`, `dontaudit`) directly into the live GKI 6.18
 * `selinux_state.policy` under `policy_mutex` + RCU synchronization, so
 * RuriHV modules with user-space companion daemons (e.g. RuriZygisk,
 * RuriLSPosed) run natively without KernelSU / Magisk / `/data/adb`.
 *
 * Inactive when Safe Mode is latched or when no enabled module uses
 * `sepolicy.rule` or user-space companion scripts.
 */
#ifndef RURIHV_DRIVER_SEPOLICY_H
#define RURIHV_DRIVER_SEPOLICY_H

#if !defined(MODULE) && defined(CONFIG_SECURITY_SELINUX)

#include <linux/cred.h>
#include <linux/ctype.h>
#include <linux/kmod.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "avc.h"
#include "avc_ss.h"
#include "objsec.h"
#include "security.h"
#include "ss/avtab.h"
#include "ss/constraint.h"
#include "ss/ebitmap.h"
#include "ss/hashtab.h"
#include "ss/policydb.h"
#include "ss/services.h"
#include "ss/symtab.h"

#define RURIHV_SEP_MAX_SET  16
#define RURIHV_SEP_MAX_ARGS 8

struct rurihv_tok_set {
    int count;
    char *items[RURIHV_SEP_MAX_SET];
};

static bool g_rurihv_companion_ready;

static struct avtab_node *rurihv_sep_get_avtab_node(struct policydb *db,
                                                    struct avtab_key *key)
{
    struct avtab_node *node = avtab_search_node(&db->te_avtab, key);

    if (!node) {
        struct avtab_datum avdatum = {};
        avdatum.u.data = (key->specified == AVTAB_AUDITDENY) ? ~0U : 0U;
        node = avtab_insert_nonunique(&db->te_avtab, key, &avdatum);
    }
    return node;
}

static bool rurihv_sep_add_rule_raw(struct policydb *db,
                                    struct type_datum *src,
                                    struct type_datum *tgt,
                                    struct class_datum *cls,
                                    struct perm_datum *perm,
                                    u16 effect,
                                    bool invert)
{
    struct hashtab_node *hnode;
    u32 b;

    if (!src) {
        for (b = 0; b < db->p_types.table.size; ++b) {
            for (hnode = db->p_types.table.htable[b]; hnode; hnode = hnode->next) {
                struct type_datum *td = (struct type_datum *)hnode->datum;
                if (td && td->attribute)
                    rurihv_sep_add_rule_raw(db, td, tgt, cls, perm, effect, invert);
            }
        }
        return true;
    }
    if (!tgt) {
        for (b = 0; b < db->p_types.table.size; ++b) {
            for (hnode = db->p_types.table.htable[b]; hnode; hnode = hnode->next) {
                struct type_datum *td = (struct type_datum *)hnode->datum;
                if (td && td->attribute)
                    rurihv_sep_add_rule_raw(db, src, td, cls, perm, effect, invert);
            }
        }
        return true;
    }
    if (!cls) {
        for (b = 0; b < db->p_classes.table.size; ++b) {
            for (hnode = db->p_classes.table.htable[b]; hnode; hnode = hnode->next) {
                struct class_datum *cd = (struct class_datum *)hnode->datum;
                if (cd)
                    rurihv_sep_add_rule_raw(db, src, tgt, cd, perm, effect, invert);
            }
        }
        return true;
    }

    {
        struct avtab_key key = {
            .source_type = (u16)src->value,
            .target_type = (u16)tgt->value,
            .target_class = (u16)cls->value,
            .specified = effect,
        };
        struct avtab_node *node = rurihv_sep_get_avtab_node(db, &key);
        if (!node)
            return false;

        if (invert) {
            if (perm)
                node->datum.u.data &= ~(1U << (perm->value - 1));
            else
                node->datum.u.data = 0U;
        } else {
            if (perm)
                node->datum.u.data |= (1U << (perm->value - 1));
            else
                node->datum.u.data = ~0U;
        }
    }
    return true;
}

static bool rurihv_sep_add_rule_one(struct policydb *db,
                                    const char *s,
                                    const char *t,
                                    const char *c,
                                    const char *p,
                                    u16 effect,
                                    bool invert)
{
    struct type_datum *src = NULL, *tgt = NULL;
    struct class_datum *cls = NULL;
    struct perm_datum *perm = NULL;

    if (s && strcmp(s, "*") != 0) {
        src = (struct type_datum *)symtab_search(&db->p_types, s);
        if (!src)
            return false;
    }
    if (t && strcmp(t, "*") != 0) {
        tgt = (struct type_datum *)symtab_search(&db->p_types, t);
        if (!tgt)
            return false;
    }
    if (c && strcmp(c, "*") != 0) {
        cls = (struct class_datum *)symtab_search(&db->p_classes, c);
        if (!cls)
            return false;
    }
    if (p && strcmp(p, "*") != 0) {
        if (!cls)
            return false;
        perm = (struct perm_datum *)symtab_search(&cls->permissions, p);
        if (!perm && cls->comdatum)
            perm = (struct perm_datum *)symtab_search(&cls->comdatum->permissions, p);
        if (!perm)
            return false;
    }
    return rurihv_sep_add_rule_raw(db, src, tgt, cls, perm, effect, invert);
}

static void rurihv_sep_attach_attr(struct policydb *db,
                                   struct type_datum *type,
                                   struct type_datum *attr)
{
    struct hashtab_node *node;
    struct constraint_node *n;
    struct constraint_expr *e;
    u32 b;

    if (!type || !attr || !attr->attribute)
        return;

    (void)ebitmap_set_bit(&db->type_attr_map_array[type->value - 1],
                          attr->value - 1, 1);

    for (b = 0; b < db->p_classes.table.size; ++b) {
        for (node = db->p_classes.table.htable[b]; node; node = node->next) {
            struct class_datum *cls = (struct class_datum *)node->datum;
            if (!cls)
                continue;
            for (n = cls->constraints; n; n = n->next) {
                for (e = n->expr; e; e = e->next) {
                    if (e->expr_type == CEXPR_NAMES &&
                        e->type_names &&
                        ebitmap_get_bit(&e->type_names->types, attr->value - 1)) {
                        (void)ebitmap_set_bit(&e->names, type->value - 1, 1);
                    }
                }
            }
            for (n = cls->validatetrans; n; n = n->next) {
                for (e = n->expr; e; e = e->next) {
                    if (e->expr_type == CEXPR_NAMES &&
                        e->type_names &&
                        ebitmap_get_bit(&e->type_names->types, attr->value - 1)) {
                        (void)ebitmap_set_bit(&e->names, type->value - 1, 1);
                    }
                }
            }
        }
    }
}

static bool rurihv_sep_add_type(struct policydb *db, const char *type_name, bool is_attr)
{
    struct type_datum *type;
    struct ebitmap *old_map, *new_map;
    struct type_datum **old_v2s, **new_v2s;
    char **old_v2n, **new_v2n;
    char *key;
    u32 old_cnt, value, i;

    type = (struct type_datum *)symtab_search(&db->p_types, type_name);
    if (type)
        return true;

    old_cnt = db->p_types.nprim;
    value = old_cnt + 1U;

    type = kzalloc(sizeof(*type), GFP_KERNEL);
    key = kstrdup(type_name, GFP_KERNEL);
    new_map = kvmalloc_array(value, sizeof(*new_map), GFP_KERNEL | __GFP_ZERO);
    new_v2s = kvmalloc_array(value, sizeof(*new_v2s), GFP_KERNEL | __GFP_ZERO);
    new_v2n = kvmalloc_array(value, sizeof(*new_v2n), GFP_KERNEL | __GFP_ZERO);
    if (!type || !key || !new_map || !new_v2s || !new_v2n) {
        kfree(type);
        kfree(key);
        kvfree(new_map);
        kvfree(new_v2s);
        kvfree(new_v2n);
        return false;
    }

    type->primary = 1;
    type->value = value;
    type->attribute = is_attr ? 1 : 0;

    if (old_cnt > 0U) {
        memcpy(new_map, db->type_attr_map_array, old_cnt * sizeof(*new_map));
        memcpy(new_v2s, db->type_val_to_struct, old_cnt * sizeof(*new_v2s));
        memcpy(new_v2n, db->sym_val_to_name[SYM_TYPES], old_cnt * sizeof(*new_v2n));
    }
    ebitmap_init(&new_map[value - 1U]);
    (void)ebitmap_set_bit(&new_map[value - 1U], value - 1U, 1);
    new_v2s[value - 1U] = type;
    new_v2n[value - 1U] = key;

    if (symtab_insert(&db->p_types, key, type) != 0) {
        ebitmap_destroy(&new_map[value - 1U]);
        kfree(type);
        kfree(key);
        kvfree(new_map);
        kvfree(new_v2s);
        kvfree(new_v2n);
        return false;
    }

    old_map = db->type_attr_map_array;
    old_v2s = db->type_val_to_struct;
    old_v2n = db->sym_val_to_name[SYM_TYPES];

    rcu_assign_pointer(db->type_attr_map_array, new_map);
    rcu_assign_pointer(db->type_val_to_struct, new_v2s);
    rcu_assign_pointer(db->sym_val_to_name[SYM_TYPES], new_v2n);
    db->p_types.nprim = value;

    for (i = 0; i < db->p_roles.nprim; ++i) {
        if (db->role_val_to_struct[i])
            (void)ebitmap_set_bit(&db->role_val_to_struct[i]->types, value - 1U, 1);
    }

    synchronize_rcu();
    kvfree(old_map);
    kvfree(old_v2s);
    kvfree(old_v2n);
    return true;
}

static bool rurihv_sep_parse_arg(char **cursor, struct rurihv_tok_set *out)
{
    char *p = *cursor;

    out->count = 0;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (!*p) {
        *cursor = p;
        return false;
    }

    if (*p == '{') {
        p++;
        while (*p) {
            char *start;
            while (*p && (isspace((unsigned char)*p) || *p == ','))
                p++;
            if (*p == '}') {
                p++;
                break;
            }
            if (!*p)
                break;
            start = p;
            while (*p && !isspace((unsigned char)*p) && *p != '}' && *p != ',')
                p++;
            if (*p == '}') {
                *p++ = '\0';
                if (out->count < RURIHV_SEP_MAX_SET)
                    out->items[out->count++] = start;
                break;
            }
            if (*p)
                *p++ = '\0';
            if (out->count < RURIHV_SEP_MAX_SET)
                out->items[out->count++] = start;
        }
    } else {
        char *start = p;
        while (*p && !isspace((unsigned char)*p) && *p != ',')
            p++;
        if (*p)
            *p++ = '\0';
        out->items[out->count++] = start;
    }

    *cursor = p;
    return out->count > 0;
}

static noinline void rurihv_sep_exec_stmt(struct policydb *db, char *line)
{
    struct rurihv_tok_set args[RURIHV_SEP_MAX_ARGS];
    int argc = 0, i, j, k, m;
    char *hash = strchr(line, '#');
    char *cur = line;
    const char *op;

    if (hash)
        *hash = '\0';

    while (argc < RURIHV_SEP_MAX_ARGS && rurihv_sep_parse_arg(&cur, &args[argc]))
        argc++;

    if (argc < 2 || args[0].count != 1)
        return;

    op = args[0].items[0];
    if (strcmp(op, "type") == 0) {
        const char *tname = args[1].items[0];
        struct type_datum *td;
        if (!rurihv_sep_add_type(db, tname, false))
            return;
        td = (struct type_datum *)symtab_search(&db->p_types, tname);
        for (i = 2; i < argc && td; ++i) {
            for (j = 0; j < args[i].count; ++j) {
                struct type_datum *ad =
                    (struct type_datum *)symtab_search(&db->p_types, args[i].items[j]);
                if (ad)
                    rurihv_sep_attach_attr(db, td, ad);
            }
        }
    } else if (strcmp(op, "attribute") == 0) {
        (void)rurihv_sep_add_type(db, args[1].items[0], true);
    } else if (strcmp(op, "typeattribute") == 0 && argc >= 3) {
        for (i = 0; i < args[1].count; ++i) {
            struct type_datum *td =
                (struct type_datum *)symtab_search(&db->p_types, args[1].items[i]);
            if (!td)
                continue;
            for (j = 2; j < argc; ++j) {
                for (k = 0; k < args[j].count; ++k) {
                    struct type_datum *ad =
                        (struct type_datum *)symtab_search(&db->p_types, args[j].items[k]);
                    if (ad)
                        rurihv_sep_attach_attr(db, td, ad);
                }
            }
        }
    } else if (strcmp(op, "permissive") == 0) {
        for (i = 0; i < args[1].count; ++i) {
            struct type_datum *td =
                (struct type_datum *)symtab_search(&db->p_types, args[1].items[i]);
            if (td)
                (void)ebitmap_set_bit(&db->permissive_map, td->value, 1);
        }
    } else if ((strcmp(op, "allow") == 0 || strcmp(op, "dontaudit") == 0) && argc >= 5) {
        u16 effect = (strcmp(op, "allow") == 0) ? AVTAB_ALLOWED : AVTAB_AUDITDENY;
        bool inv = (strcmp(op, "dontaudit") == 0);
        for (i = 0; i < args[1].count; ++i) {
            for (j = 0; j < args[2].count; ++j) {
                for (k = 0; k < args[3].count; ++k) {
                    for (m = 0; m < args[4].count; ++m) {
                        (void)rurihv_sep_add_rule_one(db,
                                                      args[1].items[i],
                                                      args[2].items[j],
                                                      args[3].items[k],
                                                      args[4].items[m],
                                                      effect,
                                                      inv);
                    }
                }
            }
        }
    }
}

static void rurihv_sepolicy_ensure_companion_locked(struct policydb *db)
{
    struct type_datum *su_td;

    if (g_rurihv_companion_ready)
        return;

    su_td = (struct type_datum *)symtab_search(&db->p_types, "su");
    if (!su_td) {
        if (!rurihv_sep_add_type(db, "su", false))
            return;
        su_td = (struct type_datum *)symtab_search(&db->p_types, "su");
    }
    if (!su_td)
        return;

    {
        struct type_datum *dom = (struct type_datum *)symtab_search(&db->p_types, "domain");
        struct type_datum *mls = (struct type_datum *)symtab_search(&db->p_types, "mlstrustedsubject");
        struct type_datum *mlsobj = (struct type_datum *)symtab_search(&db->p_types, "mlstrustedobject");
        if (dom)
            rurihv_sep_attach_attr(db, su_td, dom);
        if (mls)
            rurihv_sep_attach_attr(db, su_td, mls);
        if (mlsobj)
            rurihv_sep_attach_attr(db, su_td, mlsobj);
    }

    (void)ebitmap_set_bit(&db->permissive_map, su_td->value, 1);

    (void)rurihv_sep_add_rule_one(db, "su", "*", "*", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "fd", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "binder", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "memfd_file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "dir", "search", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "lnk_file", "read", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "fifo_file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "unix_stream_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "unix_dgram_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "*", "su", "process", "getattr", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "zygote", "su", "unix_stream_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "system_server", "su", "unix_stream_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "zygote", "su", "unix_dgram_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "system_server", "su", "unix_dgram_socket", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "zygote", "su", "memfd_file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "system_server", "su", "memfd_file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "zygote", "app_data_file", "dir", "search", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "zygote", "app_data_file", "file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "system_server", "app_data_file", "dir", "search", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "system_server", "app_data_file", "file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "dex2oat", "app_data_file", "dir", "search", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "dex2oat", "app_data_file", "file", "*", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "installd", "app_data_file", "dir", "search", AVTAB_ALLOWED, false);
    (void)rurihv_sep_add_rule_one(db, "installd", "app_data_file", "file", "*", AVTAB_ALLOWED, false);

    g_rurihv_companion_ready = true;
}

static int rurihv_sepolicy_apply_text(const char *rules_buf, size_t rules_len, bool need_companion)
{
    struct selinux_policy *pol;
    char *copy = NULL, *p, *stmt;

    if (!selinux_initialized())
        return -EAGAIN;

    if (rules_buf && rules_len > 0UL) {
        copy = kvmalloc(rules_len + 1UL, GFP_KERNEL);
        if (!copy)
            return -ENOMEM;
        memcpy(copy, rules_buf, rules_len);
        copy[rules_len] = '\0';
    } else if (!need_companion) {
        return 0;
    }

    mutex_lock(&selinux_state.policy_mutex);
    pol = rcu_dereference_protected(selinux_state.policy,
                                    lockdep_is_held(&selinux_state.policy_mutex));
    if (!pol) {
        mutex_unlock(&selinux_state.policy_mutex);
        kvfree(copy);
        return -ENOENT;
    }

    if (need_companion)
        rurihv_sepolicy_ensure_companion_locked(&pol->policydb);

    if (copy) {
        p = copy;
        while (p && *p) {
            char *nl = strpbrk(p, "\r\n;");
            stmt = p;
            if (nl) {
                *nl = '\0';
                p = nl + 1;
            } else {
                p = NULL;
            }
            rurihv_sep_exec_stmt(&pol->policydb, stmt);
        }
    }

    mutex_unlock(&selinux_state.policy_mutex);
    (void)avc_ss_reset(0);
    kvfree(copy);
    return 0;
}

static int rurihv_umh_companion_init(struct subprocess_info *info, struct cred *new_cred)
{
    u32 sid = 0U;

    (void)info;
    new_cred->uid = GLOBAL_ROOT_UID;
    new_cred->gid = GLOBAL_ROOT_GID;
    new_cred->suid = GLOBAL_ROOT_UID;
    new_cred->sgid = GLOBAL_ROOT_GID;
    new_cred->euid = GLOBAL_ROOT_UID;
    new_cred->egid = GLOBAL_ROOT_GID;
    new_cred->fsuid = GLOBAL_ROOT_UID;
    new_cred->fsgid = GLOBAL_ROOT_GID;
    new_cred->cap_inheritable = CAP_FULL_SET;
    new_cred->cap_permitted = CAP_FULL_SET;
    new_cred->cap_effective = CAP_FULL_SET;
    new_cred->cap_bset = CAP_FULL_SET;
    new_cred->cap_ambient = CAP_FULL_SET;

    if (security_secctx_to_secid("u:r:su:s0", 9, &sid) == 0 && sid != 0U) {
        struct cred_security_struct *crsec = selinux_cred(new_cred);
        crsec->osid = sid;
        crsec->sid = sid;
        crsec->exec_sid = 0U;
        crsec->create_sid = 0U;
        crsec->keycreate_sid = 0U;
        crsec->sockcreate_sid = 0U;
    }
    return 0;
}

struct rurihv_umh_ctx {
    char script_path[224];
    char env_mod[96];
    char *argv[6];
    char *envp[7];
};

static void rurihv_umh_companion_cleanup(struct subprocess_info *info)
{
    kfree(info->data);
}

static int rurihv_run_module_script(const char *mod_id, const char *script_name, bool wait_proc)
{
    struct rurihv_umh_ctx *ctx;
    struct subprocess_info *sub_info;

    ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
    if (!ctx)
        return -ENOMEM;

    snprintf(ctx->script_path, sizeof(ctx->script_path),
             "/data/user_de/0/io.rurihv.manager/files/modules/%s/%s",
             mod_id, script_name);
    snprintf(ctx->env_mod, sizeof(ctx->env_mod), "RURIHV_MODULE=%s", mod_id);

    (void)rurihv_sepolicy_apply_text(NULL, 0, true);

    ctx->argv[0] = "/system/bin/sh";
    ctx->argv[1] = "-c";
    ctx->argv[2] =
        "[ -f \"$1\" ] || exit 0; "
        "for rc in /init.environ.rc /data/system/environ/classpath; do "
        "[ -r \"$rc\" ] || continue; "
        "while read -r kw k v; do "
        "[ \"$kw\" = \"export\" ] && [ -n \"$k\" ] && export \"$k=$v\"; "
        "done < \"$rc\"; "
        "done; "
        "exec /system/bin/sh \"$1\"";
    ctx->argv[3] = "sh";
    ctx->argv[4] = ctx->script_path;
    ctx->argv[5] = NULL;

    ctx->envp[0] = "HOME=/";
    ctx->envp[1] = "PATH=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/apex/com.android.virt/bin:/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin";
    ctx->envp[2] = "ASH_STANDALONE=1";
    ctx->envp[3] = "RURIHV=true";
    ctx->envp[4] = "RURIHV_VER=10000";
    ctx->envp[5] = ctx->env_mod;
    ctx->envp[6] = NULL;

    sub_info = call_usermodehelper_setup(ctx->argv[0], ctx->argv, ctx->envp, GFP_KERNEL,
                                         rurihv_umh_companion_init,
                                         rurihv_umh_companion_cleanup, ctx);
    if (!sub_info) {
        kfree(ctx);
        return -ENOMEM;
    }

    /* Android GKI sets CONFIG_STATIC_USERMODEHELPER_PATH="", which zeroes sub_info->path */
    sub_info->path = ctx->argv[0];

    pr_info("rurihv: running module '%s' stage '%s' (wait=%d)\n",
            mod_id, script_name, wait_proc ? 1 : 0);
    return call_usermodehelper_exec(sub_info, wait_proc ? UMH_WAIT_PROC : UMH_NO_WAIT);
}

#else /* MODULE || !CONFIG_SECURITY_SELINUX */

static inline int rurihv_sepolicy_apply_text(const char *rules_buf,
                                             size_t rules_len,
                                             bool need_companion)
{
    (void)rules_buf;
    (void)rules_len;
    (void)need_companion;
    return 0;
}

static inline int rurihv_run_module_script(const char *mod_id,
                                           const char *script_name,
                                           bool wait_proc)
{
    (void)mod_id;
    (void)script_name;
    (void)wait_proc;
    return 0;
}

#endif /* !MODULE && CONFIG_SECURITY_SELINUX */

#endif /* RURIHV_DRIVER_SEPOLICY_H */
