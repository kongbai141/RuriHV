// SPDX-License-Identifier: GPL-2.0-only
//! Pure-Rust ARM64 `Image` `kallsyms` recovery supporting Linux 6.4+ (`kallsyms_seqs_of_names`).

use std::collections::{BTreeMap, HashMap, HashSet};

const ARM64_IMAGE_MAGIC_OFFSET: usize = 0x38;
const ARM64_IMAGE_MAGIC: &[u8; 4] = b"ARM\x64";
const ARM64_IMAGE_SIZE_OFFSET: usize = 0x10;
const ALIGN8: usize = 8;
const TOKEN_COUNT: usize = 256;
const TOKEN_INDEX_SIZE: usize = TOKEN_COUNT * 2;
const MAX_TOKEN_LEN: usize = 512;
const MARKER_SEARCH_WINDOW: usize = 4 * 1024 * 1024;
const NAME_TAIL_SEARCH: usize = 0x40000;

#[derive(Clone, Debug)]
pub struct KernelSymbol {
    pub address: u64,
    pub kind: u8,
    pub name: String,
}

pub struct KallsymsTable {
    pub image_base: u64,
    pub image_size: usize,
    pub entries: Vec<KernelSymbol>,
    by_name: HashMap<String, Vec<usize>>,
    by_norm: HashMap<String, Vec<usize>>,
}

fn align_up(v: usize, a: usize) -> usize {
    (v + a - 1) & !(a - 1)
}

fn read_u32(buf: &[u8], off: usize) -> Option<u32> {
    Some(u32::from_le_bytes(buf.get(off..off.checked_add(4)?)?.try_into().ok()?))
}

fn read_i32(buf: &[u8], off: usize) -> Option<i32> {
    Some(i32::from_le_bytes(buf.get(off..off.checked_add(4)?)?.try_into().ok()?))
}

fn read_u64(buf: &[u8], off: usize) -> Option<u64> {
    Some(u64::from_le_bytes(buf.get(off..off.checked_add(8)?)?.try_into().ok()?))
}

fn normalize_sym(name: &str) -> &str {
    let base = name.split('$').next().unwrap_or(name);
    let base = base.split(".llvm.").next().unwrap_or(base);
    base.strip_suffix(".cfi_jt").unwrap_or(base)
}

pub fn parse_arm64_image_size(image: &[u8]) -> Result<usize, String> {
    if image.get(ARM64_IMAGE_MAGIC_OFFSET..ARM64_IMAGE_MAGIC_OFFSET + 4)
        != Some(ARM64_IMAGE_MAGIC.as_slice())
    {
        return Err("missing ARM64 Image magic at +0x38".to_owned());
    }
    let sz = read_u64(image, ARM64_IMAGE_SIZE_OFFSET).ok_or("truncated image_size")? as usize;
    if sz == 0 {
        return Err("ARM64 image_size is zero".to_owned());
    }
    Ok(sz)
}

fn parse_token_table_at(
    image: &[u8],
    start: usize,
    expected_digit_off: usize,
) -> Option<(Vec<Vec<u8>>, usize)> {
    let mut tokens = Vec::with_capacity(TOKEN_COUNT);
    let mut pos = start;
    for idx in 0..TOKEN_COUNT {
        if idx == b'0' as usize && pos != expected_digit_off {
            return None;
        }
        let tail = image.get(pos..image.len().min(pos + MAX_TOKEN_LEN + 1))?;
        let len = tail.iter().position(|&b| b == 0)?;
        if len == 0 || len > MAX_TOKEN_LEN {
            return None;
        }
        let tok = &tail[..len];
        if tok.iter().any(|&b| !(0x20..=0x7e).contains(&b)) {
            return None;
        }
        tokens.push(tok.to_vec());
        pos += len + 1;
    }
    for align in [8usize, 4, 2] {
        let idx_off = align_up(pos, align);
        if image.get(pos..idx_off)?.iter().any(|&b| b != 0) {
            continue;
        }
        let mut expected = 0usize;
        let mut ok = true;
        for (i, tok) in tokens.iter().enumerate() {
            let Some(entry_off) = idx_off.checked_add(i * 2) else {
                ok = false;
                break;
            };
            let Some(bytes) = image.get(entry_off..entry_off + 2) else {
                ok = false;
                break;
            };
            let recorded = u16::from_le_bytes(bytes.try_into().ok()?) as usize;
            if recorded != expected {
                ok = false;
                break;
            }
            expected += tok.len() + 1;
        }
        if ok {
            return Some((tokens, idx_off));
        }
    }
    None
}

