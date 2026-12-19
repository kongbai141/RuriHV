#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Recovers kallsyms and __ksymtab/__kcrctab CRCs directly from an uncompressed
ARM64 Linux GKI `Image` binary.
"""

import argparse
import pathlib
import struct


def align_up(v: int, a: int = 8) -> int:
    return (v + a - 1) & ~(a - 1)


def recover(path: str | pathlib.Path) -> tuple[bytes, list[tuple[int, str, str]]]:
    img = pathlib.Path(path).read_bytes()
    digits = b"".join(bytes([d, 0]) for d in range(ord("0"), ord("9") + 1))
    from_pos = 0
    tok_info = None
    while True:
        doff = img.find(digits, from_pos)
        if doff < 0:
            break
        for s in range(align_up(max(0, doff - 32768)), doff + 1, 8):
            pos = s
            toks = []
            ok = True
            for idx in range(256):
                if idx == ord("0") and pos != doff:
                    ok = False
                    break
                z = img.find(b"\x00", pos, pos + 512)
                if z < 0 or z == pos:
                    ok = False
                    break
                tok = img[pos:z]
                if any(c < 0x20 or c > 0x7E for c in tok):
                    ok = False
                    break
                toks.append(tok)
                pos = z + 1
            if not ok:
                continue
            for al in (8, 4, 2):
                ioff = align_up(pos, al)
                if any(b != 0 for b in img[pos:ioff]):
                    continue
                exp = 0
                ok2 = True
                for i, t in enumerate(toks):
                    if struct.unpack_from("<H", img, ioff + i * 2)[0] != exp:
                        ok2 = False
                        break
                    exp += len(t) + 1
                if ok2:
                    tok_info = (toks, s, ioff)
                    break
            if tok_info:
                break
        if tok_info:
            break
        from_pos = doff + 1

    if tok_info is None:
        raise RuntimeError(f"kallsyms token table not found in {path}")
    toks, tok_off, idx_off = tok_info
    mpos = align_up(tok_off - 4 * 1024 * 1024)
    while mpos + 8 <= tok_off:
        m0, m1 = struct.unpack_from("<II", img, mpos)
        if m0 == 0 and 0x200 <= m1 <= 0x40000:
            markers = [m0, m1]
            p = mpos + 8
            while p + 4 <= tok_off:
                (v,) = struct.unpack_from("<I", img, p)
                d = v - markers[-1]
                if not (0x200 <= d <= 0x40000):
                    break
                markers.append(v)
                p += 4
            if len(markers) >= 8:
                min_c = (len(markers) - 1) * 256 + 1
                max_c = len(markers) * 256
                approx = (mpos - markers[-1]) & ~7
                for npos in range(approx, max(0, approx - 0x40000), -8):
                    cnt, pad = struct.unpack_from("<II", img, npos)
                    if pad == 0 and min_c <= cnt <= max_c:
                        pos = npos + 8
                        spans = []
                        ok3 = True
                        for i in range(cnt):
                            if i % 256 == 0 and (pos - (npos + 8)) != markers[i // 256]:
                                ok3 = False
                                break
                            ln = img[pos]
                            pos += 1
                            if ln & 0x80:
                                hi = img[pos]
                                pos += 1
                                if hi & 0x80:
                                    ok3 = False
                                    break
                                ln = (ln & 0x7F) | (hi << 7)
                            if ln == 0 or pos + ln > mpos:
                                ok3 = False
                                break
                            spans.append((pos, ln))
                            pos += ln
                        if ok3 and align_up(pos) == mpos:
                            offs_off = align_up(idx_off + 512)
                            syms = []
                            for i, (sp, sl) in enumerate(spans):
                                raw = b"".join(toks[b] for b in img[sp : sp + sl])
                                (o_u,) = struct.unpack_from("<I", img, offs_off + i * 4)
                                (o_s,) = struct.unpack_from("<i", img, offs_off + i * 4)
                                off = o_u if o_s >= 0 else (-1 - o_s)
                                syms.append((off, chr(raw[0]), raw[1:].decode("latin1")))
                            return img, syms
        mpos += 8
    raise RuntimeError(f"kallsyms names table not found in {path}")


def extract_image_ksymtab_crcs(img_path: pathlib.Path) -> dict[str, int]:
    img, syms = recover(img_path)
    sym_dict = {n: off for off, _, n in syms}
    out: dict[str, int] = {}
    for sec in ("__ksymtab", "__ksymtab_gpl"):
        s_off = sym_dict.get(f"__start_{sec}")
        e_off = sym_dict.get(f"__stop_{sec}")
        c_off = sym_dict.get(f"__start_{sec.replace('ksymtab', 'kcrctab')}")
        if not s_off or not e_off or not c_off:
            continue
        cnt = (e_off - s_off) // 12
        for i in range(cnt):
            p = s_off + i * 12
            _, nm_rel, _ = struct.unpack_from("<iii", img, p)
            nm_pos = p + 4 + nm_rel
            z = img.find(b"\x00", nm_pos)
            name = img[nm_pos:z].decode("latin1", "ignore")
            (crc,) = struct.unpack_from("<I", img, c_off + i * 4)
            out[name] = crc
    return out


def main() -> None:
    ap = argparse.ArgumentParser(description="Inspect kallsyms from an uncompressed ARM64 GKI Image")
    ap.add_argument("image", type=pathlib.Path, help="Path to uncompressed ARM64 Image")
    ap.add_argument("--filter", default="rurihv", help="Symbol substring filter (default: rurihv)")
    args = ap.parse_args()

    _, syms_s = recover(args.image)
    print(f"Recovered {len(syms_s)} kallsyms entries from {args.image}")
    syms_sorted = sorted(syms_s, key=lambda x: x[0])
    for idx, (off, k, n) in enumerate(syms_sorted):
        if args.filter in n and "speculative" not in n:
            sz = syms_sorted[idx + 1][0] - off if idx + 1 < len(syms_sorted) else 0
            print(f"  +0x{off:07x} (sz 0x{sz:04x}) {k} {n}")


if __name__ == "__main__":
    main()
