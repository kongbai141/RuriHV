// SPDX-License-Identifier: GPL-2.0-only
//! RuriHV NS-EL2 Hypervisor Framework user-space transport (`prctl(RURIHV_PRCTL_OPTION, ...)`),
//! dynamic 32-byte CSPRNG session key provisioning, UID scope authorization, EL2 `.ko` module
//! management (`insmod` / `rmmod` / `lsmod` / `mod_call`), event draining, and VMA base lookup.

use crate::ring::RuriHvEvent;

pub const RURIHV_DEV_PATH: &str = "/dev/rurihv";
pub const RURIHV_DEFAULT_SLOTS: u32 = 256;
pub const RURIHV_CORE_ABI_VERSION: u32 = 2;
pub const RURIHV_MAX_AUX_BYTES: usize = 4032;

/// Built-in GKI `sys_prctl` supercall multiplexer option (`'RURI'`, `uapi/abi.h`).
pub const RURIHV_PRCTL_OPTION: i32 = 0x5255_5249;
pub const RURIHV_PR_INIT_KEY: usize = 1;
pub const RURIHV_PR_CORE_INFO: usize = 2;
pub const RURIHV_PR_DRAIN_EVENTS: usize = 3;
pub const RURIHV_PR_WAIT_EVENT: usize = 4;
pub const RURIHV_PR_RESOLVE_MOD: usize = 5;
pub const RURIHV_PR_EL2_INSMOD: usize = 6;
pub const RURIHV_PR_EL2_RMMOD: usize = 7;
pub const RURIHV_PR_EL2_LSMOD: usize = 8;
pub const RURIHV_PR_EL2_MOD_CALL: usize = 9;
pub const RURIHV_PR_SET_SCOPE: usize = 10;
pub const RURIHV_PR_SYNC_BOOT_BUNDLE: usize = 11;
pub const RURIHV_PR_BOOT_GUARD: usize = 12;

pub const RURIHV_MAX_EL2_MODS: usize = 16;
pub const RURIHV_MAX_SCOPE_UIDS: usize = 64;

pub const RURIHV_AUX_NONE: u32 = 0;
pub const RURIHV_AUX_IN: u32 = 1 << 0;
pub const RURIHV_AUX_OUT: u32 = 1 << 1;
pub const RURIHV_AUX_INOUT: u32 = RURIHV_AUX_IN | RURIHV_AUX_OUT;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct RuriHvCoreInfo {
    pub abi_version: u32,
    pub active_modules: u32,
    pub donated_pages: u32,
    pub s2_pool_used: u32,
    pub s2_pool_total: u32,
    pub watch_active: u32,
    pub watch_cold_uid: u32,
    pub scope_uid_count: u32,
    pub watch_pgd_pa: u64,
    pub dropped_events: u64,
    pub boot_strikes: u32,
    pub safe_mode: u32,
    pub early_autoloaded: u32,
    pub boot_completed: u32,
}

#[repr(C)]
pub struct RuriHvModQuery {
    pub tgid: u32,
    pub reserved: u32,
    pub module_name: [u8; 128],
    pub base_gva: u64,
}

