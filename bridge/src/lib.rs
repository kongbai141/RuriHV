// SPDX-License-Identifier: GPL-2.0-only
//! RuriHV NS-EL2 Hypervisor Framework User-Space Bridge (`bridge/`):
//! Thread-safe `prctl` framework client, dynamic NS-EL2 `.ko` module manager,
//! UID scope authorization, generic binary/register module RPC, and SPSC event consumer.

pub mod ring;
pub mod transport;

use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::sync::Mutex;

use crate::ring::{OwnedRingBuffer, RuriHvEvent};
use crate::transport::{
    generate_runtime_session_key, El2InsmodOutcome, El2ModCallOutcome, El2ModInfo,
    KernelDeviceTransport, RuriHvCoreInfo, RURIHV_AUX_INOUT, RURIHV_AUX_NONE,
    RURIHV_CORE_ABI_VERSION, RURIHV_DEV_PATH, RURIHV_MAX_AUX_BYTES, RURIHV_MAX_EL2_MODS,
};

enum Backend {
    Hardware(KernelDeviceTransport),
    Sim {
        _ring: OwnedRingBuffer,
        mods: Vec<El2ModInfo>,
        next_mod_id: u32,
        scope_uids: Vec<u32>,
    },
}

struct SessionCore {
    backend: Backend,
    session_key: [u8; 32],
}

impl SessionCore {
    fn new(ring_capacity: u32) -> Self {
        let cap = ring_capacity.next_power_of_two().max(16);
        let session_key = generate_runtime_session_key();
        match KernelDeviceTransport::try_open(RURIHV_DEV_PATH, &session_key) {
            Ok(hw) => Self {
                backend: Backend::Hardware(hw),
                session_key,
            },
            Err(_) => Self {
                backend: Backend::Sim {
                    _ring: OwnedRingBuffer::new(cap).unwrap(),
                    mods: Vec::new(),
                    next_mod_id: 1,
                    scope_uids: Vec::new(),
                },
                session_key,
            },
        }
    }

    fn is_hardware_backed(&self) -> bool {
        matches!(self.backend, Backend::Hardware(_))
    }

    fn core_info(&self) -> RuriHvCoreInfo {
        match &self.backend {
            Backend::Hardware(hw) => hw.query_core_info().unwrap_or(RuriHvCoreInfo {
                abi_version: RURIHV_CORE_ABI_VERSION,
                s2_pool_total: 64,
                ..RuriHvCoreInfo::default()
            }),
            Backend::Sim {
                mods, scope_uids, ..
            } => RuriHvCoreInfo {
                abi_version: RURIHV_CORE_ABI_VERSION,
                active_modules: mods.len() as u32,
                donated_pages: mods.iter().map(|m| m.nr_pages).sum(),
                s2_pool_used: 0,
                s2_pool_total: 64,
                watch_active: 0,
                watch_cold_uid: 0,
                scope_uid_count: scope_uids.len() as u32,
                watch_pgd_pa: 0,
                dropped_events: 0,
                boot_strikes: 0,
                safe_mode: 0,
                early_autoloaded: 0,
                boot_completed: 1,
            },
        }
    }

    fn set_scope_uids(&mut self, uids: &[u32]) -> Result<(), i32> {
        match &mut self.backend {
            Backend::Hardware(hw) => hw.set_scope_uids(uids),
            Backend::Sim { scope_uids, .. } => {
                if uids.len() > 64 {
                    return Err(-22);
                }
                *scope_uids = uids.to_vec();
                Ok(())
            }
        }
    }

