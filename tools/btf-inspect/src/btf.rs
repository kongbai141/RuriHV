// SPDX-License-Identifier: GPL-2.0-only
//! Pure-Rust vmlinux `.BTF` v1 parser with recursive anonymous struct/union member resolution.

const BTF_MAGIC: u16 = 0xeb9f;
const BTF_VERSION: u8 = 1;
const BTF_HEADER_SIZE: usize = 24;

const BTF_KIND_INT: u8 = 1;
const BTF_KIND_PTR: u8 = 2;
const BTF_KIND_ARRAY: u8 = 3;
const BTF_KIND_STRUCT: u8 = 4;
const BTF_KIND_UNION: u8 = 5;
const BTF_KIND_ENUM: u8 = 6;
const BTF_KIND_FWD: u8 = 7;
const BTF_KIND_TYPEDEF: u8 = 8;
const BTF_KIND_VOLATILE: u8 = 9;
const BTF_KIND_CONST: u8 = 10;
const BTF_KIND_RESTRICT: u8 = 11;
const BTF_KIND_FUNC: u8 = 12;
const BTF_KIND_FUNC_PROTO: u8 = 13;
const BTF_KIND_VAR: u8 = 14;
const BTF_KIND_DATASEC: u8 = 15;
const BTF_KIND_FLOAT: u8 = 16;
const BTF_KIND_DECL_TAG: u8 = 17;
const BTF_KIND_TYPE_TAG: u8 = 18;
const BTF_KIND_ENUM64: u8 = 19;

#[derive(Clone, Copy, Debug)]
struct BtfType {
    kind: u8,
    vlen: u16,
    kflag: bool,
    name_off: u32,
    size_or_type: u32,
    payload_off: usize,
}

pub struct BtfBlob<'a> {
    data: &'a [u8],
    pub file_offset: usize,
    pub total_size: usize,
    str_start: usize,
    str_end: usize,
    types: Vec<BtfType>,
}

fn read_u16(buf: &[u8], off: usize) -> Option<u16> {
    Some(u16::from_le_bytes(buf.get(off..off.checked_add(2)?)?.try_into().ok()?))
}

fn read_u32(buf: &[u8], off: usize) -> Option<u32> {
    Some(u32::from_le_bytes(buf.get(off..off.checked_add(4)?)?.try_into().ok()?))
}

fn payload_len(kind: u8, vlen: u16) -> Option<usize> {
    let n = usize::from(vlen);
    match kind {
        BTF_KIND_INT | BTF_KIND_VAR | BTF_KIND_DECL_TAG => Some(4),
        BTF_KIND_PTR
        | BTF_KIND_FWD
        | BTF_KIND_TYPEDEF
        | BTF_KIND_VOLATILE
        | BTF_KIND_CONST
        | BTF_KIND_RESTRICT
        | BTF_KIND_FUNC
        | BTF_KIND_FLOAT
        | BTF_KIND_TYPE_TAG => Some(0),
        BTF_KIND_ARRAY => Some(12),
        BTF_KIND_STRUCT | BTF_KIND_UNION | BTF_KIND_DATASEC | BTF_KIND_ENUM64 => n.checked_mul(12),
        BTF_KIND_ENUM | BTF_KIND_FUNC_PROTO => n.checked_mul(8),
        _ => None,
    }
}