#[repr(C)]
pub struct RuriHvEl2InsmodReq {
    pub image_user_ptr: u64,
    pub image_size: u64,
    pub mod_name: [u8; 64],
    pub out_mod_id: u32,
    pub out_init_rc: i32,
    pub out_hyp_va: u64,
    pub out_nr_pages: u32,
    pub flags: u32,
    pub out_err_msg: [u8; 56],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct RuriHvEl2ModInfo {
    pub mod_id: u32,
    pub nr_pages: u32,
    pub hyp_va: u64,
    pub init_hyp_va: u64,
    pub hook_flags: u32,
    pub exec_pages: u32,
    pub mod_name: [u8; 64],
}

#[repr(C)]
pub struct RuriHvEl2ModCall {
    pub mod_id: u32,
    pub cmd: u32,
    pub args: [u64; 4],
    pub result: [u64; 2],
    pub status: i64,
    pub aux_user_ptr: u64,
    pub aux_len: u32,
    pub aux_flags: u32,
}

const _: () = assert!(std::mem::size_of::<RuriHvCoreInfo>() == 64);
const _: () = assert!(std::mem::size_of::<RuriHvModQuery>() == 144);
const _: () = assert!(std::mem::size_of::<RuriHvEl2InsmodReq>() == 160);
const _: () = assert!(std::mem::size_of::<RuriHvEl2ModInfo>() == 96);
const _: () = assert!(std::mem::size_of::<RuriHvEl2ModCall>() == 80);

#[derive(Clone, Debug)]
pub struct El2ModInfo {
    pub mod_id: u32,
    pub nr_pages: u32,
    pub hyp_va: u64,
    pub init_hyp_va: u64,
    pub hook_flags: u32,
    pub exec_pages: u32,
    pub mod_name: String,
}

#[derive(Clone, Debug)]
pub struct El2InsmodOutcome {
    pub rc: i32,
    pub mod_id: u32,
    pub init_rc: i32,
    pub hyp_va: u64,
    pub nr_pages: u32,
    pub err_msg: String,
}

#[derive(Clone, Copy, Debug)]
pub struct El2ModCallOutcome {
    pub rc: i32,
    pub status: i64,
    pub result: [u64; 2],
}

pub fn decode_fixed_cstr(buf: &[u8]) -> String {
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

pub fn build_mod_query_with_uid(
    tgid: u32,
    fallback_uid: u32,
    module_name: &str,
) -> Result<RuriHvModQuery, i32> {
    let trimmed = module_name.trim().rsplit('/').next().unwrap_or("");
    if (tgid == 0 && fallback_uid == 0) || trimmed.is_empty() || trimmed.len() >= 128 {
        return Err(-22);
    }
    let mut query = RuriHvModQuery {
        tgid,
        reserved: fallback_uid,
        module_name: [0u8; 128],
        base_gva: 0,
    };
    query.module_name[..trimmed.len()].copy_from_slice(trimmed.as_bytes());
    Ok(query)
}

pub fn generate_runtime_session_key() -> [u8; 32] {
    let mut key = [0u8; 32];
    #[cfg(unix)]
    {
        use std::io::Read;
        if let Ok(mut f) = std::fs::File::open("/dev/urandom") {
            if f.read_exact(&mut key).is_ok() && key != [0u8; 32] {
                return key;
            }
        }
    }
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos() as u64)
        .unwrap_or(0x9e37_79b9_7f4a_7c15);
    let addr_salt = (&key as *const [u8; 32] as usize) as u64;
    let mut state = nanos ^ addr_salt.rotate_left(17) ^ 0x6a09_e667_f3bc_c908;
    for chunk in key.chunks_exact_mut(8) {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        let word = state.wrapping_mul(0x2545_f491_4f6c_dd1d);
        chunk.copy_from_slice(&word.to_le_bytes());
    }
    key
}

#[cfg(any(target_os = "linux", target_os = "android"))]
mod os_dev {
    use std::io;
    use std::sync::atomic::{AtomicU64, Ordering};

    use super::*;

    extern "C" {
        fn prctl(option: i32, ...) -> i32;
    }

    #[inline]
    unsafe fn rurihv_prctl(
        subcmd: usize,
        arg3: usize,
        arg4: usize,
        arg5: usize,
    ) -> Result<i32, i32> {
        let rc = prctl(RURIHV_PRCTL_OPTION, subcmd, arg3, arg4, arg5);
        if rc < 0 {
            let err = io::Error::last_os_error().raw_os_error().unwrap_or(22);
            Err(-err)
        } else {
            Ok(rc)
        }
    }

    pub struct KernelDeviceTransport {
        last_dropped: AtomicU64,
    }

    unsafe impl Send for KernelDeviceTransport {}

    impl KernelDeviceTransport {
        pub fn try_open(_path: &str, session_key: &[u8; 32]) -> Result<Self, i32> {
            unsafe {
                rurihv_prctl(RURIHV_PR_INIT_KEY, session_key.as_ptr() as usize, 0, 0)?;
            }
            Ok(Self {
                last_dropped: AtomicU64::new(0),
            })
        }

        pub fn query_core_info(&self) -> Result<RuriHvCoreInfo, i32> {
            let mut info = RuriHvCoreInfo::default();
            unsafe {
                rurihv_prctl(
                    RURIHV_PR_CORE_INFO,
                    &mut info as *mut RuriHvCoreInfo as usize,
                    0,
                    0,
                )?;
            }
            self.last_dropped.store(info.dropped_events, Ordering::Relaxed);
            Ok(info)
        }