    fn el2_insmod(&mut self, mod_name: &str, image: &[u8]) -> El2InsmodOutcome {
        match &self.backend {
            Backend::Hardware(hw) => hw.el2_insmod(mod_name, image),
            Backend::Sim { .. } => {
                if let Backend::Sim {
                    mods, next_mod_id, ..
                } = &mut self.backend
                {
                    if image.len() < 64 || &image[..4] != b"\x7fELF" {
                        return El2InsmodOutcome {
                            rc: -8,
                            mod_id: 0,
                            init_rc: 0,
                            hyp_va: 0,
                            nr_pages: 0,
                            err_msg: "invalid ELF64 header".into(),
                        };
                    }
                    if mods.len() >= RURIHV_MAX_EL2_MODS {
                        return El2InsmodOutcome {
                            rc: -28,
                            mod_id: 0,
                            init_rc: 0,
                            hyp_va: 0,
                            nr_pages: 0,
                            err_msg: "no free EL2 module slots".into(),
                        };
                    }
                    let id = *next_mod_id;
                    *next_mod_id += 1;
                    let pages = ((image.len() + 4095) / 4096).max(1) as u32;
                    let hyp_va = 0x4000_1000_0000u64 + (id as u64) * 0x10_0000;
                    mods.push(El2ModInfo {
                        mod_id: id,
                        nr_pages: pages,
                        hyp_va,
                        init_hyp_va: hyp_va,
                        hook_flags: 8,
                        exec_pages: 1,
                        mod_name: mod_name.trim().to_string(),
                    });
                    El2InsmodOutcome {
                        rc: 0,
                        mod_id: id,
                        init_rc: 0,
                        hyp_va,
                        nr_pages: pages,
                        err_msg: String::new(),
                    }
                } else {
                    unreachable!()
                }
            }
        }
    }

    fn el2_rmmod(&mut self, mod_id: u32) -> Result<(), i32> {
        match &mut self.backend {
            Backend::Hardware(hw) => hw.el2_rmmod(mod_id),
            Backend::Sim { mods, .. } => {
                let before = mods.len();
                mods.retain(|m| m.mod_id != mod_id);
                if mods.len() == before {
                    Err(-2)
                } else {
                    Ok(())
                }
            }
        }
    }

    fn el2_lsmod(&self) -> Vec<El2ModInfo> {
        match &self.backend {
            Backend::Hardware(hw) => hw.el2_lsmod(),
            Backend::Sim { mods, .. } => mods.clone(),
        }
    }

    fn el2_mod_call(
        &self,
        mod_id: u32,
        cmd: u32,
        args: [u64; 4],
        aux_buf: Option<&mut [u8]>,
        aux_flags: u32,
    ) -> El2ModCallOutcome {
        match &self.backend {
            Backend::Hardware(hw) => hw.el2_mod_call_with_aux(mod_id, cmd, args, aux_buf, aux_flags),
            Backend::Sim { mods, .. } => {
                if mods.iter().any(|m| m.mod_id == mod_id) {
                    El2ModCallOutcome {
                        rc: 0,
                        status: 0,
                        result: [args[0], 0],
                    }
                } else {
                    El2ModCallOutcome {
                        rc: -2,
                        status: -2,
                        result: [0; 2],
                    }
                }
            }
        }
    }

    fn resolve_module_base(&self, tgid: u32, fallback_uid: u32, module_name: &str) -> Result<u64, i32> {
        match &self.backend {
            Backend::Hardware(hw) => hw.resolve_module_base_ex(tgid, fallback_uid, module_name),
            Backend::Sim { .. } => Ok(0x7000_0000),
        }
    }

    fn drain_events(&mut self, max_items: usize) -> Vec<RuriHvEvent> {
        match &mut self.backend {
            Backend::Hardware(hw) => hw.drain_events(max_items),
            Backend::Sim { .. } => Vec::new(),
        }
    }

    fn sync_boot_bundle(&self, bundle: &[u8]) -> Result<(), i32> {
        match &self.backend {
            Backend::Hardware(hw) => hw.sync_boot_bundle(bundle),
            Backend::Sim { .. } => Ok(()),
        }
    }

    fn boot_guard_ctl(&self, cmd: u32) -> Result<i32, i32> {
        match &self.backend {
            Backend::Hardware(hw) => hw.boot_guard_ctl(cmd),
            Backend::Sim { .. } => Ok(0),
        }
    }
}

pub struct BridgeClient {
    inner: Mutex<SessionCore>,
}

fn sanitize_json_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' | '\r' | '\t' => out.push(' '),
            c if c.is_control() => {}
            c => out.push(c),
        }
    }
    out
}

fn encode_hex(bytes: &[u8]) -> String {
    let mut s = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        s.push_str(&format!("{b:02x}"));
    }
    s
}

fn decode_hex(hex: &str) -> Result<Vec<u8>, ()> {
    let clean = hex.trim().strip_prefix("0x").or_else(|| hex.trim().strip_prefix("0X")).unwrap_or(hex.trim());
    if clean.is_empty() {
        return Ok(Vec::new());
    }
    if clean.len() % 2 != 0 {
        return Err(());
    }
    let mut out = Vec::with_capacity(clean.len() / 2);
    let bytes = clean.as_bytes();
    for i in (0..bytes.len()).step_by(2) {
        let hi = (bytes[i] as char).to_digit(16).ok_or(())?;
        let lo = (bytes[i + 1] as char).to_digit(16).ok_or(())?;
        out.push(((hi << 4) | lo) as u8);
    }
    Ok(out)
}

