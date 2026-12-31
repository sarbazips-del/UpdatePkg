# Kraken / AMPR format notes (Phase 1 kickoff, 2026-12-30)

> **Update 2026-12-31 — the two-codec picture (first-person, reference
> binaries in hand).** The reference contains **two different Kraken
> codecs**, and the earlier notes conflated them:
>
> 1. **Official Oodle Kraken** — the retail PKG/PFS codec. Oracle: the ooz
>    corpus below (official-encoder streams). The whole-stream/block-1
>    observations in this file (u32 size prefix, `8c 06 …` block header +
>    8-byte seed) belong to **this** codec. Still not reconstructed;
>    `eng_kraken_decompress` fails honestly.
> 2. **"Onix Kraken"** — the reference's *own* codec
>    (`PKGB_SDK_META=kraken`, "SDK mode, Onix Kraken"), implemented inside
>    an SCE module **embedded in the engine's .rodata** ("ampr-emu-ng
>    0.4.0"). Extract it with `tools/extract_embedded.py`; the full write-up
>    — container format, module map, and the disassembly-verified framing —
>    is in **docs/EMBEDDED_MODULES.md**. The framing layers (block
>    classifier, half-payload header, array headers) are now implemented
>    and unit-tested in `src/engine/kraken.c` with the reference's exact
>    diagnostics; the entropy layer (Huffman split, "fuzzy" bit reader,
>    offset/length streams) is mapped to functions (EMBEDDED_MODULES §5)
>    and remains open.
>
> The "orphaned decoder strings" finding below is **superseded**: the
> strings are not orphans — they are the data segment of the embedded
> mod-b module (the code referencing them is inside the module, so no
> outer-ELF code references them).

Status: **decoder not yet implemented** — `src/engine/kraken.c` is an honest
scaffold (fails cleanly, never fakes success). This note records everything
proven first-hand so the bit-exact format work can resume without redoing
the recon. Reference material was analyzed in `/tmp/ref2` (not committed).

## What is proven (measured, not assumed)

### Test corpus and oracle

- Oracle decoder built from the public clean-room **ooz**
  project
  (powzix/ooz v7.0, GPL-3.0 — used strictly as a black-box oracle: streams
  were fed in, outputs compared; its source was **not** read or copied).
- Corpus: ooz `testdata/*.kraken` (official-encoder streams) — 12 files
  (dickens, mozilla, mr, nci, ooffice, osdb, reymont, samba, sao, webster,
  x-ray, xml), each also present as `.mermaid/.selkie/.leviathan/.bitknit/.lzna`
  for later phases. Decompressed outputs saved as oracle `.out` files with
  SHA-256 recorded in the session log (e.g. nci.out 33,553,445 B
  `fc63a317…e1635`, mr.out 9,970,564 B `68637ed5…4d53e6`).

### Whole-stream framing (testdata wrapper)

- Bytes `[0..4)` = decompressed size, plain little-endian u32 — exact for
  all 12 files. (This prefix is the ooz *test-harness* wrapper; the SDK API
  passes `dst_size` separately, so our engine API takes `dst_len` and
  expects **no** prefix. PS5 PKG entries must be checked during Phase 3.)
- The remainder is a sequence of independent blocks.

### Block 1 anatomy (all 12 files)

First-block bytes are `8c 06 XX a b YY c d` followed by **8 raw bytes that
are exactly the first 8 decompressed bytes** of the file:

| file | bytes 4..12 (after u32) | byte2 | byte5 |
|---|---|---|---|
| dickens | `8c 06 01 59 16 88 b8 4d` | 01 | 88 |
| mozilla | `8c 06 01 ba 61 80 41 ba` | 01 | 80 |
| mr | `8c 06 01 08 1b 80 6f fb` | 01 | 80 |
| nci | `8c 06 00 45 5a 88 23 45` | 00 | 88 |
| ooffice | `8c 06 01 f9 a2 88 f6 5c` | 01 | 88 |
| osdb | `8c 06 01 62 f1 88 bc a1` | 01 | 88 |
| reymont | `8c 06 00 ff 8f 88 85 5b` | 00 | 88 |
| samba | `8c 06 02 70 dc 88 b2 2a` | 02 | 88 |
| sao | `8c 06 02 b1 86 81 5e 71` | 02 | 81 |
| webster | `8c 06 01 18 8b 88 9a 38` | 01 | 88 |
| x-ray | `8c 06 02 64 41 81 41 26` | 02 | 81 |
| xml | `8c 06 00 37 cb 88 23 4d` | 00 | 88 |