        pub fn set_scope_uids(&self, uids: &[u32]) -> Result<(), i32> {
            if uids.len() > RURIHV_MAX_SCOPE_UIDS {
                return Err(-22);
            }
            let ptr = if uids.is_empty() {
                0usize
            } else {
                uids.as_ptr() as usize
            };
            unsafe {
                rurihv_prctl(RURIHV_PR_SET_SCOPE, ptr, uids.len(), 0)?;
            }
            Ok(())
        }

        pub fn resolve_module_base_ex(
            &self,
            tgid: u32,
            fallback_uid: u32,
            module_name: &str,
        ) -> Result<u64, i32> {
            let mut query = build_mod_query_with_uid(tgid, fallback_uid, module_name)?;
            unsafe {
                rurihv_prctl(
                    RURIHV_PR_RESOLVE_MOD,
                    &mut query as *mut RuriHvModQuery as usize,
                    0,
                    0,
                )?;
            }
            Ok(query.base_gva)
        }

        pub fn drain_events(&mut self, max_items: usize) -> Vec<RuriHvEvent> {
            let capped = max_items.min(RURIHV_DEFAULT_SLOTS as usize);
            if capped == 0 {
                return Vec::new();
            }
            let mut buf = vec![RuriHvEvent::zeroed(); capped];
            let mut dropped: u64 = 0;
            let rc = unsafe {
                rurihv_prctl(
                    RURIHV_PR_DRAIN_EVENTS,
                    buf.as_mut_ptr() as usize,
                    capped,
                    &mut dropped as *mut u64 as usize,
                )
            };
            match rc {
                Ok(count) => {
                    self.last_dropped.store(dropped, Ordering::Relaxed);
                    let valid = (count as usize).min(capped);
                    buf.truncate(valid);
                    buf
                }
                Err(_) => Vec::new(),
            }
        }

        pub fn el2_insmod(&self, mod_name: &str, image: &[u8]) -> El2InsmodOutcome {
            if image.is_empty() {
                return El2InsmodOutcome {
                    rc: -22,
                    mod_id: 0,
                    init_rc: 0,
                    hyp_va: 0,
                    nr_pages: 0,
                    err_msg: "empty ELF image".into(),
                };
            }
            let mut req = RuriHvEl2InsmodReq {
                image_user_ptr: image.as_ptr() as usize as u64,
                image_size: image.len() as u64,
                mod_name: [0u8; 64],
                out_mod_id: 0,
                out_init_rc: 0,
                out_hyp_va: 0,
                out_nr_pages: 0,
                flags: 0,
                out_err_msg: [0u8; 56],
            };
            let trimmed = mod_name.trim();
            let copy_len = trimmed.len().min(63);
            req.mod_name[..copy_len].copy_from_slice(&trimmed.as_bytes()[..copy_len]);

            let rc = unsafe {
                rurihv_prctl(
                    RURIHV_PR_EL2_INSMOD,
                    &mut req as *mut RuriHvEl2InsmodReq as usize,
                    0,
                    0,
                )
            };
            let code = match rc {
                Ok(_) => 0,
                Err(e) => e,
            };
            El2InsmodOutcome {
                rc: code,
                mod_id: req.out_mod_id,
                init_rc: req.out_init_rc,
                hyp_va: req.out_hyp_va,
                nr_pages: req.out_nr_pages,
                err_msg: decode_fixed_cstr(&req.out_err_msg),
            }
        }

        pub fn el2_rmmod(&self, mod_id: u32) -> Result<(), i32> {
            unsafe {
                rurihv_prctl(RURIHV_PR_EL2_RMMOD, mod_id as usize, 0, 0)?;
            }
            Ok(())
        }

        pub fn el2_lsmod(&self) -> Vec<El2ModInfo> {
            let mut raw = [RuriHvEl2ModInfo {
                mod_id: 0,
                nr_pages: 0,
                hyp_va: 0,
                init_hyp_va: 0,
                hook_flags: 0,
                exec_pages: 0,
                mod_name: [0u8; 64],
            }; RURIHV_MAX_EL2_MODS];

            let rc = unsafe {
                rurihv_prctl(
                    RURIHV_PR_EL2_LSMOD,
                    raw.as_mut_ptr() as usize,
                    RURIHV_MAX_EL2_MODS,
                    0,
                )
            };
            let count = match rc {
                Ok(n) if n > 0 => (n as usize).min(RURIHV_MAX_EL2_MODS),
                _ => 0,
            };
            let mut out = Vec::with_capacity(count);
            for item in raw.iter().take(count) {
                out.push(El2ModInfo {
                    mod_id: item.mod_id,
                    nr_pages: item.nr_pages,
                    hyp_va: item.hyp_va,
                    init_hyp_va: item.init_hyp_va,
                    hook_flags: item.hook_flags,
                    exec_pages: item.exec_pages,
                    mod_name: decode_fixed_cstr(&item.mod_name),
                });
            }
            out
        }

