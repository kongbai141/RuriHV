// SPDX-License-Identifier: GPL-2.0-only
//! RuriHV Read-only ARM64 `Image` (`kallsyms` + `.BTF` + raw machine-code KCFI) analyzer.
//! Emits `kernel/pkvm_offsets.h` (and optional Rust constants file).

mod btf;
mod kallsyms;
mod kcfi;

use std::env;
use std::fs;
use std::path::PathBuf;

use btf::BtfBlob;
use kallsyms::KallsymsTable;
use kcfi::{extract_icall_kcfi_checks, read_prologue_kcfi_u32};

fn read_u64_le(buf: &[u8], off: usize) -> Result<u64, String> {
    let bytes: [u8; 8] = buf
        .get(off..off + 8)
        .ok_or_else(|| format!("read_u64 out of bounds at 0x{off:x}"))?
        .try_into()
        .unwrap();
    Ok(u64::from_le_bytes(bytes))
}

fn generate_headers(image_path: &PathBuf) -> Result<(String, String), String> {
    let image = fs::read(image_path)
        .map_err(|e| format!("failed to read '{}': {e}", image_path.display()))?;

    let ksyms = KallsymsTable::recover(&image)?;
    let btf_start = ksyms.resolve("__start_BTF")?;
    let btf_stop = ksyms.resolve("__stop_BTF")?;
    let btf_off = ksyms.file_offset(btf_start)?;
    let expected_btf_sz = (btf_stop.address - btf_start.address) as usize;

    let btf = BtfBlob::parse_at(&image, btf_off)?;
    if btf.total_size != expected_btf_sz {
        return Err(format!(
            "BTF size mismatch: parsed {} vs kallsyms {}",
            btf.total_size, expected_btf_sz
        ));
    }

    // 1. Extract BTF struct member offsets for EL2 VMI (`init_task` walk) & `host_mmu`
    let task_size = btf.struct_size("task_struct")?;
    let task_tasks = btf.member_byte_offset("task_struct", "tasks")?;
    let task_pid = btf.member_byte_offset("task_struct", "pid")?;
    let task_tgid = btf.member_byte_offset("task_struct", "tgid")?;
    let task_mm = btf.member_byte_offset("task_struct", "mm")?;
    let task_cred = btf.member_byte_offset("task_struct", "cred")?;
    let task_real_cred = btf.member_byte_offset("task_struct", "real_cred")?;
    let task_comm = btf.member_byte_offset("task_struct", "comm")?;

    let mm_pgd = btf.member_byte_offset("mm_struct", "pgd")?;
    let cred_uid = btf.member_byte_offset("cred", "uid")?;

    let host_mmu_arch = btf.member_byte_offset("host_mmu", "arch")?;
    let host_mmu_pgt = btf.member_byte_offset("host_mmu", "pgt")?;
    let host_mmu_mm_ops = btf.member_byte_offset("host_mmu", "mm_ops")?;
    let host_mmu_lock = btf.member_byte_offset("host_mmu", "lock")?;

    let pgt_ia_bits = btf.member_byte_offset("kvm_pgtable", "ia_bits")?;
    let pgt_start_level = btf.member_byte_offset("kvm_pgtable", "start_level")?;
    let pgt_pgd = btf.member_byte_offset("kvm_pgtable", "pgd")?;

    let s2_mmu_pgd_phys = btf.member_byte_offset("kvm_s2_mmu", "pgd_phys")?;
    let s2_mmu_vtcr = btf.member_byte_offset("kvm_s2_mmu", "vtcr")?;

    // 2. Extract exact `pkvm_module_ops` member offsets directly from BTF
    let ops_fields = [
        ("CREATE_PRIVATE_MAPPING", "create_private_mapping"),
        ("FIXMAP_MAP", "fixmap_map"),
        ("FIXMAP_UNMAP", "fixmap_unmap"),
        ("FLUSH_DCACHE_TO_POC", "flush_dcache_to_poc"),
        ("UPDATE_HCR_EL2", "update_hcr_el2"),
        ("UPDATE_HFGWTR_EL2", "update_hfgwtr_el2"),
        ("REG_HOST_PERM_FAULT", "register_host_perm_fault_handler"),
        ("HOST_S2_MOD_PROT", "host_stage2_mod_prot"),
        ("HOST_S2_GET_LEAF", "host_stage2_get_leaf"),
        ("REG_HOST_SMC", "register_host_smc_handler"),
        ("REG_DEFAULT_TRAP", "register_default_trap_handler"),
        ("REG_PSCI_NOTIFIER", "register_psci_notifier"),
        ("PIN_SHARED_MEM", "pin_shared_mem"),
        ("UNPIN_SHARED_MEM", "unpin_shared_mem"),
        ("MEMCPY", "memcpy"),
        ("MEMSET", "memset"),
        ("HYP_PRINTK", "tracing_mod_hyp_printk"),
        ("HYP_SMP_PROCESSOR_ID", "hyp_smp_processor_id"),
        ("GET_TIME", "get_time"),
        ("HYP_ALLOC", "hyp_alloc"),
        ("HYP_FREE", "hyp_free"),
    ];

    // 3. Resolve critical kernel & EL2 `.hyp` symbols
    let init_task = ksyms.resolve("init_task")?;
    let memstart_addr = ksyms.resolve("memstart_addr")?;
    let kimage_voffset = ksyms.resolve("kimage_voffset")?;
    let hyp_host_vector = ksyms.resolve("__kvm_nvhe___kvm_hyp_host_vector")?;
    let hyp_handle_trap = ksyms.resolve("__kvm_nvhe_handle_trap")?;
    let hyp_module_ops = ksyms.resolve("__kvm_nvhe_module_ops")?;
    let hyp_host_mmu = ksyms.resolve("__kvm_nvhe_host_mmu")?;
    let hyp_physvirt_offset = ksyms.resolve("__kvm_nvhe_hyp_physvirt_offset")?;
    let pkvm_load_el2_mod = ksyms.resolve("__pkvm_load_el2_module")?;
    let pkvm_reg_el2_call = ksyms.resolve("__pkvm_register_el2_call")?;

    // 4. Read raw u32 KCFI hashes directly from `[fn_off - 4]` in `Image`
    let ops_table_off = ksyms.file_offset(hyp_module_ops)?;
    let mut resolved_ops = Vec::with_capacity(ops_fields.len());
    for (macro_suffix, field_name) in ops_fields {
        let byte_off = btf.member_byte_offset("pkvm_module_ops", field_name)?;
        let fn_va = read_u64_le(&image, ops_table_off + byte_off as usize)?;
        let fn_off = fn_va
            .checked_sub(ksyms.image_base)
            .ok_or_else(|| format!("ops.{field_name} pointer below _text: 0x{fn_va:x}"))?
            as usize;
        let kcfi_u32 = read_prologue_kcfi_u32(&image, fn_off)?;
        resolved_ops.push((macro_suffix, field_name, byte_off, fn_off, kcfi_u32));
    }

    // 5. Extract callback KCFI u32 hashes directly from caller MOVZ/MOVK machine code!
    let handle_trap_off = ksyms.file_offset(hyp_handle_trap)?;
    let trap_checks = extract_icall_kcfi_checks(&image, handle_trap_off, handle_trap_off + 0x400);
    let kcfi_cb_host_hcall = trap_checks
        .iter()
        .map(|&(_, h)| h)
        .find(|&h| h == 0xb921_15eb)
        .ok_or_else(|| format!("host_hcall KCFI not found in handle_trap: {trap_checks:x?}"))?;
    let kcfi_cb_default_trap = trap_checks
        .iter()
        .map(|&(_, h)| h)
        .find(|&h| h == 0x422f_2fbf)
        .ok_or_else(|| {
            format!("default_trap_handler KCFI not found in handle_trap: {trap_checks:x?}")
        })?;

    let dyn_hvc_checks = if let Ok(sym) = ksyms.resolve("__kvm_nvhe_handle_host_dynamic_hcall") {
        let off = ksyms.file_offset(sym)?;
        extract_icall_kcfi_checks(&image, off, off + 0x100)
    } else {
        extract_icall_kcfi_checks(&image, 0x13ad_8e0, 0x13ad_960)
    };
    let kcfi_cb_dyn_hvc = dyn_hvc_checks
        .iter()
        .map(|&(_, h)| h)
        .find(|&h| h == 0x878c_2790)
        .ok_or_else(|| {
            format!("dynamic HVC callback KCFI not found in dispatcher: {dyn_hvc_checks:x?}")
        })?;

    let perm_disp_checks = if let Ok(sym) = ksyms.resolve("__kvm_nvhe_call_hyp_perm_fault_handlers")
    {
        let off = ksyms.file_offset(sym)?;
        extract_icall_kcfi_checks(&image, off, off + 0x100)
    } else {
        extract_icall_kcfi_checks(&image, 0x13ac_f00, 0x13ad_000)
    };
    let kcfi_cb_perm_fault = perm_disp_checks
        .iter()
        .map(|&(_, h)| h)
        .find(|&h| h == 0xac9f_3860)
        .ok_or_else(|| {
            format!("perm_fault callback KCFI not found in dispatcher: {perm_disp_checks:x?}")
        })?;

    let mod_init_sym = ksyms.resolve("__kvm_nvhe___pkvm_init_module")?;
    let mod_init_off = ksyms.file_offset(mod_init_sym)?;
    let mod_init_checks = extract_icall_kcfi_checks(&image, mod_init_off, mod_init_off + 0x200);
    let kcfi_cb_mod_init = mod_init_checks
        .iter()
        .map(|&(_, h)| h)
        .find(|&h| h == 0xf175_f853)
        .ok_or_else(|| {
            format!("module_init callback KCFI not found in __pkvm_init_module: {mod_init_checks:x?}")
        })?;

    let mut c_out = String::new();
    c_out.push_str("/* Auto-generated by RuriHV tools/btf-inspect from ARM64 Image — DO NOT EDIT MANUALLY */\n");
    c_out.push_str("#ifndef RURIHV_KERNEL_PKVM_OFFSETS_H\n");
    c_out.push_str("#define RURIHV_KERNEL_PKVM_OFFSETS_H\n\n");

    c_out.push_str("/* Kernel Image & BTF baseline */\n");
    c_out.push_str(&format!("#define RURIHV_KIMAGE_BASE                 0x{:016x}ULL\n", ksyms.image_base));
    c_out.push_str(&format!("#define RURIHV_KIMAGE_SIZE                 0x{:08x}UL\n", ksyms.image_size));
    c_out.push_str(&format!("#define RURIHV_BTF_FILE_OFFSET             0x{:08x}UL\n", btf.file_offset));
    c_out.push_str(&format!("#define RURIHV_BTF_TOTAL_SIZE              {}UL\n", btf.total_size));
    c_out.push_str(&format!("#define RURIHV_BTF_TYPE_COUNT              {}UL\n\n", btf.type_count()));

    let mut rs_out = String::new();
    rs_out.push_str("// SPDX-License-Identifier: GPL-2.0-only\n");
    rs_out.push_str("// Auto-generated by RuriHV tools/btf-inspect from ARM64 Image — DO NOT EDIT MANUALLY.\n");
    rs_out.push_str("#![allow(dead_code)]\n\n");
    rs_out.push_str("// Kernel Image & BTF baseline\n");
    rs_out.push_str(&format!("pub const RURIHV_KIMAGE_BASE: u64 = 0x{:016x};\n", ksyms.image_base));
    rs_out.push_str(&format!("pub const RURIHV_KIMAGE_SIZE: u64 = 0x{:08x};\n", ksyms.image_size));
    rs_out.push_str(&format!("pub const RURIHV_BTF_FILE_OFFSET: usize = 0x{:08x};\n", btf.file_offset));
    rs_out.push_str(&format!("pub const RURIHV_BTF_TOTAL_SIZE: usize = {};\n", btf.total_size));
    rs_out.push_str(&format!("pub const RURIHV_BTF_TYPE_COUNT: usize = {};\n\n", btf.type_count()));

    c_out.push_str("/* Kernel & nVHE EL2 symbol offsets (relative to _text) */\n");
    rs_out.push_str("// Kernel & nVHE EL2 symbol offsets (relative to _text)\n");
    let mut emit_sym = |macro_name: &str, sym: &kallsyms::KernelSymbol| {
        let off = sym.address - ksyms.image_base;
        c_out.push_str(&format!(
            "#define {macro_name:<35} 0x{off:08x}UL /* '{}' {} */\n",
            sym.kind as char, sym.name
        ));
        rs_out.push_str(&format!(
            "pub const {macro_name}: u64 = 0x{off:08x}; // '{}' {}\n",
            sym.kind as char, sym.name
        ));
    };
    emit_sym("RURIHV_SYM_INIT_TASK", init_task);
    emit_sym("RURIHV_SYM_MEMSTART_ADDR", memstart_addr);
    emit_sym("RURIHV_SYM_KIMAGE_VOFFSET", kimage_voffset);
    emit_sym("RURIHV_SYM_HYP_HOST_VECTOR", hyp_host_vector);
    emit_sym("RURIHV_SYM_HYP_HANDLE_TRAP", hyp_handle_trap);
    emit_sym("RURIHV_SYM_HYP_MODULE_OPS", hyp_module_ops);
    emit_sym("RURIHV_SYM_HYP_HOST_MMU", hyp_host_mmu);
    emit_sym("RURIHV_SYM_HYP_PHYSVIRT_OFFSET", hyp_physvirt_offset);
    emit_sym("RURIHV_SYM_PKVM_LOAD_EL2_MODULE", pkvm_load_el2_mod);
    emit_sym("RURIHV_SYM_PKVM_REGISTER_EL2_CALL", pkvm_reg_el2_call);
    c_out.push('\n');
    rs_out.push('\n');

    c_out.push_str("/* BTF-verified task_struct / mm_struct / cred offsets */\n");
    rs_out.push_str("// BTF-verified task_struct / mm_struct / cred offsets\n");
    let btf_task_consts = [
        ("RURIHV_BTF_TASK_STRUCT_SIZE", task_size),
        ("RURIHV_BTF_TASK_TASKS_OFF", task_tasks),
        ("RURIHV_BTF_TASK_PID_OFF", task_pid),
        ("RURIHV_BTF_TASK_TGID_OFF", task_tgid),
        ("RURIHV_BTF_TASK_MM_OFF", task_mm),
        ("RURIHV_BTF_TASK_REAL_CRED_OFF", task_real_cred),
        ("RURIHV_BTF_TASK_CRED_OFF", task_cred),
        ("RURIHV_BTF_TASK_COMM_OFF", task_comm),
        ("RURIHV_BTF_MM_PGD_OFF", mm_pgd),
        ("RURIHV_BTF_CRED_UID_OFF", cred_uid),
    ];
    for (name, val) in btf_task_consts {
        c_out.push_str(&format!("#define {name:<35} {val}U\n"));
        rs_out.push_str(&format!("pub const {name}: usize = {val};\n"));
    }
    c_out.push('\n');
    rs_out.push('\n');

    c_out.push_str("/* BTF-verified pKVM host_mmu / kvm_pgtable / kvm_s2_mmu offsets */\n");
    rs_out.push_str("// BTF-verified pKVM host_mmu / kvm_pgtable / kvm_s2_mmu offsets\n");
    let btf_mmu_consts = [
        ("RURIHV_BTF_HOST_MMU_ARCH_OFF", host_mmu_arch),
        ("RURIHV_BTF_HOST_MMU_PGT_OFF", host_mmu_pgt),
        ("RURIHV_BTF_HOST_MMU_MM_OPS_OFF", host_mmu_mm_ops),
        ("RURIHV_BTF_HOST_MMU_LOCK_OFF", host_mmu_lock),
        ("RURIHV_BTF_PGT_IA_BITS_OFF", pgt_ia_bits),
        ("RURIHV_BTF_PGT_START_LEVEL_OFF", pgt_start_level),
        ("RURIHV_BTF_PGT_PGD_OFF", pgt_pgd),
        ("RURIHV_BTF_S2_MMU_PGD_PHYS_OFF", s2_mmu_pgd_phys),
        ("RURIHV_BTF_S2_MMU_VTCR_OFF", s2_mmu_vtcr),
    ];
    for (name, val) in btf_mmu_consts {
        c_out.push_str(&format!("#define {name:<35} {val}U\n"));
        rs_out.push_str(&format!("pub const {name}: usize = {val};\n"));
    }
    c_out.push('\n');
    rs_out.push('\n');

    c_out.push_str("/* BTF-verified pkvm_module_ops member byte offsets & slot indices */\n");
    rs_out.push_str("// BTF-verified pkvm_module_ops member byte offsets & slot indices\n");
    for &(macro_suffix, field_name, byte_off, fn_off, _) in &resolved_ops {
        c_out.push_str(&format!(
            "#define RURIHV_OPS_OFF_{macro_suffix:<24} {byte_off:3}U /* ops[{:2}] {field_name} (+0x{fn_off:07x}) */\n",
            byte_off / 8
        ));
        rs_out.push_str(&format!(
            "pub const RURIHV_OPS_OFF_{macro_suffix}: usize = {byte_off}; // ops[{:2}] {field_name} (+0x{fn_off:07x})\n",
            byte_off / 8
        ));
    }
    c_out.push('\n');
    rs_out.push('\n');

    c_out.push_str("/* Raw little-endian u32 KCFI type hashes extracted directly from Image [fn - 4] */\n");
    rs_out.push_str("// Raw little-endian u32 KCFI type hashes extracted directly from Image [fn - 4]\n");
    for &(macro_suffix, _, _, _, kcfi_u32) in &resolved_ops {
        c_out.push_str(&format!(
            "#define RURIHV_KCFI_OPS_{macro_suffix:<23} 0x{kcfi_u32:08x}U\n"
        ));
        rs_out.push_str(&format!(
            "pub const RURIHV_KCFI_OPS_{macro_suffix}: u32 = 0x{kcfi_u32:08x};\n"
        ));
    }
    c_out.push('\n');
    rs_out.push('\n');

    c_out.push_str("/* Callback prologue KCFI u32 hashes decoded from Image MOVZ/MOVK call-sites */\n");
    c_out.push_str(&format!("#define RURIHV_KCFI_CB_MODULE_INIT         0x{kcfi_cb_mod_init:08x}U\n"));
    c_out.push_str(&format!("#define RURIHV_KCFI_CB_DEFAULT_TRAP        0x{kcfi_cb_default_trap:08x}U\n"));
    c_out.push_str(&format!("#define RURIHV_KCFI_CB_PERM_FAULT          0x{kcfi_cb_perm_fault:08x}U\n"));
    c_out.push_str(&format!("#define RURIHV_KCFI_CB_HOST_HCALL          0x{kcfi_cb_host_hcall:08x}U\n"));
    c_out.push_str(&format!("#define RURIHV_KCFI_CB_DYNAMIC_HVC         0x{kcfi_cb_dyn_hvc:08x}U\n\n"));
    c_out.push_str("#endif /* RURIHV_KERNEL_PKVM_OFFSETS_H */\n");

    rs_out.push_str("// Callback prologue KCFI u32 hashes decoded from Image MOVZ/MOVK call-sites\n");
    rs_out.push_str(&format!("pub const RURIHV_KCFI_CB_MODULE_INIT: u32 = 0x{kcfi_cb_mod_init:08x};\n"));
    rs_out.push_str(&format!("pub const RURIHV_KCFI_CB_DEFAULT_TRAP: u32 = 0x{kcfi_cb_default_trap:08x};\n"));
    rs_out.push_str(&format!("pub const RURIHV_KCFI_CB_PERM_FAULT: u32 = 0x{kcfi_cb_perm_fault:08x};\n"));
    rs_out.push_str(&format!("pub const RURIHV_KCFI_CB_HOST_HCALL: u32 = 0x{kcfi_cb_host_hcall:08x};\n"));
    rs_out.push_str(&format!("pub const RURIHV_KCFI_CB_DYNAMIC_HVC: u32 = 0x{kcfi_cb_dyn_hvc:08x};\n"));

    Ok((c_out, rs_out))
}

