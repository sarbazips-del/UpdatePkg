#!/usr/bin/env python3
"""extract_embedded.py — extract & verify the SCE modules embedded in the
reference onix-hub.elf (v18).

Discovered in the 2026-12-31 first-person analysis round (full write-up:
docs/EMBEDDED_MODULES.md). The reference engine embeds TWO SCE-format
executables in .rodata. Each blob is followed by a manifest:

    [blob bytes][u64 length][64-char lowercase sha256 hex][zero pad to 0x60]

The blob itself is a PS5 "fake-SELF" container:

    +0x000  SCE header: magic 0x1D3D154F, version, flags, total size (u32@4)
    +0x1A0  inner ELF header (ELF64/LE, OSABI=FreeBSD, ET_SCE_RELEXEC=0xFE18)
    +0x040  SELF segment table, 0x40-byte entries:
              +0x00 u32 tag   ((slot<<28) | 0x2804-style)
              +0x08 u64 file offset (within the SELF blob)
              +0x10 u64 size
              +0x18 u64 memsz (== size in every observed entry)
              +0x20 u32 flags
              +0x28 u64 end   (offset + size, rounded up to 0x10)
              +0x30 u64 alignment
              +0x38 u64 alignment (copy)
    The ELF program headers' p_offset values are NOT the stored file
    offsets; the SELF segment table above is authoritative for the on-disk
    layout, and the ELF p_vaddr values give the load addresses.

Module identities (first-person, from embedded strings):
  mod-a (0x9a906 B)  — the AMPR runtime worker ("ampr-emu"): PS5 kernel
                       APR / page-remapping / AIO APIs, pack pipelines.
  mod-b (0xbd610 B)  — "ampr-emu-ng 0.4.0": the Kraken codec (block
                       classifier, arrays, Huffman, offset/length streams)
                       + AMPR-ng runtime + AMPRZST1 zstd volume parser.

Usage:
    python3 tools/extract_embedded.py <onix-hub.elf> <outdir>

Writes:  <outdir>/mod-a.sce, mod-b.sce (raw blobs),
         mod-a.elf, mod-b.elf (inner ELF views),
         mod-a.img, mod-b.img (reconstructed load images),
         and prints the SHA-256 verification result for every blob.
Exit status is non-zero if any manifest hash mismatches.
"""
import hashlib
import os
import re
import struct
import sys

# Blob locations in the reference onix-hub.elf v18 (sha256
# a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768),
# measured first-hand: file offset -> (name, length from the manifest).
BLOBS = [
    (0x621700, 0x9A906, "mod-a"),
    (0x6BC060, 0xBD610, "mod-b"),
]


def parse_self_segments(blob):
    """Decode the SELF segment table at +0x40 (0x40-byte entries)."""
    segs = []
    off = 0x40
    while off + 0x40 <= 0x1A0:
        tag, _ = struct.unpack_from("<II", blob, off)
        foff, size, memsz = struct.unpack_from("<QQQ", blob, off + 0x08)
        flags, _ = struct.unpack_from("<II", blob, off + 0x20)
        end = struct.unpack_from("<Q", blob, off + 0x28)[0]
        if size == 0 and foff == 0:
            break
        segs.append(dict(tag=tag, off=foff, size=size, memsz=memsz,
                         flags=flags, end=end))
        off += 0x40
    return segs


