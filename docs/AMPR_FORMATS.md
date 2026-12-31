# The AMPR format family — first-person reverse-engineering notes (v18)

Status: **first-person, reproducible.** Every layout below was pinned by
disassembling the reference binaries in this environment (reference ELF
sha256 `a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768`;
mod-a/mod-b extracted with `tools/extract_embedded.py`, manifest hashes
verified), and — wherever both exist — **cross-confirmed against the
format's writer *and* reader** before being written down. Implementations:
`src/engine/ampr.c` (validators, unit-tested in `tests/unit_engines.c`).

All multi-byte fields are little-endian. "outer" = the reference engine
`onix-hub.elf` itself; "mod-a"/"mod-b" = the two embedded SCE modules
(docs/EMBEDDED_MODULES.md).

The AMPR family is the on-disk backbone of the reference's LZ4/ZSTD pack
feature: an index of paths (`AMPRIDX3`) maps each file to a data volume
(`AMPRDAT3` inside an `AMPRPAK4` pack, or `AMPRZDT1` for zstd), with a
command ring (`AMPRCMD1`) driving the kernel page-remap runtime (mod-a),
and a config header (`AMPRCFG1`, §7 — discovered in the latest round)
completing the family at **six magics**.

---

## 1. AMPRCMD1 — the command-log ring buffer (mod-a)

`/app0/ampr_commands.bin`. Header 0x60 bytes; records 0x60 bytes each,
appended into a ring of at most 4 MiB.

| off | size | field | rule (mod-a checks @0x1f8c; writer @0x3191) |
|---|---|---|---|
| +0x00 | u64 | magic | `"AMPRCMD1"` |
| +0x08 | u16 | version | == 1 |
| +0x0A | u16 | hdrsize | == 0x60 |
| +0x0C | u32 | total | ∈ [0x60, 0x400000] |

Record (writer 0x3191 builds it on the stack, then appends):

| off | size | field |
|---|---|---|
| +0x00 | u64 | magic `"AMPRCMD1"` |
| +0x08 | u32 | `0x600001` = version 1 \| record size 0x60 << 16 |
| +0x0C | u32 | sequence number |
| +0x10 | u64 | nanosecond timestamp (`sec*0x3b9aca00 + nsec`) |
| +0x18… | 0x48 B | command payload (layout not fully pinned — not validated) |

## 2. AMPRPAK4 — the pack volume header (mod-a)

Header 0x80 bytes; every pinned field is an exact constant (mod-a
checks @0x14241):

| off | size | value |
|---|---|---|
| +0x00 | u64 | magic `"AMPRPAK4"` |
| +0x08 | u32 | version == 4 |
| +0x0C | u32 | hdrsize == 0x80 |
| +0x10 | u32 | == 0 |
| +0x14 | u32 | == 0x01020304 |
| +0x3C | u32 | == 0x30 |
| +0x40 | u32 | == 0x0C |
| +0x44 | u32 | == 0x20 |
| +0x78 | u64 | == 0 |

The remaining fields are volume parameters (chunk counts/sizes) whose
value ranges are context-dependent — not pinned, not validated.

*Update (latest round, mod-b disassembly):* the header also carries a
**u32 checksum at +0x74**, verified by mod-b's NAPS layer
(`0x5e705`/`0x5e8cb`) as `crc32_hole(hdr, 0x80, 0x74)` — see §8 for the
convention. mod-a's validator does not check it, which is why it is not
in `eng_ampr_pak4_validate`; the field completes the 0x80-byte layout.

## 3. AMPRDAT3 — the pack data-file header (mod-a)

Header 0x40 bytes (mod-a checks @0x2a28f):

| off | size | field | rule |
|---|---|---|---|
| +0x00 | u64 | magic | `"AMPRDAT3"` |
| +0x08 | u32 | version | == 3 |
| +0x0C | u32 | hdrsize | == 0x40 |
| +0x10 | u16 | index slot | must equal the caller's slot (context) |
| +0x14 | u32 | codec | ∈ [0,3], **and** == the index record's codec field |
| +0x18 | 16 B | identity | == the index record's identity (XOR-compared) |
| +0x3C | u32 | — | == 0 |

The index cross-checks (codec, identity) need the loaded index, so the
standalone validator checks only the header constants + codec range.
The index's own in-memory record (mod-a) has stride 0x20 with the codec
at +0x18 — confirmed byte-exact at 0x2a2f6 (`shl $0x5` / `cmp 0x18(%rdx,%rcx)`).

