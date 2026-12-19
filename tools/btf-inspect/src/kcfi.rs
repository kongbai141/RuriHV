// SPDX-License-Identifier: GPL-2.0-only
//! Direct raw machine-code KCFI `u32` extractor from ARM64 `Image` instructions and `[fn - 4]` prologues.
//! Strictly forbids manual signed-decimal two's-complement conversion.

pub fn read_prologue_kcfi_u32(image: &[u8], fn_file_offset: usize) -> Result<u32, String> {
    let off = fn_file_offset
        .checked_sub(4)
        .ok_or("function offset < 4")?;
    let bytes: [u8; 4] = image
        .get(off..off + 4)
        .ok_or_else(|| format!("function prologue KCFI out of bounds at 0x{fn_file_offset:x}"))?
        .try_into()
        .unwrap();
    Ok(u32::from_le_bytes(bytes))
}

/// Scans an AArch64 function body `[start_off..end_off)` for Clang KCFI indirect-call check sequences:
///   LDUR W16, [X?, #-4]     (opcode 0xB85FC010 mask 0xFFFFFC1F)
///   MOV/MOVK W17, #lo16     (MOVZ 0x52800000 or MOVK hw=0 0x72800000)
///   MOVK W17, #hi16, LSL#16 (MOVK hw=1 0x72A00000)
/// Returns `(callsite_file_offset, raw_u32_kcfi_hash)` pairs in instruction order.
pub fn extract_icall_kcfi_checks(image: &[u8], start_off: usize, end_off: usize) -> Vec<(usize, u32)> {
    let mut results = Vec::new();
    let limit = end_off.min(image.len());
    let mut pc = start_off;
    while pc + 12 <= limit {
        let i0 = u32::from_le_bytes(image[pc..pc + 4].try_into().unwrap());
        // LDUR Wt, [Xn, #-4]: size=10 (32-bit), 111 0 00 01 0 111111100 00 Rn Rt => 0xB85FC000
        if (i0 & 0xFFFF_FC00) == 0xB85F_C000 {
            // Look in the next 4 instructions for MOVZ/MOVK lo16 + MOVK hi16 into the comparison register
            let mut lo16: Option<(u32, u32)> = None; // (reg, val)
            for step in 1..=5 {
                let p = pc + step * 4;
                if p + 4 > limit {
                    break;
                }
                let insn = u32::from_le_bytes(image[p..p + 4].try_into().unwrap());
                let rd = insn & 0x1f;
                let imm16 = (insn >> 5) & 0xffff;
                // MOVZ Wd, #imm16, LSL #0 (0x52800000) or MOVK Wd, #imm16, LSL #0 (0x72800000)
                if (insn & 0xDFE0_0000) == 0x5280_0000 {
                    lo16 = Some((rd, imm16));
                } else if (insn & 0xFFE0_0000) == 0x72A0_0000 {
                    // MOVK Wd, #imm16, LSL #16
                    if let Some((lrd, lval)) = lo16 {
                        if lrd == rd {
                            let hash = (imm16 << 16) | lval;
                            results.push((pc, hash));
                            break;
                        }
                    }
                }
            }
        }
        pc += 4;
    }
    results
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn decode_real_arm64_kcfi_movk_sequence() {
        // Exact sequence from Image +0x13acf84 (call_hyp_perm_fault_handlers):
        //   LDUR W16, [X8, #-4]          -> 0xB85FC110
        //   MOVK W17, #0x3860            -> 0x72870C11
        //   MOVK W17, #0xAC9F, LSL #16   -> 0x72B593F1
        let mut code = Vec::new();
        code.extend_from_slice(&0xB85F_C110u32.to_le_bytes());
        code.extend_from_slice(&0x7287_0C11u32.to_le_bytes());
        code.extend_from_slice(&0x72B5_93F1u32.to_le_bytes());

        let hits = extract_icall_kcfi_checks(&code, 0, code.len());
        assert_eq!(hits, vec![(0, 0xac9f_3860)]);
    }

    #[test]
    fn read_prologue_word_exact_le_bytes() {
        let mut buf = vec![0u8; 16];
        buf[4..8].copy_from_slice(&0x9376_0c96u32.to_le_bytes());
        assert_eq!(read_prologue_kcfi_u32(&buf, 8).unwrap(), 0x9376_0c96);
    }
}