fn find_token_tables(image: &[u8]) -> Vec<(Vec<Vec<u8>>, usize, usize)> {
    let mut digits = Vec::with_capacity(20);
    for d in b'0'..=b'9' {
        digits.push(d);
        digits.push(0);
    }
    let mut found = BTreeMap::new();
    let mut from = 0usize;
    while from + digits.len() <= image.len() {
        let Some(rel) = image[from..].windows(digits.len()).position(|w| w == digits.as_slice()) else {
            break;
        };
        let doff = from + rel;
        let earliest = doff.saturating_sub((b'0' as usize) * (MAX_TOKEN_LEN + 1));
        let mut s = align_up(earliest, ALIGN8);
        while s <= doff {
            if let Some((toks, idx_off)) = parse_token_table_at(image, s, doff) {
                found.insert(s, (toks, s, idx_off));
            }
            s += ALIGN8;
        }
        from = doff + 1;
    }
    found.into_values().collect()
}

fn read_markers(image: &[u8], start: usize, limit: usize) -> Vec<u32> {
    if start % ALIGN8 != 0 || start + 8 > limit {
        return Vec::new();
    }
    let (Some(m0), Some(m1)) = (read_u32(image, start), read_u32(image, start + 4)) else {
        return Vec::new();
    };
    if m0 != 0 || !(0x200..=0x40000).contains(&m1) {
        return Vec::new();
    }
    let mut out = vec![m0, m1];
    let mut pos = start + 8;
    while out.len() < 4096 && pos + 4 <= limit {
        let Some(v) = read_u32(image, pos) else { break };
        let Some(d) = v.checked_sub(*out.last().unwrap()) else { break };
        if !(0x200..=0x40000).contains(&d) {
            break;
        }
        out.push(v);
        pos += 4;
    }
    if out.len() >= 8 { out } else { Vec::new() }
}

fn parse_name_spans(
    image: &[u8],
    names_off: usize,
    count: usize,
    markers_off: usize,
    markers: &[u32],
) -> Option<Vec<(usize, usize)>> {
    if count == 0 || markers.len() != count.div_ceil(256) {
        return None;
    }
    let mut spans = Vec::with_capacity(count);
    let mut pos = names_off;
    for i in 0..count {
        if i % 256 == 0 && pos.checked_sub(names_off)? != markers[i / 256] as usize {
            return None;
        }
        let mut len = *image.get(pos)? as usize;
        pos += 1;
        if len & 0x80 != 0 {
            let hi = *image.get(pos)? as usize;
            if hi & 0x80 != 0 {
                return None;
            }
            len = (len & 0x7f) | (hi << 7);
            pos += 1;
        }
        if len == 0 || len > 0x3fff || pos + len > markers_off {
            return None;
        }
        spans.push((pos, len));
        pos += len;
    }
    if align_up(pos, ALIGN8) != markers_off || image[pos..markers_off].iter().any(|&b| b != 0) {
        return None;
    }
    Some(spans)
}

fn decode_names(image: &[u8], spans: &[(usize, usize)], tokens: &[Vec<u8>]) -> Option<Vec<(u8, String)>> {
    const SYM_TYPES: &[u8] = b"aAbBcCdDeEfFgGiInNpPrRsStTuUvVwW?-";
    let mut out = Vec::with_capacity(spans.len());
    for &(pos, len) in spans {
        let enc = image.get(pos..pos + len)?;
        let mut buf = Vec::with_capacity(len * 2);
        for &idx in enc {
            buf.extend_from_slice(tokens.get(idx as usize)?);
        }
        let (&kind, rest) = buf.split_first()?;
        if rest.is_empty() || !SYM_TYPES.contains(&kind) {
            return None;
        }
        out.push((kind, String::from_utf8(rest.to_vec()).ok()?));
    }
    let set: HashSet<&str> = out.iter().map(|(_, s)| s.as_str()).collect();
    if !set.contains("_text") || !set.contains("_end") || !set.contains("init_task") {
        return None;
    }
    Some(out)
}