impl<'a> BtfBlob<'a> {
    pub fn parse_at(data: &'a [u8], file_offset: usize) -> Result<Self, String> {
        let magic = read_u16(data, file_offset).ok_or("truncated BTF magic")?;
        let version = *data.get(file_offset + 2).ok_or("truncated BTF version")?;
        let flags = *data.get(file_offset + 3).ok_or("truncated BTF flags")?;
        let hdr_len = read_u32(data, file_offset + 4).ok_or("truncated BTF hdr_len")? as usize;
        if magic != BTF_MAGIC || version != BTF_VERSION || flags != 0 || hdr_len < BTF_HEADER_SIZE {
            return Err(format!(
                "invalid BTF header at 0x{file_offset:x}: magic=0x{magic:04x} ver={version} flags={flags}"
            ));
        }

        let hdr_end = file_offset.checked_add(hdr_len).ok_or("hdr_end overflow")?;
        let type_off = read_u32(data, file_offset + 8).ok_or("type_off")? as usize;
        let type_len = read_u32(data, file_offset + 12).ok_or("type_len")? as usize;
        let str_off = read_u32(data, file_offset + 16).ok_or("str_off")? as usize;
        let str_len = read_u32(data, file_offset + 20).ok_or("str_len")? as usize;

        let types_start = hdr_end.checked_add(type_off).ok_or("types_start")?;
        let types_end = types_start.checked_add(type_len).ok_or("types_end")?;
        let str_start = hdr_end.checked_add(str_off).ok_or("str_start")?;
        let str_end = str_start.checked_add(str_len).ok_or("str_end")?;
        if types_end > data.len() || str_end > data.len() || str_len == 0 {
            return Err("BTF section out of image bounds".to_owned());
        }

        let mut types = Vec::new();
        let mut pos = types_start;
        while pos < types_end {
            let name_off = read_u32(data, pos).ok_or("type name_off")?;
            let info = read_u32(data, pos + 4).ok_or("type info")?;
            let size_or_type = read_u32(data, pos + 8).ok_or("type size_or_type")?;
            let kind = ((info >> 24) & 0x1f) as u8;
            let vlen = (info & 0xffff) as u16;
            let kflag = ((info >> 31) & 1) != 0;
            let payload_off = pos + 12;
            let plen = payload_len(kind, vlen)
                .ok_or_else(|| format!("unknown BTF kind {kind} at 0x{pos:x}"))?;
            let next = payload_off.checked_add(plen).ok_or("payload overflow")?;
            if next > types_end {
                return Err("BTF type payload truncated".to_owned());
            }
            types.push(BtfType {
                kind,
                vlen,
                kflag,
                name_off,
                size_or_type,
                payload_off,
            });
            pos = next;
        }

        let total_size = str_end - file_offset;
        Ok(Self {
            data,
            file_offset,
            total_size,
            str_start,
            str_end,
            types,
        })
    }

    pub fn type_count(&self) -> usize {
        self.types.len()
    }

    fn get_type(&self, type_id: u32) -> Option<BtfType> {
        if type_id == 0 {
            return None;
        }
        self.types.get((type_id as usize).checked_sub(1)?).copied()
    }