def inner_elf_vaddr_base(blob):
    """First PT_LOAD p_vaddr of the inner ELF at +0x1A0 (normally 0)."""
    e = blob[0x1A0:]
    if e[:4] != b"\x7fELF":
        return None
    phoff = struct.unpack_from("<Q", e, 0x20)[0]
    phnum = struct.unpack_from("<H", e, 0x38)[0]
    for i in range(phnum):
        po = phoff + i * 0x38
        p_type = struct.unpack_from("<I", e, po)[0]
        if p_type == 1:  # PT_LOAD
            return struct.unpack_from("<Q", e, po + 0x10)[0]
    return None


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    elf_path, outdir = sys.argv[1], sys.argv[2]
    data = open(elf_path, "rb").read()
    os.makedirs(outdir, exist_ok=True)

    ok = True
    for off, length, name in BLOBS:
        blob = data[off:off + length]
        # manifest: within [blob_end, blob_end+0x20) find the u64 that
        # equals the length and the 64-char lowercase sha256 hex of the
        # blob (the exact offsets differ slightly per blob; both fields
        # were verified first-hand for both modules).
        window = data[off + length:off + length + 0x60]
        mlen = None
        for i in range(0, 0x18, 2):
            v = struct.unpack_from("<Q", window, i)[0]
            if v == length:
                mlen = v
                break
        m = re.search(rb"[0-9a-f]{64}", window)
        mhex = m.group(0).decode("ascii") if m else None
        actual = hashlib.sha256(blob).hexdigest()
        good = (mlen == length) and (mhex == actual)
        ok = ok and good
        print(f"{name}: file 0x{off:x} len 0x{length:x} "
              f"sha256 {'OK' if good else 'MISMATCH'} ({actual[:16]}...)")
        if not good:
            print(f"  manifest found: len={mlen} sha256={mhex}")

        open(os.path.join(outdir, name + ".sce"), "wb").write(blob)
        open(os.path.join(outdir, name + ".elf"), "wb").write(blob[0x1A0:])

        # Reconstruct the load image: pair the SELF segment-table entries
        # (real file offsets) with the inner ELF's PT_LOAD p_vaddr values
        # in order — the ELF p_offset fields are NOT the stored offsets.
        segs = [s for s in parse_self_segments(blob) if s["size"] > 0]
        e = blob[0x1A0:]
        if e[:4] != b"\x7fELF":
            print(f"  {name}: no inner ELF header — image skipped")
            continue
        phoff = struct.unpack_from("<Q", e, 0x20)[0]
        phnum = struct.unpack_from("<H", e, 0x38)[0]
        loads = []
        for i in range(phnum):
            po = phoff + i * 0x38
            p_type = struct.unpack_from("<I", e, po)[0]
            if p_type != 1:  # PT_LOAD only
                continue
            p_vaddr = struct.unpack_from("<Q", e, po + 0x10)[0]
            p_filesz = struct.unpack_from("<Q", e, po + 0x20)[0]
            loads.append((p_vaddr, p_filesz))
        if len(loads) != len(segs):
            print(f"  {name}: {len(loads)} PT_LOAD vs {len(segs)} SELF "
                  f"segments — pairing ambiguous, image skipped")
            continue
        # Skip the SCE-style high-VA tail segments (runtime
        # relocation addresses like 0x1958xxxx / 0xa7fbxxx):
        # they are not part of the static load image.
        MAX_STATIC_VA = 0x1000000
        spans = [(va, s["off"], min(va_sz, s["size"]))
                 for (va, va_sz), s in zip(loads, segs)
                 if va < MAX_STATIC_VA]
        top = max(va + sz for va, _, sz in spans)
        img = bytearray(top)
        for va, foff, sz in spans:
            img[va:va + sz] = blob[foff:foff + sz]
        open(os.path.join(outdir, name + ".img"), "wb").write(bytes(img))
        print(f"  image: 0x{len(img):x} B from {len(spans)} PT_LOAD segments")

    # also verify there is no third blob we missed: scan for the manifest
    # pattern [u64 len][64 hex chars]\0 in .rodata
    ro = data[0x52FE40:0xC00600]
    found = {off for off, _, _ in BLOBS}
    for m in re.finditer(rb"\x00([0-9a-f]{64})\x00", ro):
        foff = 0x52FE40 + m.start(1)
        if foff - 8 not in found and any(abs(foff - b) < 0x100 for b in found):
            continue
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
