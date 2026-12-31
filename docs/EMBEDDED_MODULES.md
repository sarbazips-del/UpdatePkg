# The embedded SCE modules inside onix-hub.elf (v18) — first-person findings

Status: **first-person, reproducible** — everything below was measured on the
reference binaries in this environment (ELF sha256
`a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768`, ZIP
`5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0`; both
verified byte-for-byte against the release metadata). Reproduce with:

```bash
python3 tools/extract_embedded.py <onix-hub.elf> <outdir>
```

## 1. Summary — what was found

The reference engine (`onix-hub.elf`) embeds **two complete PS5 executables**
in its `.rodata`, stored as SCE "fake-SELF" containers and each followed by a
length + SHA-256 manifest:

| module | file offset | size (B) | sha256 (manifest-verified) | identity |
|---|---|---|---|---|
| mod-a | `0x621700` | 633,094 (`0x9a906`) | `b44a986f2fa9903e74a34cbbd4681e899cd99196613652cd073ed11f2ca947c2` | the **AMPR runtime** ("ampr-emu"): PS5 kernel APR / page-remap / AIO worker |
| mod-b | `0x6bc060` | 775,312 (`0xbd610`) | `8320eb65c16565f42031b9d88b15a447039f0fd7e5694faf5f1cb84cafdba218` | **"ampr-emu-ng 0.4.0"**: the **Kraken codec** + AMPR-ng runtime + AMPRZDT1 zstd volumes |

This solves the "orphaned Kraken strings" puzzle from the previous round
(REVERSE_ENGINEERING_REPORT §19 / KRAKEN_FORMAT_NOTES): the
`kraken: …` error strings in the engine's `.rodata` are **not** garbage-
collected leftovers — they belong to **mod-b's data segment**. No code in the
outer ELF references them because the code that uses them is *inside the
embedded module (its own instructions reference its own data). The strings
sit back-to-back without NUL separators because the module references each
message as an explicit `(pointer, length)` pair.

