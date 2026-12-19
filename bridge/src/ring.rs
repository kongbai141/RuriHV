// SPDX-License-Identifier: GPL-2.0-only
//! Shared-memory lock-free SPSC ring buffer structures & consumer (`uapi/abi.h`).

use std::alloc::{alloc_zeroed, dealloc, Layout};
use std::ptr::NonNull;
use std::sync::atomic::{AtomicU64, Ordering};

pub const RURIHV_EVENT_AUX_MAX: usize = 200;

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct RuriHvRingHdr {
    pub write_idx: u64,
    pub read_idx: u64,
    pub slot_mask: u32,
    pub slot_size: u32,
    pub dropped_events: u64,
    pub pad: [u8; 32],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct RuriHvEvent {
    pub timestamp: u64,
    pub thread_id: u64,
    pub tag: u32,
    pub esr_ec: u32,
    pub pc: u64,
    pub fault_addr: u64,
    pub sp_el0: u64,
    pub pstate: u64,
    pub regs: [u64; 31],
    pub aux_len: u32,
    pub flags: u32,
    pub aux_data: [u8; RURIHV_EVENT_AUX_MAX],
}

impl RuriHvEvent {
    pub const fn zeroed() -> Self {
        Self {
            timestamp: 0,
            thread_id: 0,
            tag: 0,
            esr_ec: 0,
            pc: 0,
            fault_addr: 0,
            sp_el0: 0,
            pstate: 0,
            regs: [0; 31],
            aux_len: 0,
            flags: 0,
            aux_data: [0; RURIHV_EVENT_AUX_MAX],
        }
    }
}

const _: () = assert!(std::mem::size_of::<RuriHvRingHdr>() == 64);
const _: () = assert!(std::mem::size_of::<RuriHvEvent>() == 512);

pub struct OwnedRingBuffer {
    ptr: NonNull<u8>,
    layout: Layout,
    capacity: u32,
}

unsafe impl Send for OwnedRingBuffer {}
unsafe impl Sync for OwnedRingBuffer {}

impl OwnedRingBuffer {
    pub fn new(capacity: u32) -> Option<Self> {
        if capacity < 2 || !capacity.is_power_of_two() {
            return None;
        }
        let total_bytes = std::mem::size_of::<RuriHvRingHdr>()
            + (capacity as usize) * std::mem::size_of::<RuriHvEvent>();
        let layout = Layout::from_size_align(total_bytes, 64).ok()?;
        let raw = unsafe { alloc_zeroed(layout) };
        let ptr = NonNull::new(raw)?;

        unsafe {
            let hdr = ptr.as_ptr() as *mut RuriHvRingHdr;
            std::ptr::write(
                hdr,
                RuriHvRingHdr {
                    write_idx: 0,
                    read_idx: 0,
                    slot_mask: capacity - 1,
                    slot_size: std::mem::size_of::<RuriHvEvent>() as u32,
                    dropped_events: 0,
                    pad: [0; 32],
                },
            );
        }

        Some(Self {
            ptr,
            layout,
            capacity,
        })
    }

    pub fn base_ptr(&mut self) -> *mut u8 {
        self.ptr.as_ptr()
    }

    pub const fn capacity(&self) -> u32 {
        self.capacity
    }

    pub fn consumer(&self) -> RingConsumer {
        unsafe { RingConsumer::attach(self.ptr.as_ptr(), self.capacity).unwrap() }
    }
}

impl Drop for OwnedRingBuffer {
    fn drop(&mut self) {
        unsafe {
            dealloc(self.ptr.as_ptr(), self.layout);
        }
    }
}

#[derive(Clone, Copy)]
pub struct RingConsumer {
    hdr: *mut RuriHvRingHdr,
    slots: *const RuriHvEvent,
    mask: u64,
}

unsafe impl Send for RingConsumer {}

impl RingConsumer {
    /// # Safety
    /// `base` must point to at least `64 + capacity * 512` valid bytes aligned to 64 bytes.
    pub unsafe fn attach(base: *mut u8, capacity: u32) -> Option<Self> {
        if base.is_null() || capacity < 2 || !capacity.is_power_of_two() {
            return None;
        }
        if (base as usize) % std::mem::align_of::<RuriHvRingHdr>() != 0 {
            return None;
        }
        let hdr = base as *mut RuriHvRingHdr;
        let slots = base.add(std::mem::size_of::<RuriHvRingHdr>()) as *const RuriHvEvent;
        Some(Self {
            hdr,
            slots,
            mask: (capacity - 1) as u64,
        })
    }

    pub fn pending(&self) -> u64 {
        unsafe {
            let w = (*(&(*self.hdr).write_idx as *const u64 as *const AtomicU64))
                .load(Ordering::Acquire);
            let r = (*(&(*self.hdr).read_idx as *const u64 as *const AtomicU64))
                .load(Ordering::Relaxed);
            w.wrapping_sub(r)
        }
    }

    pub fn dropped_events(&self) -> u64 {
        unsafe {
            (*(&(*self.hdr).dropped_events as *const u64 as *const AtomicU64))
                .load(Ordering::Relaxed)
        }
    }

    pub fn pop(&mut self) -> Option<RuriHvEvent> {
        unsafe {
            let write_atom = &*(&(*self.hdr).write_idx as *const u64 as *const AtomicU64);
            let read_atom = &*(&(*self.hdr).read_idx as *const u64 as *const AtomicU64);

            let r = read_atom.load(Ordering::Relaxed);
            let w = write_atom.load(Ordering::Acquire);
            if r == w {
                return None;
            }
            let slot_idx = (r & self.mask) as usize;
            let ev = std::ptr::read(self.slots.add(slot_idx));
            read_atom.store(r.wrapping_add(1), Ordering::Release);
            Some(ev)
        }
    }

    pub fn drain_batch(&mut self, max_items: usize) -> Vec<RuriHvEvent> {
        let mut out = Vec::new();
        while out.len() < max_items {
            match self.pop() {
                Some(ev) => out.push(ev),
                None => break,
            }
        }
        out
    }
}