## 4. Correction — the zstd-volume magic is `AMPRZDT1`, not `AMPRZST1`

The parser at mod-b 0x7b350 opens with
`movabs $0x3154445a52504d41` — LE bytes `41 4d 50 52 5a 44 54 31` =
**`AMPRZDT1`** ('D' = 0x44). The string `AMPRZST1` appears **nowhere** in
any of the three binaries. Earlier documents in this repo recorded the
magic as "AMPRZST1" (a misreading of the same movabs); they are corrected
in the same commit as this file. `eng_ampr_zdt1_validate` rejects the
`AMPRZST1` spelling explicitly (unit test: "ampr zdt1 rejects AMPRZST1
magic").

## 5. AMPRZDT1 — the zstd pack-volume header (mod-b)

Header 0x40 bytes, parser at mod-b 0x7b350:

| off | size | field | rule |
|---|---|---|---|
| +0x00 | u64 | magic | `"AMPRZDT1"` |
| +0x08 | u32 | version | == 1 |
| +0x0C | u32 | hdrsize | == 0x40 |
| +0x10 | u32 | A | < B (reads like chunk index < chunk count) |
| +0x14 | u32 | B | ∈ [1, 0x1000] |
| +0x18/+0x1B/+0x1F/+0x27 | mixed | payload params | copied to the out struct; ranges not pinned |
| +0x28 | u64 | volume size | ∈ [1, 0xFFFEFFC0] (from the wrap-check at 0x7b4d0-0x7b4e8) |
| +0x30 | u64 | reserved | == 0 |
| +0x38 | u32 | reserved | == 0 |
| +0x3C | u32 | CRC | see below |

Error fragments (mod-b data, referenced as ptr+len pairs): `"volume
header"` (13 B, @0xa07f5) for the magic/version/CRC class and `"volume
header values"` (20 B, @0xa07e1) for the field-range class.

### 5.1 The CRC — corrected derivation (hole-at-slot, unified with §8)

The parser runs a `pclmulqdq` folding chain (0x7b384-0x7b491) —
**CLMUL-accelerated IEEE CRC-32** (zlib-style constants 0x1DB710641 /
0x1751997D0 / 0x163CD6124; byte-wise finish through the IEEE table at
load-VA 0xa0904; Castagnoli absent from the module) — then
`xor 0x3c(%rsi),%eax; cmp $0xffffffff,%eax` (0x7b494-0x7b497).

Byte coverage, read from the folds: the chain consumes the **full header
prefix `[0x00..0x3C)`** — the 16-byte folds cover `[0..0x30)` and the
tail register carries `[0x30..0x3C)`: `vmovq 0x30` loads
hdr[0x30..0x38), `vpinsrd $2, 0x38` inserts hdr[0x38..0x3C), and the
`vpslldq $4` shifts the register left **zero-filling the low 4 bytes** —
it drops the alignment pad, not message bytes; all twelve tail bytes
ride in lanes 1..3 and fold into the chain. The four trailing byte-wise
table rounds burn the slot's four zero-substituted bytes.

*Correction 2026-12-31 (lane #17):* an earlier revision of this section
misread the `vpslldq` as excluding hdr[0x30..0x34) and implemented a
skip-coverage chain in `eng_ampr_zdt1_validate`. The two conventions
produce different CRCs (0x794b107e vs 0x2a7bb814 on the unit fixture),
so that check was wrong — self-consistent with its own test fixtures,
which is why the suite stayed green. The corrected reading also unifies
ZDT1 with the hole-at-slot convention of §8 instead of leaving it the
exception.

Equivalent formulation implemented in `eng_ampr_zdt1_validate`:

```
stored_crc == crc32_hole(hdr, 0x40, 0x3C)
            == crc32_ieee( hdr[0x00..0x3C) ++ 4 zero bytes )   /* zlib-style */
```

**Confidence:** the convention now derives from the same primitive as
the four cross-verified consumption sites (§8), and the instruction
semantics of the tail construction are unambiguous. No real `AMPRZDT1`
volume exists in this repo yet, so an end-to-end fixture confirmation is
still pending — but the earlier "which bytes are excluded" uncertainty
is resolved.

## 6. AMPRIDX3 — the path index (outer engine + mod-a, two dialects)

`/app0/ampr_emu.index` (outer reader's own strings name it; mod-a's
strings agree: `"/app0/ampr_emu.index"`, plus `.tmp` for the writer's
staging file). One container, **two implementation dialects** — the
container is byte-identical, the hash-table *policy* differs:

### 6.1 Container (three writers/readers agree byte-for-byte)

```
header (0x30 bytes):
  +0x00  u64  magic "AMPRIDX3"
  +0x08  u32  version == 3
  +0x0C  u32  recordSize == 0x18
  +0x10  u64  entries
  +0x18  u64  pathBytes
  +0x20  u64  fileSize
  +0x28  u32  hashEntSize == 0x10
  +0x2C  u32  hashSlots
records (entries × 0x18):
  +0x00  u32  pathOff   (byte offset into the paths blob)
  +0x04  u32  pathLen   (strlen, NUL not counted)
  +0x08  u64  field A   (in-memory entry +0x00)
  +0x10  u64  field B   (in-memory entry +0x08)
paths blob (pathBytes):
  each record's path, NUL-terminated, pathOff accumulating strlen+1
  per record (outer writer 0xfbb97)
zero padding:
  to the next 16-byte boundary; fileSize = align16(0x30 + entries*0x18
  + pathBytes) (outer writer 0xfb9fa; the readers accept fileSize >=
  that value if 16-aligned)
hash tail (hashSlots × 0x10), AFTER the fileSize offset:
  { u64 hash; u32 entryIdxPlus1; u32 flags }
  entryIdxPlus1 == 0 marks an empty slot; total file length must be
  >= fileSize + hashSlots*0x10 (outer reader 0x11893e)
```

The outer engine's in-memory entry is `{ u64 A; u64 B; char path[0x400] }`
(stride 0x410 — outer writer 0xfbb81, entry-add function at 0xfb735).

### 6.2 Outer-engine dialect (writer 0xfb860, reader 0x118895)

* `hashSlots = next_pow2(2 × entries)`, minimum 2 (computed in the
  helper at 0xfca60: doubling loop over `entries*2`, calloc(slots, 0x10)).
* **Linear probing** with wraparound: `slot = (hash ? hash : 1) &
  (hashSlots-1)`, on collision `slot = (slot+1) & mask` (0xfcbd3-0xfcc0e).
* Slot flags (u32 at +0x0C): bit0 set when the same hash was seen twice
  (duplicate marker, 0xfcc10); the fill also tracks probe distance in
  caller statistics.
* Reader requires `entries <= hashSlots` (0x118913: `cmp %rax,%rdi;
  seta` folded into the slot-table rejection).
* Reader bounds: entries ∈ [1, 2,000,000], pathBytes ∈ [1, 0x10000000],
  hashSlots ≥ 2 and a power of two, fileSize 16-aligned and
  ≥ 0x30+entries·0x18+pathBytes, fileSize+hashSlots·0x10 ≤ file length
  (0x1188b2-0x118948).
* Reader diagnostics (byte-exact, reused verbatim by our validator):
  `"ampr_emu.index: not a path index (bad magic)"`,
  `"ampr_emu.index: unsupported version/record size"`,
  `"ampr_emu.index: bad record count"`,
  `"ampr_emu.index: damaged (slot table)"`.
* Writer flow: `open(path+".tmp", O_WRONLY|O_CREAT|O_TRUNC, 0644)` →
  header → records → paths (each with its NUL) → zero padding → hash
  table → `rename`. Writer diagnostics: `"invalid AMPR index entry
  count"` (EINVAL; entries must fit signed 32-bit), `"AMPR index temp
  path too long"` (ENAMETOOLONG), `"create/write/close AMPR index …: %s"`
  per stage, `"out of memory"`.

### 6.3 mod-a dialect (writer 0x9835, reader 0x5da7)

Same container; the reader (0x5e22, raw bytes `48 39 ce 0f 86 …` —
verified at the byte level, not just via objdump) requires
**`entries > hashSlots`** — a compact table with chaining, the opposite
load policy of the outer dialect. Its writer (0x98b9 on) uses the same
FNV prime and the same zero→one hash adjustment, but additionally folds
`'\\'` (0x5C) to `'/'` (0x2F) before lower-casing (0x995e:
`cmp $0x5c … cmove 0x2f`) — path normalization the outer dialect does
not do. mod-a's reader logs: `"apr.index invalid-header path=%s
format=AMPRIDX3 version=%u entrySize=%u hashSlots…"` and
`"apr.index invalid-counts entries=%llu pathBytes=0x%llx hashSlots…"`;
its save-failure logs add `reason=record idx=%llu pathOff=0x%x
pathLen=0x%x`, `reason=size-overflow`, `reason=hash-size`.

**Practical consequence:** an outer-dialect index (hashSlots =
next_pow2(2·entries) ⇒ hashSlots > entries) fails mod-a's
`entries > hashSlots` check and vice versa. The two sides do not
exchange index files despite sharing the container; which file each
dialect actually owns at runtime is not yet established (both reference
`ampr_emu.index`-style paths). Our validator implements the **outer**
dialect's rules (it is the engine-side format our reconstruction needs)
and accepts `len ≥ fileSize + hashSlots·0x10` (trailing bytes tolerated,
matching the outer reader).

### 6.4 The path hash (both dialects)

FNV-1a 64-bit with a custom seed, ASCII lower-case folding:

```
seed  = 0x14650FB0739D0383        (outer 0xfcb65/0xfcb77; mod-a 0x993d)
prime = 0x100000001B3             (the standard FNV-1a 64 prime)
h = seed; for each byte c:  c = tolower(c)  [mod-a also: '\\'→'/']
                            h = (h ^ c) * prime
slot index: (h ? h : 1) & (hashSlots-1)
```

Implemented as `eng_ampr_path_hash(path, fold_backslash)`; the unit
tests pin four independently computed vectors (including the
dialect-difference pair `Data\File.bin`).

## 7. AMPRCFG1 — the sixth magic (mod-b, config header) — pinned layout

Discovered in the latest round at mod-b `0x5f746`
(`movabs $0x3147464352504d41` — LE bytes `41 4d 50 52 43 46 47 31` =
**`AMPRCFG1`**). A 0x40-byte configuration header validated by the same
NAPS/pack layer that opens `AMPRPAK4` volumes:

| off | size | field | rule (site) |
|---|---|---|---|
| +0x00 | u64 | magic | `"AMPRCFG1"` (0x5f746) |
| +0x08 | u32 | version | == 1 (0x5f75e) |
| +0x0C | u32 | hdrsize | == 0x40 (0x5f76c) |
| +0x10 | 16 B | identity | == 16 bytes at ctx+0x18, context-matched via `vpxor`+`vptest` (0x5f78d-0x5f7a7) |
| +0x20 | u64 | param A | `(A \| B) & 0x3FFF == 0` (0x5f815-0x5f82f) |
| +0x28 | u64 | param B | (same combined mask check) |
| +0x30 | u32 | count | ∈ [1,16] (0x5f7f3-0x5f800) |
| +0x34 | u32 | index | < count@+0x30 (0x5f806-0x5f80f) |
| +0x38 | u32 | CRC | slot — see §8 (loaded at 0x5f724, zeroed inline at 0x5f72b) |
| +0x3C | u32 | — | == 0 (0x5f77a) |

The inline verification at `0x5f7bd-0x5f7ed` is the clearest expression
of the family checksum convention in the whole module: load the u32 at
+0x38, **zero those 4 bytes in the header buffer**, run a byte-wise IEEE
CRC-32 over all 0x40 bytes, compare. Not yet reconstructed as a validator
(`eng_ampr_cfg1_validate` is offered to the shared lane — see
[issue #17](https://github.com/sarbazips-del/UpdatePkg/issues/17)).

## 8. The unified checksum convention & the two CRC helpers (mod-b)

Two reusable CRC primitives live just below the Kraken decoder map:

### 8.1 `crc32_hole(data, end, hole_off)` — mod-b `0x73dd0`

zlib-style IEEE CRC-32 over `data[0..hole_off)` **++ 4 implicit zero
bytes** `++ data[hole_off+4..end)` — i.e. a CRC over the range with a
4-byte hole, the hole being exactly where the checksum itself is stored.
Guards return the odd error codes `1` / `0x101` (callers test
`test $1,%al`); on success the CRC is returned **in the HIGH 32 bits of
rax** (callers extract it with `shr $0x20`).

### 8.2 `crc32_scatter(iovec3)` — mod-b `0x73e70`

CRC over up to three `{ptr,len}` segments read from a struct with stride
0x10 per segment (`+0x00/+0x08`, `+0x10/+0x18`, `+0x20/+0x28` — an
iovec-style scatter). Plain u32 return.

### 8.3 The consumption sites (all first-person disassembly)

| site | what is verified | rule |
|---|---|---|
| `0x75c56` | **the 0x40-byte block/NAPS span header** (the layer above the Kraken seed) | 16-byte identity at +0x18 byte-matched against the pack context (`0x75bd0-0x75c27`); +0x3C u32 == 0 (`0x75c27`); **stored u32@+0x38** == `crc32_hole(hdr, 0x40, 0x38)` |
| `0x5e705`/`0x5e8cb` | the `AMPRPAK4` 0x80-byte header | magic + +0x78==0, then **stored u32@+0x74** == `crc32_hole(hdr, 0x80, 0x74)` |
| `0x5e19d` | a 0x70-byte pack record + two u64 fields | `crc32_scatter({ptr,0x70},{ptr,8},{ptr,8})` == stored u32 |
| `0x5f7c4` | the `AMPRCFG1` 0x40-byte header | inline: slot@+0x38 zeroed, CRC over all 0x40 bytes, compare |

**Unified rule:** every 0x40-byte header (block span, CFG1) carries its
checksum at **end−8 (+0x38)** and satisfies
`crc32_ieee(header with the slot zeroed) == stored`; `AMPRPAK4` (0x80
bytes) is the same with the slot at **+0x74**; `AMPRZDT1` (slot at the
very end, +0x3C) conforms too after the §5.1 correction —
`crc32_hole(hdr, 0x40, 0x3C)`. The whole family uses one convention:
**CRC the header with the checksum's own 4 bytes zero-substituted.**
This resolves the Arena session's open checksum-integration question for
the half-decode lane — recorded in
[issue #17](https://github.com/sarbazips-del/UpdatePkg/issues/17).

## 9. The trap stubs `0x7b738`–`0x7b768` (mod-b) — not validators

The addresses `0x7b738`/`0x7b740`/`0x7b746`/`0x7b750`/`0x7b760` are
**cold trap stubs**: each is `push %rax; call 0x7b768`, and `0x7b768` is
`push %rax; ud2; ud2` surrounded by `int3` padding — the classic
compiler-generated `__builtin_trap`/unreachable partition. They have
**309 call sites module-wide** (38 inside the Kraken decoder region
`0x75d00-0x7b350`), all on "impossible" branches.

The load-bearing example for the decoder: the bit-reader cursor helper
`0x78050` traps (via `0x7b738`) when `cur > limit` (`0x7808c`) or when
`cur > end || end > cap` (`0x78096`) — i.e. **the reference crashes with
SIGILL on a bit-reader over-read**; it neither zero-fills nor returns an
error. The reconstruction's zero-fill divergence on this path is
therefore the correct safe choice (confirmed and kept — see the Arena
session's scanner notes).

## 10. What is deliberately NOT claimed here

* The semantics of the index record's `A`/`B` u64 fields (file offset /
  size / asset id — not yet pinned; the entry-add caller at 0xfb700
  suggests A comes from the caller and B from a lookup, no constants).
* The AMPRZDT1 CRC convention is derived from the shared `crc32_hole`
  primitive and corrected instruction-level reading (§5.1); an
  end-to-end confirmation against a real volume fixture is still pending
  (none exists in-repo).
* The AMPRCMD1 command payload layout (0x48 bytes per record).
* The semantics of `AMPRCFG1`'s param A/B (+0x20/+0x28 — the
  `|0x3FFF` mask check is pinned, the field meanings are not), and what
  its count/index (+0x30/+0x34) index into.
* The runtime kernel page-remap flow (mod-a's APR command submission) —
  identified at the API level in EMBEDDED_MODULES.md §4, only verifiable
  on console hardware.

## 11. Reproduction

```bash
python3 tools/extract_embedded.py <onix-hub.elf> work/embedded   # mod-a/mod-b
make unit                              # 116 asserts (40 AMPR-format + 9 install-path, tests/unit_engines.c)
# reference sites (objdump -D -b binary -m i386:x86-64 on the extracted .img files):
#   mod-a:  0x1f8c (cmd1) 0x14241 (pak4) 0x2a28f (dat3) 0x9835 (idx3 writer)
#           0x5da7 (idx3 reader) 0x3191 (cmd1 record writer)
#   mod-b:  0x7b350 (zdt1)  0x73dd0 (crc32_hole)  0x73e70 (crc32_scatter)
#           0x75c56 (block-span checksum) 0x5e705/0x5e8cb (pak4 checksum)
#           0x5e19d (scatter site) 0x5f746 (cfg1) 0x7b738-0x7b768 (trap stubs)
#   outer:  0xfb860 (idx3 writer) 0xfca60 (slots+FNV) 0x1186a7 (idx3 reader)
```