Interpretation (to be pinned bit-exactly): byte 0 = block header (`0x8c`
for full compressed blocks), then compact array-header fields, then the
**8-byte literal seed** stored raw. Beyond the seed, literal *values* are
entropy-coded — proven by exhaustive 5-gram search: no other verbatim
output run ≥ 6 bytes exists in the first 120–200 KB of any stream
(dickens/nci/xml probed). The encoder never emits stored blocks for these
inputs (800 sampled output 16-grams across 4 files: only zero-padding
coincidences).

### Reference binary (onix-hub.elf) — orphaned decoder strings

Detailed string analysis of the reference ELF (see report §19) shows a
complete Kraken decoder vocabulary in `.rodata` — error messages such as
`kraken: truncated seed`, `kraken: bad Huffman split`,
`kraken: entropy half has the wrong length or trailing bytes`,
`kraken: excess streams do not meet`, `a block stored in no bytes is not a
sparse block` (VA 0x752450–0x756xxx). **But no code in the ELF references
them**: zero rip-relative `lea` targets in 0x752000–0x757000, zero
`R_X86_64_RELATIVE` addends in that range, zero u64/u32 pointer or
immediate occurrences in `.text`/`.data`, zero base+displacement patterns
from `.rodata` (0x52be40) — while `/api/status` (0x53f78d) and the GUI blob
(0x775a40) in the same section *are* lea-referenced normally. Conclusion:
the decoder translation unit was link-time garbage-collected (or lives in
`eboot.bin`); its strings survived as orphans. **The reference ELF cannot
be used as a disassembly ground truth for Kraken.** Terminology it *does*
confirm for the format: blocks ("chunk"), halves, arrays with types,
"excess" streams, Huffman split tables, a per-block "seed", sparse blocks.

### Block size — still open

Candidates 128 KB / 256 KB decompressed per block were not distinguishable
by probing (matches may cross block boundaries; block-2 seeds are the first
8 *literals*, not output-contiguous). `0x8c 0x06` occurs only 34 times in
nci.kraken, consistent with either big blocks or varying header bytes.

## What remains (in order)

1. **Pin the bit-exact block format**: block-header bit layout, array
   header encoding (mode + size), array order per half, Huffman
   code-length transmission (incl. the "split"), range-coder ("fuzzy")
   variant, length/offset code tables with extra bits, seed semantics
   per block vs per half, sparse-block encoding, final partial block.
   Sources allowed: oracle I/O behaviour (ooz as black box), public
   format prose by the format's authors, our own stream probing.
   (Not allowed: copying ooz source, GPL-3.0.)
2. Implement the decoder in `src/engine/kraken.c` behind the existing
   `eng_kraken_decompress` signature; validate byte-exact against all 12
   oracle outputs + garbage/truncation negatives (error *behavior* should
   mirror the reference messages above).
3. Phase 2: minimal valid Kraken *encoder* (literal blocks first),
   validated by decoding its output with the oracle.
4. Phase 3: AMPR index/pack read-write (`ampr_emu.index` et al.) reusing
   the in-tree LZ4/Zstd engines, and wiring the previously-stubbed
   GUI `kraken`/`lz4runtime`-style endpoints to real presence.

## Corpus handling note

The ooz testdata streams/outputs are **not** committed to this repository
(third-party corpus, ~200 MB decompressed). Unit tests use synthetic
negative inputs only until the decoder lands; oracle vectors can be
regenerated by building ooz (powzix/ooz) and running it over its
`testdata/*.kraken` files.