#[no_mangle]
pub extern "C" fn rurihv_bridge_create(ring_capacity: u32) -> *mut BridgeClient {
    let client = BridgeClient {
        inner: Mutex::new(SessionCore::new(ring_capacity)),
    };
    Box::into_raw(Box::new(client))
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_destroy(handle: *mut BridgeClient) {
    if !handle.is_null() {
        drop(Box::from_raw(handle));
    }
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_free_string(str_ptr: *mut c_char) {
    if !str_ptr.is_null() {
        drop(CString::from_raw(str_ptr));
    }
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_session_key_hex(handle: *const BridgeClient) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let guard = client.inner.lock().unwrap();
    CString::new(encode_hex(&guard.session_key))
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_core_info_json(handle: *const BridgeClient) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let guard = client.inner.lock().unwrap();
    let hw = guard.is_hardware_backed();
    let info = guard.core_info();
    let mode = if hw { "el2_core" } else { "loopback_sim" };
    let json = format!(
        "{{\"abiVersion\":{},\"hardwareBacked\":{},\"transportMode\":\"{}\",\"activeModules\":{},\"donatedPages\":{},\"s2PoolUsed\":{},\"s2PoolTotal\":{},\"watchActive\":{},\"watchColdUid\":{},\"scopeUidCount\":{},\"watchPgdPa\":\"0x{:x}\",\"droppedEvents\":{},\"bootStrikes\":{},\"safeMode\":{},\"earlyAutoloaded\":{},\"bootCompleted\":{}}}",
        info.abi_version,
        hw,
        mode,
        info.active_modules,
        info.donated_pages,
        info.s2_pool_used,
        info.s2_pool_total,
        info.watch_active != 0,
        info.watch_cold_uid,
        info.scope_uid_count,
        info.watch_pgd_pa,
        info.dropped_events,
        info.boot_strikes,
        info.safe_mode != 0,
        info.early_autoloaded,
        info.boot_completed != 0
    );
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_set_scope_uids(
    handle: *const BridgeClient,
    uids_ptr: *const u32,
    count: usize,
) -> i32 {
    let Some(client) = handle.as_ref() else {
        return -22;
    };
    let slice = if uids_ptr.is_null() || count == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(uids_ptr, count)
    };
    let mut guard = client.inner.lock().unwrap();
    guard.set_scope_uids(slice).err().unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_resolve_module_json(
    handle: *const BridgeClient,
    tgid: u32,
    fallback_uid: u32,
    module_name: *const c_char,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    if module_name.is_null() {
        return CString::new("{\"ok\":false,\"rc\":-22,\"baseGva\":\"0x0\"}")
            .unwrap()
            .into_raw();
    }
    let name = CStr::from_ptr(module_name).to_string_lossy();
    let guard = client.inner.lock().unwrap();
    let json = match guard.resolve_module_base(tgid, fallback_uid, &name) {
        Ok(gva) => format!("{{\"ok\":true,\"rc\":0,\"baseGva\":\"0x{gva:x}\"}}"),
        Err(rc) => format!("{{\"ok\":false,\"rc\":{rc},\"baseGva\":\"0x0\"}}"),
    };
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_poll_events_json(
    handle: *const BridgeClient,
    max_items: u32,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let mut guard = client.inner.lock().unwrap();
    let events = guard.drain_events(max_items.clamp(1, 128) as usize);
    let mut json = String::from("[");
    for (idx, ev) in events.iter().enumerate() {
        if idx > 0 {
            json.push(',');
        }
        let n = (ev.aux_len as usize).min(ev.aux_data.len());
        let aux_hex = encode_hex(&ev.aux_data[..n]);
        let mut aux_ascii = String::with_capacity(n);
        for &b in &ev.aux_data[..n] {
            let ch = if (0x20..=0x7e).contains(&b) && b != b'"' && b != b'\\' {
                b as char
            } else {
                '.'
            };
            aux_ascii.push(ch);
        }

        let mut regs_json = String::from("[");
        for (ri, &rv) in ev.regs.iter().enumerate() {
            if ri > 0 {
                regs_json.push(',');
            }
            regs_json.push_str(&format!("\"0x{rv:x}\""));
        }
        regs_json.push(']');

        json.push_str(&format!(
            "{{\"timestamp\":{},\"threadId\":\"0x{:x}\",\"tag\":{},\"bpId\":{},\"esrEc\":{},\"pc\":\"0x{:x}\",\"faultAddr\":\"0x{:x}\",\"sp\":\"0x{:x}\",\"pstate\":\"0x{:x}\",\"x0\":\"0x{:x}\",\"x1\":\"0x{:x}\",\"x2\":\"0x{:x}\",\"x3\":\"0x{:x}\",\"regs\":{},\"flags\":{},\"auxHex\":\"{}\",\"auxAscii\":\"{}\"}}",
            ev.timestamp,
            ev.thread_id,
            ev.tag,
            ev.tag,
            ev.esr_ec,
            ev.pc,
            ev.fault_addr,
            ev.sp_el0,
            ev.pstate,
            ev.regs[0],
            ev.regs[1],
            ev.regs[2],
            ev.regs[3],
            regs_json,
            ev.flags,
            aux_hex,
            aux_ascii
        ));
    }
    json.push(']');
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_el2_insmod_json(
    handle: *const BridgeClient,
    mod_name: *const c_char,
    image_ptr: *const u8,
    image_len: usize,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    if image_ptr.is_null() || image_len == 0 {
        return CString::new(
            "{\"ok\":false,\"rc\":-22,\"modId\":0,\"initRc\":0,\"hypVa\":\"0x0\",\"nrPages\":0,\"error\":\"empty module image\"}",
        )
        .unwrap()
        .into_raw();
    }
    let name = if mod_name.is_null() {
        String::new()
    } else {
        CStr::from_ptr(mod_name).to_string_lossy().into_owned()
    };
    let slice = std::slice::from_raw_parts(image_ptr, image_len);
    let mut guard = client.inner.lock().unwrap();
    let out = guard.el2_insmod(&name, slice);
    let ok = out.rc == 0 && out.mod_id > 0;
    let json = format!(
        "{{\"ok\":{},\"rc\":{},\"modId\":{},\"initRc\":{},\"hypVa\":\"0x{:x}\",\"nrPages\":{},\"error\":\"{}\"}}",
        ok,
        out.rc,
        out.mod_id,
        out.init_rc,
        out.hyp_va,
        out.nr_pages,
        sanitize_json_str(&out.err_msg)
    );
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_el2_rmmod(
    handle: *const BridgeClient,
    mod_id: u32,
) -> i32 {
    let Some(client) = handle.as_ref() else {
        return -22;
    };
    let mut guard = client.inner.lock().unwrap();
    guard.el2_rmmod(mod_id).err().unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_el2_lsmod_json(
    handle: *const BridgeClient,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let guard = client.inner.lock().unwrap();
    let list = guard.el2_lsmod();
    let mut json = String::from("[");
    for (idx, m) in list.iter().enumerate() {
        if idx > 0 {
            json.push(',');
        }
        json.push_str(&format!(
            "{{\"modId\":{},\"nrPages\":{},\"hypVa\":\"0x{:x}\",\"initHypVa\":\"0x{:x}\",\"hookFlags\":{},\"execPages\":{},\"modName\":\"{}\"}}",
            m.mod_id,
            m.nr_pages,
            m.hyp_va,
            m.init_hyp_va,
            m.hook_flags,
            m.exec_pages,
            sanitize_json_str(&m.mod_name)
        ));
    }
    json.push(']');
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_el2_mod_call_json(
    handle: *const BridgeClient,
    mod_id: u32,
    cmd: u32,
    a0: u64,
    a1: u64,
    a2: u64,
    a3: u64,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let guard = client.inner.lock().unwrap();
    let out = guard.el2_mod_call(mod_id, cmd, [a0, a1, a2, a3], None, RURIHV_AUX_NONE);
    let ok = out.rc == 0;
    let json = format!(
        "{{\"ok\":{},\"rc\":{},\"status\":{},\"result0\":\"0x{:x}\",\"result1\":\"0x{:x}\"}}",
        ok, out.rc, out.status, out.result[0], out.result[1]
    );
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_el2_mod_call_aux_json(
    handle: *const BridgeClient,
    mod_id: u32,
    cmd: u32,
    a0: u64,
    a1: u64,
    a2: u64,
    a3: u64,
    aux_in_hex: *const c_char,
    out_cap: u32,
) -> *mut c_char {
    let Some(client) = handle.as_ref() else {
        return core::ptr::null_mut();
    };
    let in_str = if aux_in_hex.is_null() {
        ""
    } else {
        CStr::from_ptr(aux_in_hex).to_str().unwrap_or("")
    };
    let Ok(in_bytes) = decode_hex(in_str) else {
        return CString::new(
            "{\"ok\":false,\"rc\":-22,\"status\":-22,\"result0\":\"0x0\",\"result1\":\"0x0\",\"auxOutHex\":\"\"}",
        )
        .unwrap()
        .into_raw();
    };
    let total_len = in_bytes.len().max(out_cap as usize).min(RURIHV_MAX_AUX_BYTES);
    if in_bytes.len() > RURIHV_MAX_AUX_BYTES {
        return CString::new(
            "{\"ok\":false,\"rc\":-7,\"status\":-7,\"result0\":\"0x0\",\"result1\":\"0x0\",\"auxOutHex\":\"\"}",
        )
        .unwrap()
        .into_raw();
    }

    let mut stage = vec![0u8; total_len];
    stage[..in_bytes.len()].copy_from_slice(&in_bytes);

    let guard = client.inner.lock().unwrap();
    let aux_opt = if total_len > 0 {
        Some(stage.as_mut_slice())
    } else {
        None
    };
    let flags = if total_len > 0 {
        RURIHV_AUX_INOUT
    } else {
        RURIHV_AUX_NONE
    };
    let out = guard.el2_mod_call(mod_id, cmd, [a0, a1, a2, a3], aux_opt, flags);
    let ok = out.rc == 0;
    let out_hex = encode_hex(&stage);
    let json = format!(
        "{{\"ok\":{},\"rc\":{},\"status\":{},\"result0\":\"0x{:x}\",\"result1\":\"0x{:x}\",\"auxOutHex\":\"{}\"}}",
        ok, out.rc, out.status, out.result[0], out.result[1], out_hex
    );
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_sync_boot_bundle(
    handle: *const BridgeClient,
    bundle_ptr: *const u8,
    bundle_len: usize,
) -> i32 {
    let Some(client) = handle.as_ref() else {
        return -22;
    };
    if bundle_ptr.is_null() || bundle_len == 0 {
        return -22;
    }
    let slice = std::slice::from_raw_parts(bundle_ptr, bundle_len);
    let guard = client.inner.lock().unwrap();
    guard.sync_boot_bundle(slice).err().unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn rurihv_bridge_boot_guard_ctl(
    handle: *const BridgeClient,
    cmd: u32,
) -> i32 {
    let Some(client) = handle.as_ref() else {
        return -22;
    };
    let guard = client.inner.lock().unwrap();
    match guard.boot_guard_ctl(cmd) {
        Ok(v) => v,
        Err(e) => e,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn take_str(p: *mut c_char) -> String {
        assert!(!p.is_null());
        unsafe {
            let s = CStr::from_ptr(p).to_string_lossy().into_owned();
            rurihv_bridge_free_string(p);
            s
        }
    }

    #[test]
    fn pure_framework_bridge_lifecycle_and_scope() {
        unsafe {
            let h = rurihv_bridge_create(64);
            assert!(!h.is_null());

            let key = take_str(rurihv_bridge_session_key_hex(h));
            assert_eq!(key.len(), 64);

            let uids = [10123u32, 10456u32];
            assert_eq!(rurihv_bridge_set_scope_uids(h, uids.as_ptr(), uids.len()), 0);

            let mut fake_elf = vec![0u8; 128];
            fake_elf[..4].copy_from_slice(b"\x7fELF");
            let name = CString::new("hello_el2").unwrap();
            let ins = take_str(rurihv_bridge_el2_insmod_json(
                h,
                name.as_ptr(),
                fake_elf.as_ptr(),
                fake_elf.len(),
            ));
            assert!(ins.contains("\"ok\":true"));

            let core = take_str(rurihv_bridge_core_info_json(h));
            assert!(core.contains("\"abiVersion\":2"));
            assert!(core.contains("\"activeModules\":1"));
            assert!(core.contains("\"scopeUidCount\":2"));

            assert_eq!(rurihv_bridge_el2_rmmod(h, 1), 0);
            rurihv_bridge_destroy(h);
        }
    }
}