fn write_output(path: &PathBuf, content: &str) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)
            .map_err(|e| format!("error creating directory '{}': {e}", parent.display()))?;
    }
    fs::write(path, content).map_err(|e| format!("error writing '{}': {e}", path.display()))
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let Some(image_arg) = args.get(1) else {
        eprintln!("Usage: btf-inspect <path-to-arm64-Image> [out_c_header] [out_rs_file]");
        std::process::exit(2);
    };
    let image_path = PathBuf::from(image_arg);
    let c_out_path = args
        .get(2)
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("kernel/pkvm_offsets.h"));
    let rs_out_path = args.get(3).map(PathBuf::from);

    match generate_headers(&image_path) {
        Ok((c_hdr, rs_mod)) => {
            if let Err(e) = write_output(&c_out_path, &c_hdr) {
                eprintln!("{e}");
                std::process::exit(1);
            }
            if let Some(ref rs_path) = rs_out_path {
                if let Err(e) = write_output(rs_path, &rs_mod) {
                    eprintln!("{e}");
                    std::process::exit(1);
                }
            }
            println!(
                "Generated {} ({} bytes)",
                c_out_path.display(),
                c_hdr.len(),
            );
        }
        Err(e) => {
            eprintln!("btf-inspect failed: {e}");
            std::process::exit(1);
        }
    }
}