fn decode_addresses(
    image: &[u8],
    image_size: usize,
    names: &[(u8, String)],
    offsets_off: usize,
    rel_base_off: usize,
) -> Option<(u64, Vec<KernelSymbol>)> {
    let count = names.len();
    let offsets_end = offsets_off.checked_add(count * 4)?;
    if rel_base_off < offsets_end
        || rel_base_off + 8 > image.len()
        || image[offsets_end..rel_base_off].iter().any(|&b| b != 0)
    {
        return None;
    }
    let rel_base = read_u64(image, rel_base_off)?;
    if (rel_base >> 48) != 0xffff || (rel_base & 0xfff) != 0 {
        return None;
    }

    let signed: Vec<i32> = (0..count).map(|i| read_i32(image, offsets_off + i * 4)).collect::<Option<_>>()?;
    let neg_cnt = signed.iter().filter(|&&v| v < 0).count();
    let addrs: Vec<u64> = if neg_cnt * 2 >= count {
        signed
            .into_iter()
            .map(|off| {
                if off < 0 {
                    u64::try_from(i128::from(rel_base) - 1 - i128::from(off)).ok()
                } else {
                    u64::try_from(off).ok()
                }
            })
            .collect::<Option<_>>()?
    } else {
        (0..count)
            .map(|i| rel_base.checked_add(u64::from(read_u32(image, offsets_off + i * 4)?)))
            .collect::<Option<_>>()?
    };

    if addrs.windows(2).any(|w| w[0] > w[1]) {
        return None;
    }
    let text_va = addrs.iter().zip(names).find(|(_, (_, n))| n == "_text").map(|(&a, _)| a)?;
    let end_va = addrs.iter().zip(names).find(|(_, (_, n))| n == "_end").map(|(&a, _)| a)?;
    if text_va != rel_base || end_va.checked_sub(text_va)? != image_size as u64 {
        return None;
    }

    let entries = addrs
        .into_iter()
        .zip(names)
        .map(|(address, (kind, name))| KernelSymbol {
            address,
            kind: *kind,
            name: name.clone(),
        })
        .collect();
    Some((text_va, entries))
}

impl KallsymsTable {
    pub fn recover(image: &[u8]) -> Result<Self, String> {
        let image_size = parse_arm64_image_size(image)?;
        for (tokens, tok_off, idx_off) in find_token_tables(image) {
            let lower = tok_off.saturating_sub(MARKER_SEARCH_WINDOW);
            let mut mpos = align_up(lower, ALIGN8);
            while mpos + 8 <= tok_off {
                let markers = read_markers(image, mpos, tok_off);
                if !markers.is_empty() {
                    let min_cnt = (markers.len() - 1) * 256 + 1;
                    let max_cnt = markers.len() * 256;
                    if let Some(approx) = mpos.checked_sub(*markers.last().unwrap() as usize) {
                        let stop = approx.saturating_sub(NAME_TAIL_SEARCH);
                        let mut npos = approx & !(ALIGN8 - 1);
                        while npos >= stop {
                            let cnt = read_u32(image, npos).unwrap_or(0) as usize;
                            let pad_ok = image.get(npos + 4..npos + 8) == Some(&[0u8; 4]);
                            if pad_ok && (min_cnt..=max_cnt).contains(&cnt) {
                                if let Some(spans) = parse_name_spans(image, npos + 8, cnt, mpos, &markers) {
                                    if let Some(names) = decode_names(image, &spans, &tokens) {
                                        let new_offs = align_up(idx_off + TOKEN_INDEX_SIZE, ALIGN8);
                                        let new_base = align_up(new_offs + cnt * 4, ALIGN8);
                                        let old_base = npos.saturating_sub(8);
                                        let old_offs = old_base.saturating_sub(align_up(cnt * 4, 8));
                                        for (oo, bo) in [(new_offs, new_base), (old_offs, old_base)] {
                                            if let Some((image_base, entries)) =
                                                decode_addresses(image, image_size, &names, oo, bo)
                                            {
                                                return Ok(Self::build(image_base, image_size, entries));
                                            }
                                        }
                                    }
                                }
                            }
                            if npos < ALIGN8 {
                                break;
                            }
                            npos -= ALIGN8;
                        }
                    }
                }
                mpos += ALIGN8;
            }
        }
        Err("failed to recover kallsyms table from ARM64 Image".to_owned())
    }

    fn build(image_base: u64, image_size: usize, entries: Vec<KernelSymbol>) -> Self {
        let mut by_name: HashMap<String, Vec<usize>> = HashMap::new();
        let mut by_norm: HashMap<String, Vec<usize>> = HashMap::new();
        for (i, sym) in entries.iter().enumerate() {
            by_name.entry(sym.name.clone()).or_default().push(i);
            by_norm.entry(normalize_sym(&sym.name).to_owned()).or_default().push(i);
        }
        Self {
            image_base,
            image_size,
            entries,
            by_name,
            by_norm,
        }
    }

    pub fn resolve(&self, name: &str) -> Result<&KernelSymbol, String> {
        if let Some(idxs) = self.by_name.get(name) {
            if let Some(&first) = idxs.first() {
                return Ok(&self.entries[first]);
            }
        }
        if let Some(idxs) = self.by_norm.get(normalize_sym(name)) {
            if let Some(&first) = idxs.first() {
                return Ok(&self.entries[first]);
            }
        }
        Err(format!("kallsyms symbol '{name}' not found"))
    }

    pub fn file_offset(&self, sym: &KernelSymbol) -> Result<usize, String> {
        let off = sym
            .address
            .checked_sub(self.image_base)
            .ok_or_else(|| format!("symbol '{}' below _text", sym.name))?;
        Ok(off as usize)
    }
}