        pub fn el2_mod_call_with_aux(
            &self,
            mod_id: u32,
            cmd: u32,
            args: [u64; 4],
            aux_buf: Option<&mut [u8]>,
            aux_flags: u32,
        ) -> El2ModCallOutcome {
            let (aux_ptr, aux_len, flags) = match aux_buf {
                Some(slice) if !slice.is_empty() => {
                    (slice.as_mut_ptr() as usize as u64, slice.len() as u32, aux_flags)
                }
                _ => (0u64, 0u32, RURIHV_AUX_NONE),
            };
            let mut call = RuriHvEl2ModCall {
                mod_id,
                cmd,
                args,
                result: [0; 2],
                status: 0,
                aux_user_ptr: aux_ptr,
                aux_len,
                aux_flags: flags,
            };
            let rc = unsafe {
                rurihv_prctl(
                    RURIHV_PR_EL2_MOD_CALL,
                    &mut call as *mut RuriHvEl2ModCall as usize,
                    0,
                    0,
                )
            };
            let code = match rc {
                Ok(_) => 0,
                Err(e) => e,
            };
            El2ModCallOutcome {
                rc: code,
                status: call.status,
                result: call.result,
            }
        }

        pub fn sync_boot_bundle(&self, bundle: &[u8]) -> Result<(), i32> {
            if bundle.is_empty() {
                return Err(-22);
            }
            unsafe {
                rurihv_prctl(
                    RURIHV_PR_SYNC_BOOT_BUNDLE,
                    bundle.as_ptr() as usize,
                    bundle.len(),
                    0,
                )?;
            }
            Ok(())
        }

        pub fn boot_guard_ctl(&self, cmd: u32) -> Result<i32, i32> {
            let ret = unsafe { rurihv_prctl(RURIHV_PR_BOOT_GUARD, cmd as usize, 0, 0)? };
            Ok(ret as i32)
        }
    }
}

#[cfg(not(any(target_os = "linux", target_os = "android")))]
mod os_dev {
    use super::*;

    pub struct KernelDeviceTransport;

    impl KernelDeviceTransport {
        pub fn try_open(_path: &str, _session_key: &[u8; 32]) -> Result<Self, i32> {
            Err(-38)
        }

        pub fn query_core_info(&self) -> Result<RuriHvCoreInfo, i32> {
            Err(-38)
        }

        pub fn set_scope_uids(&self, _uids: &[u32]) -> Result<(), i32> {
            Err(-38)
        }

        pub fn resolve_module_base_ex(
            &self,
            _tgid: u32,
            _fallback_uid: u32,
            _module_name: &str,
        ) -> Result<u64, i32> {
            Err(-38)
        }

        pub fn drain_events(&mut self, _max_items: usize) -> Vec<RuriHvEvent> {
            Vec::new()
        }

        pub fn el2_insmod(&self, _mod_name: &str, _image: &[u8]) -> El2InsmodOutcome {
            El2InsmodOutcome {
                rc: -38,
                mod_id: 0,
                init_rc: 0,
                hyp_va: 0,
                nr_pages: 0,
                err_msg: "unsupported host OS".into(),
            }
        }

        pub fn el2_rmmod(&self, _mod_id: u32) -> Result<(), i32> {
            Err(-38)
        }

        pub fn el2_lsmod(&self) -> Vec<El2ModInfo> {
            Vec::new()
        }

        pub fn el2_mod_call_with_aux(
            &self,
            _mod_id: u32,
            _cmd: u32,
            _args: [u64; 4],
            _aux_buf: Option<&mut [u8]>,
            _aux_flags: u32,
        ) -> El2ModCallOutcome {
            El2ModCallOutcome {
                rc: -38,
                status: -38,
                result: [0; 2],
            }
        }

        pub fn sync_boot_bundle(&self, _bundle: &[u8]) -> Result<(), i32> {
            Err(-38)
        }

        pub fn boot_guard_ctl(&self, _cmd: u32) -> Result<i32, i32> {
            Err(-38)
        }
    }
}

pub use os_dev::KernelDeviceTransport;