Runtime paths seen in mod-b's strings confirm how the modules are used:
`/app0/kraken.image`, `/app0/ampr_emu.index(.bak/.tmp)`,
`/app0/ampr_assets.index`, `/app0/ampr_commands.bin`, `/app0/ampr_emu.log`,
`/data/ampr_cache` — the engine materializes these files at runtime (the
engine log line "NAPS span %u … Kraken decode failed (%s)" passes the
module's error text through `%s`, proving the module runs **in-process**).

## 2. Manifest structure (measured)

Each blob is followed, within a few bytes, by:

```
[u64 blob_length][64-char lowercase sha256 hex][zero padding to 0x60]
```

Verified first-hand: `sha256(data[off:off+len])` equals the hex string for
both modules, and the u64 equals the length. (The exact gap between blob end
and the u64 differs by a couple of bytes per blob — the extractor searches a
small window.)

## 3. The SELF container format (measured)

Both blobs share the exact container format of the app's `eboot.bin`
(same 16-byte header prefix `4f153d1d 00010112 01010000 60051005`):

```
+0x000  SCE header: magic 0x1D3D154F, version, flags, u32@0x10 = total size
+0x1A0  inner ELF header: ELF64/LE, OSABI=FreeBSD(9), e_type=ET_SCE_RELEXEC
        (0xFE18), e_machine=x86-64
+0x040  SELF segment table, 0x40-byte entries:
          +0x00 u32 tag     (slot index in the high nibble, 0x2804-style low bits)
          +0x08 u64 offset  (file offset within the SELF blob — authoritative!)
          +0x10 u64 size
          +0x18 u64 memsz   (== size in all observed entries)
          +0x20 u32 flags   (0x?10004 observed)
          +0x28 u64 end     (offset + size, rounded up to 0x10)
          +0x30 u64 alignment, +0x38 copy
```

**Key subtlety:** the inner ELF's program headers carry the *load* layout
(`p_offset` values like 0x4000/0xa0000 are NOT the stored offsets), while the
SELF segment table gives the *stored* offsets (mod-b: code at `0xf50`, data
at `0x996f0`, …). Pairing the SELF entries with the ELF `PT_LOAD`s in order
yields the mapping (mod-b):

| SELF offset | size | load VA |
|---|---|---|
| `0x0f50` | `0x98712` | `0x0` (code) |
| `0x996f0` | `0x0f7a0` | `0x9c000` (data — includes the error strings) |
| `0xa8eb0` | `0x01630` | `0xac000` |
| `0xaa560` | `0x0d374` | `0xb0000` |
| `0xb7920` | `0x05c78` | (SCE-style high-VA tail — not in the static image) |

`tools/extract_embedded.py` writes `.sce` (raw blob), `.elf` (inner ELF view)
and `.img` (reconstructed load image at true VAs) for each module.

## 4. Module identities

**mod-a — the AMPR runtime.** Strings: `ampr.commandLog.queue.state…`,
`apr.pack.open logical=%s fileId=%u vfd=0x%x size=0x%llx chunks=%u
firstPack=%u firstCodec=%u`, `apr.reactor.*` (native batch snapshots, AIO
submission, read chains), `ampr_pack_worker`, `AMPRCMD1` (the
`ampr_commands.bin` magic), plus kernel imports:
`sceKernelAprResolveFilepathsToIds*`, `sceKernelAprSubmitCommandBufferAndGetId`,
`sceKernelWriteRemapCommand`, `sceKernelWriteRemapIntoPrtCommand`,
`sceKernelWriteMapCommand2`, `sceKernelBatchMap`, `sceKernelMapDirectMemory`,
`sceKernelCreateEqueue`, `sceKernelAioSubmitReadCommandsMultiple`,
`sceKernelAioDeleteRequests`, `scePthreadAttrSetstacksize`…

→ **The "LZ4/ZSTD packs" feature is built on the PS5's native APR (page
remapping) subsystem**: pack volumes are indexed (`ampr_emu.index`,
`ampr_assets.index`), driven by command buffers (`ampr_commands.bin`,
`AMPRCMD1`), and served to the game through kernel page-remap + AIO by this
worker. This is *not* a userspace decompression loop — that is why our
own ONIXLZP1/ONIXZSP1 container (userspace, documented, roundtrip-tested)
is a functional analogue, not a format-compatible replacement
(REVERSE_ENGINEERING_REPORT §14 stands, now with the mechanism identified).

**mod-b — "ampr-emu-ng 0.4.0".** Self-identifies in its strings. Contains the
complete **Kraken codec** (see §5), the AMPR-ng runtime (equeue/video-out
events, save-data icon APIs, `sceKernelLoadStartModuleForSysmodule`), and the
**AMPRZDT1** zstd-volume parser (see §6).

## 5. The Kraken decoder inside mod-b — function map

Disassembly of the reconstructed load image (`mod-b.img`; functions located
via rip-relative xrefs to the error strings — all 41 messages are referenced
exactly once or twice, which validated the VA mapping):

| load VA | size | role (from its error strings + call graph) |
|---|---|---|
| `0x75d00` | ~0x1d0 | **block classifier**: dst-size window, sparse/stored blocks, 0x20000 halves |
| `0x75ed0` | ~0x1e60 | **half decoder**: seed, excess header, arrays, the LZ copy loop ("literal run overruns" ×21 refs), offset/length consumption |
| `0x77d30` | ~0x320 | **array reader**: array headers (raw + entropy forms) |
| `0x78050` | ~0x60 | helper (4 call sites in the half decoder) |
| `0x780b0` | ~0x570 | **length-stream decoder** ("length missing", "bad length code") |
| `0x78620` | ~0xa70 | **offset-stream decoder** ("offset beyond a block", "bad offset code") |
| `0x79090` | ~0x1670 | **Huffman table builder** (all "bad/empty/oversubscribed/incomplete/single-symbol Huffman …" diagnostics) |
| `0x7a700` | ~0x380 | Huffman "table run" helper (called by the builder) |
| `0x7aa80` | ~0x8d0 | **Huffman array split** ("truncated Huffman array", "bad Huffman split", "Huffman streams do not meet") |
| `0x7b350` | ~0x1f0 | **AMPRZDT1 volume header parser** (§6) |