    fn get_str(&self, off: u32) -> Option<&'a str> {
        let s = self.str_start.checked_add(off as usize)?;
        if s >= self.str_end {
            return None;
        }
        let slice = &self.data[s..self.str_end];
        let nul = slice.iter().position(|&b| b == 0)?;
        std::str::from_utf8(&slice[..nul]).ok()
    }

    fn peel_modifiers(&self, mut type_id: u32) -> Option<(u32, BtfType)> {
        for _ in 0..32 {
            let t = self.get_type(type_id)?;
            match t.kind {
                BTF_KIND_TYPEDEF
                | BTF_KIND_VOLATILE
                | BTF_KIND_CONST
                | BTF_KIND_RESTRICT
                | BTF_KIND_TYPE_TAG => {
                    type_id = t.size_or_type;
                }
                _ => return Some((type_id, t)),
            }
        }
        None
    }

    pub fn find_struct_id(&self, name: &str) -> Result<u32, String> {
        for (idx, t) in self.types.iter().enumerate() {
            if t.kind == BTF_KIND_STRUCT {
                if let Some(n) = self.get_str(t.name_off) {
                    if n == name {
                        return Ok((idx + 1) as u32);
                    }
                }
            }
        }
        Err(format!("BTF struct '{name}' not found"))
    }

    pub fn struct_size(&self, name: &str) -> Result<u32, String> {
        let id = self.find_struct_id(name)?;
        let t = self.get_type(id).ok_or("invalid struct id")?;
        Ok(t.size_or_type)
    }

    pub fn member_byte_offset(&self, struct_name: &str, member_name: &str) -> Result<u32, String> {
        let id = self.find_struct_id(struct_name)?;
        let bit_off = self
            .find_member_bit_offset(id, member_name, 0)?
            .ok_or_else(|| format!("member '{struct_name}.{member_name}' not found in BTF"))?;
        if bit_off % 8 != 0 {
            return Err(format!(
                "member '{struct_name}.{member_name}' is bitfield at bit {bit_off}"
            ));
        }
        Ok(bit_off / 8)
    }

    fn find_member_bit_offset(
        &self,
        type_id: u32,
        target: &str,
        depth: usize,
    ) -> Result<Option<u32>, String> {
        if depth > 8 {
            return Ok(None);
        }
        let Some((_, t)) = self.peel_modifiers(type_id) else {
            return Ok(None);
        };
        if t.kind != BTF_KIND_STRUCT && t.kind != BTF_KIND_UNION {
            return Ok(None);
        }
        for i in 0..usize::from(t.vlen) {
            let moff = t.payload_off + i * 12;
            let m_name_off = read_u32(self.data, moff).ok_or("member name_off")?;
            let m_type = read_u32(self.data, moff + 4).ok_or("member type")?;
            let raw_off = read_u32(self.data, moff + 8).ok_or("member offset")?;
            let bit_off = if t.kflag { raw_off & 0x00ff_ffff } else { raw_off };
            let m_name = self.get_str(m_name_off).unwrap_or("");
            if m_name == target {
                return Ok(Some(bit_off));
            }
            if m_name.is_empty() {
                if let Some(sub) = self.find_member_bit_offset(m_type, target, depth + 1)? {
                    return Ok(Some(bit_off + sub));
                }
            }
        }
        Ok(None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_synthetic_btf_struct_with_anon_union() {
        // String table: "\0task_struct\0pid\0tgid\0"
        let strs = b"\0task_struct\0pid\0tgid\0";
        let mut types = Vec::new();
        // Type 1: INT (u32, 4 bytes)
        types.extend_from_slice(&0u32.to_le_bytes());
        types.extend_from_slice(&((BTF_KIND_INT as u32) << 24).to_le_bytes());
        types.extend_from_slice(&4u32.to_le_bytes());
        types.extend_from_slice(&32u32.to_le_bytes());
        // Type 2: anonymous UNION with `tgid` at bit 0
        types.extend_from_slice(&0u32.to_le_bytes());
        types.extend_from_slice(&(((BTF_KIND_UNION as u32) << 24) | 1).to_le_bytes());
        types.extend_from_slice(&4u32.to_le_bytes());
        types.extend_from_slice(&17u32.to_le_bytes()); // "tgid"
        types.extend_from_slice(&1u32.to_le_bytes());
        types.extend_from_slice(&0u32.to_le_bytes());
        // Type 3: STRUCT `task_struct` size 16: `pid` @ bit 32, anon union @ bit 64
        types.extend_from_slice(&1u32.to_le_bytes()); // "task_struct"
        types.extend_from_slice(&(((BTF_KIND_STRUCT as u32) << 24) | 2).to_le_bytes());
        types.extend_from_slice(&16u32.to_le_bytes());
        // member 0: pid @ 32 bits (4 bytes)
        types.extend_from_slice(&13u32.to_le_bytes()); // "pid"
        types.extend_from_slice(&1u32.to_le_bytes());
        types.extend_from_slice(&32u32.to_le_bytes());
        // member 1: anon @ 64 bits (8 bytes)
        types.extend_from_slice(&0u32.to_le_bytes());
        types.extend_from_slice(&2u32.to_le_bytes());
        types.extend_from_slice(&64u32.to_le_bytes());

        let mut blob = Vec::new();
        blob.extend_from_slice(&BTF_MAGIC.to_le_bytes());
        blob.push(BTF_VERSION);
        blob.push(0);
        blob.extend_from_slice(&(BTF_HEADER_SIZE as u32).to_le_bytes());
        blob.extend_from_slice(&0u32.to_le_bytes());
        blob.extend_from_slice(&(types.len() as u32).to_le_bytes());
        blob.extend_from_slice(&(types.len() as u32).to_le_bytes());
        blob.extend_from_slice(&(strs.len() as u32).to_le_bytes());
        blob.extend_from_slice(&types);
        blob.extend_from_slice(strs);

        let btf = BtfBlob::parse_at(&blob, 0).expect("valid synthetic BTF");
        assert_eq!(btf.struct_size("task_struct").unwrap(), 16);
        assert_eq!(btf.member_byte_offset("task_struct", "pid").unwrap(), 4);
        assert_eq!(btf.member_byte_offset("task_struct", "tgid").unwrap(), 8);
    }
}