The framing layers (classifier, half header, array headers) are implemented
in `src/engine/kraken.c` as validators with the reference's exact
diagnostics; the entropy layer (Huffman split + the "fuzzy" bit reader +
offset/length streams) is mapped but **not reconstructed yet** — those
validators stop and say so honestly.

### 5.1 Block classifier (ref `0x75d00`) — pinned rules

Arguments (from the classifier + its caller): `dst_len` (decompressed size),
`chunk_span` (stored bytes of the whole chunk), `half_span` (stored bytes of
the half being decoded), `flags`, `dst`, `src`…

1. `dst_len` must be in **[1, 0x40000]** — the check is
   `dst_len - 0x40001 >u (2^64-0x40001)` → reject → *"a block of this length
   is not a Kraken block"* (0 = nothing to decode is handled by the caller;
   > 256 KiB is not a Kraken block).
2. `chunk_span == 0` → sparse path: if `half_span != 0` or `flags != 0` →
   *"a block stored in no bytes is not a sparse block"*; otherwise the
   reference **memsets `dst` to `dst_len` zeros** and succeeds.
3. `chunk_span > 0x80000` **or** `chunk_span < half_span` → *"a block's
   stored span is not a Kraken block"*.
4. Half size = `min(dst_len, 0x20000)`; halves are decoded with window
   offsets 0 and 0x20000 (second-half flag bits are 3 and `flags >= 0x10`).
5. Single-half chunk (`dst_len <= 0x20000`) with `half_span != chunk_span` →
   *"kraken: unexpected odd half"*.

### 5.2 Half-payload header (ref `0x75ed0`, seed path) — pinned layout

For the first half (flag bit 1 set), the half's compressed span is:

```
[0..8)    8 raw "seed" literals == the first 8 output bytes of the half
[8]       H0:
            H0 > 0xBF                -> "kraken: expected the excess framing"
            excess = H0 & 0x3F
            if excess > 0x1F:  excess += span[9] << 5 ; hdr_len = 10
            else:                                    hdr_len = 9
[hdr_len, hdr_len+excess)   the "excess" stream
[after that)                the entropy arrays (§5.3)
```

Guards in reference order: `span_len < 8` → *"kraken: truncated seed"*;
`span_len < 0x15` → *"kraken: chunk too short"*;
`excess > span_len - hdr_len` → *"kraken: excess overruns the chunk"*.

This reconciles with the ooz-corpus observation ("`8c 06 …` then 8 seed
bytes"): the 8-byte **block header** (`8c 06 …`) is parsed by the PFSC/NAPS
layer *before* this decoder sees the span; what this decoder receives starts
at the seed. (The ooz corpus is the **official** Oodle codec; this module is
the reference's **own** "Onix Kraken" codec — see
docs/KRAKEN_FORMAT_NOTES.md for the two-codec picture.)

### 5.3 Array header (ref `0x77d30`) — pinned layout

At `pos` with `avail = span_end - pos`:

```
b0 = span[pos]; type = (b0 >> 4) & 7; bit7 = b0 & 0x80

avail < 2                       -> "kraken: truncated array"
type not in {0, 2}              -> "kraken: unsupported array type"

TYPE 0 — raw byte array:
  bit7 set: 2-byte form: size = ((b0 & 0xF) << 8) | b1
  b0 < 4:   3-byte form: size = (b0 << 16) | (b1 << 8) | b2
  else (b0 in [4, 0xF], bit7 clear) -> "kraken: bad array size"
  size > half_len, or the raw bytes overrun the span
                                -> "kraken: array larger than a valid half allows"
  (reference status 0: raw array, no entropy coding)

TYPE 2 — entropy-coded array (Huffman):
  5-byte header packing two 18-bit values (v1, v2);
  v1 > v2 or v2 >= half_len     -> "kraken: bad Huffman array size"
  the Huffman table body follows and is decoded by ref 0x79090
  (builder) / 0x7aa80 (split) — NOT reconstructed yet.
```

(A type-0 array whose size exceeds the half bound raises a 32-byte binary
message at ref VA `0x9cd00` — the only non-ASCII diagnostic; its exact text
is not yet extracted.)

## 6. AMPRZDT1 — the AMPR zstd volume header (ref `0x7b350`) — pinned layout

*Second correction 2026-12-31 (later round):* the magic is
**`AMPRZDT1`** ('D' = 0x44) — the `movabs $0x3154445a52504d41` at
`0x7b350` decodes to AMPRZDT1 and "AMPRZST1" appears nowhere in any of
the three binaries. This file originally recorded "AMPRZST1" (a
misreading of that same movabs). The whole AMPR family — CMD1, PAK4,
DAT3, ZDT1, IDX3, both index dialects, the FNV path hash and the CRC
derivation with its caveat — is now pinned in **`docs/AMPR_FORMATS.md`**,
with reference-verified validators in `src/engine/ampr.c`.

The parser validates a 0x40-byte header with **CLMUL-accelerated IEEE
CRC-32** (a `pclmulqdq` folding chain, then four byte-wise rounds through
the IEEE table at load-image VA `0xa0904` — `00000000 77073096 EE0E612C…`).
*Correction 2026-12-31 (cross-session check):* this was first recorded as
"CRC32C/Castagnoli" on the assumption that `pclmulqdq` implies Castagnoli —
it does not; the referenced table is IEEE and the Castagnoli constant is
absent from the whole module. See docs/HANDOFF_2026-12-31.md §3.2:

```
+0x00  magic "AMPRZDT1" (u64 LE 0x3154445a52504d41)
+0x08  u32 version == 1
+0x0C  u32 header size == 0x40
+0x10  u32 field A            (must be < B)
+0x14  u32 field B            (in [1, 0x1000])
+0x18  u32 / +0x1B u32 / +0x1F u64 / +0x27 u8 — copied to the out struct
+0x28  u64 volume size        (in [1, 0xFFFEFFC0] — exact wrap-check decoded)
+0x30  u64 reserved == 0
+0x38  u64 reserved == 0
+0x3C  u32 CRC — the CRC-32 chain over the header lands on 0xFFFFFFFF
       ("volume header" / "ampr_zstd-volume header values" on mismatch)
```

This is the header of the reference's `ampr_zstd` pack volumes — a concrete,
verified piece of the AMPR format family (alongside `AMPRCMD1` command
buffers in mod-a).

## 7. What this changes for the reconstruction

* The Kraken decoder is **not lost source** — it is a disassemblable,
  self-contained module that we can now extract deterministically. The
  framing layers are already reimplemented and unit-tested
  (`src/engine/kraken.c`, `tests/unit_engines.c`); the entropy layer has a
  precise target (the function map above) instead of a dead end.
* The AMPR runtime architecture is now identified at the kernel-API level;
  format-compatible LZ4/ZSTD pack *volumes* would mean implementing the
  index/command/volume formats (`AMPRCMD1`, `AMPRZDT1`, the index schemas)
  and, for in-game serving, the kernel page-remap flow — the latter only
  verifiable on console hardware.
* `eboot.bin` (the 42 MB app) uses the same SELF container; its huge inner
  ELF (≈42 MB, `ET_SCE_EXEC` 0xFE10) is the React/native-UI app and was not
  dissected this round.
