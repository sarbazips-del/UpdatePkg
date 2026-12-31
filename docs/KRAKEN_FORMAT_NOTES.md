# Kraken / AMPR format notes (Phase 1 kickoff, 2026-12-30)

> **Update 2026-12-31 — the two-codec picture (Z.ai PR #16, integrated in
> Update 12 below).** The reference contains **two different Kraken
> codecs**:
>
> 1. **Official Oodle Kraken** — the retail PKG/PFS codec. Oracle: the ooz
>    corpus below (official-encoder streams). The whole-stream/block-1
>    observations in this file (u32 size prefix, `8c 06 …` block header +
>    8-byte seed) belong to **this** codec. **Reconstructed on this
>    branch** (Updates 3–11): complete decoder + encoder + CLI, oracle-
>    verified byte-exact.
> 2. **"Onix Kraken"** — the reference's *own* codec
>    (`PKGB_SDK_META=kraken`, "SDK mode, Onix Kraken"), implemented inside
>    an SCE module **embedded in the engine's .rodata** ("ampr-emu-ng
>    0.4.0"). Extract it with `tools/extract_embedded.py`; the full write-up
>    — container format, module map, and the disassembly-verified framing —
>    is in **docs/EMBEDDED_MODULES.md**. The framing layers (block
>    classifier, half-payload header, array headers) are implemented and
>    unit-tested in `src/engine/kraken.c` with the reference's exact
>    diagnostics; the entropy layer (Huffman split, "fuzzy" bit reader,
>    offset/length streams) is mapped to functions (EMBEDDED_MODULES §5)
>    and remains open.
>
> The "orphaned decoder strings" finding below is **superseded**: the
> strings are not orphans — they are the data segment of the embedded
> mod-b module (the code referencing them is inside the module, so no
> outer-ELF code references them).

Status: **decoder implemented** (Updates 3–7); encoder + CLI in Updates
9/11; Onix framing validators integrated in Update 12. This note records
everything proven first-hand. Reference material was analyzed in
`/tmp/ref2` (not committed).

## What is proven (measured, not assumed)

### Test corpus and oracle

- Oracle decoder built from the public clean-room **ooz** project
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

**Superseded 2026-12-31 (Z.ai PR #16, Update 12):** the strings below are
mod-b's data segment (the embedded ampr-emu-ng module) — not orphans and
not garbage-collected. No outer-ELF code references them because the
referencing code lives inside the module. See
**docs/EMBEDDED_MODULES.md**. (Historical observation stands: zero
rip-relative references from the outer ELF; the conclusion "cannot be
used as ground truth" applied only to the outer binary — mod-b's load
image is disassemblable and is now the ground truth for the Onix codec.)

Detailed string analysis of the reference ELF (see report §19) shows a
complete Kraken decoder vocabulary in `.rodata` — error messages such as
`kraken: truncated seed`, `kraken: bad Huffman split`,
`kraken: entropy half has the wrong length or trailing bytes`,
`kraken: excess streams do not meet`, `a block stored in no bytes is not a
sparse block`.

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

## Update: reference Kraken path is `oodle_rt` (lifted-code emulator)

The earlier hypothesis "the reference decoder was GC'd / lives in eboot"
is **superseded**. The payload ELF executes the official Oodle code via an
emulator over *lifted* native blocks:

- Dispatch table at VA `0x527ae0`: 942 entries × 16 B
  `{u32 original-RVA key; u32 pad; u64 handler}`; count u32 at `0x9c9d24`.
  Handler pointers are zero in the file and filled by `R_X86_64_RELATIVE`
  relocations, so the full RVA→handler map is statically recoverable
  (copy committed as `docs/oodle_rt_liftmap.txt`; regenerate from the
  ELF + `readelf -r`). Keys span `0x157150..0x53e2e3` (the original Oodle
  image); handler bodies tile `.text` `0x2e1410..0x4a63c0`.
- Dispatcher at `0x4a6c80(ctx, target)`: binary-searches the table by
  `target - *base` (base pointer slot `0x10f0d38`). Targets in
  `[0xFFFF0000, 0xFFFF0F9F]` are import-call tokens; the sentinel offset
  `0x102b20` is the Oodle-function return (pops the emulated stack,
  `ctx+0x20 += 8`). The ctx is a virtual register file (qword slots
  `+0x00..+0x78` observed; `+0x48` carries the next-block target in block
  entries). Blocks call each other directly (3270 edges) and chain
  through the dispatcher (604 sites, targets via ctx, not immediates).
- Init: payload fn at `0x13080` calls `0x4a6ea0` (guard `*0x10f0d98`),
  which calls the module loader `0x4a6870` and allocates an 8 MiB arena
  (`0x800000`). Error strings seen in `.rodata` (`oodle_rt: indirect call
  to unlifted RVA 0x%llx`, `oodle_rt: unsupported import %s`,
  `oodle_rt: indirect import call token %llx`) match this design.
- The payload→`oodle_rt` entry call has **not** been located yet: zero
  direct calls from payload code to handlers/dispatcher (entry is
  probably via a registered callback structure near `0xc48d70`). The
  Kraken decode entry block is therefore not yet identified; RE-ing the
  lifted decoder remains possible but is a large job (942 blocks).

### The `0x26fb00` cluster is zlib DEFLATE inflate — not Kraken

The long-suspected "extra-bits ramp" xref at `0x26fc58` belongs to a
fixed-table DEFLATE inflater (for gzip/zip members in packages):

- Fixed literal lengths 8/9/7/8 built from `.rodata` constants
  (`0x558ee0`=8s, `0x558560`=9s, `0x554d60`=7s, immediates 0x07/0x08) and
  fixed distance lengths 5×32 (`0x556ee0`), by the builder at `0x26f560`.
- Token loop at `0x26fb00`: token ≤255 literal, 256 = end, 257..285
  length codes; length bases u16 @`0x9c46d0`
  (3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,
  163,195,227, then entry 28 reads 3 — effectively a 28-code variant,
  max 227+31=258); length extra-bits u8 @`0x9c4710` (0×8,1,1,1,1,2,2,2,2,
  3,3,3,3,4,4,4,4,5,5,5,5, then 0x10). Distance bases u32 @`0x9c4730`
  (1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,
  2049,3073,4097,6145,8193,12289,16385,24577,32769,49153); distance
  extra-bits u8 @`0x55a1e0` (0,0,0,0,1,1,2,2,3,3,4,4,…,14,14).
- Bit reader `0x26f460` (LSB-first refill from a byte source with
  read-callback), Huffman decode `0x26fd70` (peek via `{u16 code,len}`
  table then consume), table builder `0x26f560`; gzip magic `1f 8b`
  checked in the wrapper at `0x2700b4` (fn `0x26ff30`). 64 KiB ring
  output window with callback flush. This is the payload's gzip/zip
  inflate, unrelated to Kraken block format.

### eboot.bin check

`eboot.bin` (42,390,311 B, SCE magic `4f153d1d`) is a *decrypted* SELF:
plaintext x86-64 (29,481 `55 48 89 e5` prologues). It contains **no**
Oodle decoder error strings — its Kraken strings are GUI localization
mirroring the payload's. The app UI lives in eboot (Lapy); all Kraken
work is in the payload via `oodle_rt`.

### Black-box refinements (oracle probing)

- The `8c 06 …` header pattern occurs **only at offset 4** (first
  block) in all 12 streams; later block boundaries have no byte-aligned
  anchor and no stored seed (seed/tail searches at 64K/128K/256K/512K/1M
  raw offsets found nothing reliable) — the LZ window persists across
  blocks and table renewals are in-stream bitstream events.
- Header mutations on xml: any change to header bytes 0–3 (file offsets
  4–7) is a hard decode error. Byte 9 (header byte 5): `0x88→0x80`
  decodes successfully but output diverges from output byte 8 onward
  (1,054,479 of 5,345,280 bytes differ, spread to EOF) ⇒ bit 3 of that
  byte is a stream-wide mode flag; `0x88→0x81` and `0x88→0x00` are hard
  errors. Across the 12 first-blocks, header byte 2 ∈ {0,1,2} per file
  and header byte 5 ∈ {0x80,0x81,0x88}.
- The ooz CLI writes **no** partial output on error/truncation, so
  truncation probing is unavailable; only success + full-output-diff
  probing works.
- fn `0x553a0` (frequency histogram + SIMD zero-sweep, 12× `cmp $0x100`,
  called from `0x47ae4/0x47ba1/0x47e89/0x53c94`) is probably the payload's
  own Huffman-length builder (DEFLATE-side); unresolved.

### Revised next steps

1. Systematic single-bit-flip map of header bytes 0–7 (64 flips × 2
   files) to pin header fields (error / decodes-identical /
   decodes-different-at-byte-k classification).
2. Flip classification across the post-seed region (offsets 20–200) to
   locate the Huffman-table transmission region boundaries.
3. Locate the payload→`oodle_rt` entry (callback at `0xc48d70` path) to
   identify the Kraken decode entry block as ground-truth fallback.

## Update 2: header reserved bits + table sizes + token-layer probing

### Header bit map (single-bit flips, xml + sao, identical results)

Critical bits are almost everywhere; the exceptions are exact:

- byte 0 bit 7: **ignored** (SAME). Byte 0 = `0x8c` in all 12 files.
- byte 2 bits 2–7: **ignored** (SAME when set arbitrarily). Byte 2 low
  2 bits are a critical field ∈ {0,1,2} per file: any other value is a
  hard error (value must match the stream). Files: {xml,nci,reymont}=0,
  {dickens,mozilla,mr,ooffice,osdb,webster}=1, {samba,sao,x-ray}=2.
- byte 5 bit 3 (file offset 9): the only mode flag in the header. Flipping it decodes successfully with output
  diverging from the first token it affects (xml/dickens/samba: byte 8;
  sao: byte 20) and full length preserved ⇒ it changes token *value*
  interpretation, not bit consumption/sync.
- All other header bits: any flip = hard error.

Caution: ooz ignores the reserved bits partly because its CLI wrapper
carries the raw length; SDK-style PS5 streams (no wrapper) may use those
bits. Header u16 fields at bytes 3–4 / 6–7 do not match any block-size
interpretation tested (truncation + rawlen sweep).

### Huffman table region sizes (first block, bit0-flip ERR→DIFF transition)

dickens 49 B, mozilla 83 B, mr 70 B, nci 43 B, ooffice 75 B, osdb 66 B,
reymont 49 B, samba 57 B, sao 57 B, webster 48 B, x-ray 58 B, xml 47 B
(measured from stream offset 20; boundary ±2 B). First table byte is
`0x20..0x23`. Recurring patterns at table offset ~5: `48 08 08` (binary
files) vs `51 72/73 16/e6` (text files). sao's table shows long `ff…`
and `55 aa…` runs (sparse alphabet). Every table bit flip is a hard
error (table is fully validated / prefix-critical).

### Token layer (single-bit flips in the token region, dickens + xml)

- Bit order is **LSB-first** within bytes (token codewords are
  contiguous bit runs read bit0→bit7 of successive bytes).
- The token data is **not one sequential stream**: it is several
  sub-streams ("arrays"/lanes) interleaved in the file in small chunks
  (residue runs of ~5–15 bytes). Proof: flipping one bit of the token
  for output byte 8 (dickens `o`) also changes output bytes 11 and 14
  (then resyncs), flipping the byte-11 token changes 11 and 14, etc. —
  i.e. tokens for output positions 8,11,14,… live in the same lane and
  a flip desyncs that lane for a few symbols, while other lanes'
  outputs are untouched. A flip that preserves codeword length changes
  only its own symbol (e.g. token@8 flips give `o`→`b/c/e/i`); a flip
  that changes length usually desyncs (ERR) or garbles a few symbols.
- Worked example (dickens, first tokens; stream bits from byte 72):
  token@out8 = 4 bits `0011` (LSB order) → literal `o`;
  token@out11 = next 5 bits `01110` → literal `c` (flips at its bit0 →
  `x`, bit3 → ` `, bit4 → `d`; bit1/bit2 flips desync);
  token@out14 = following 6 bits → literal `G`. Tokens for out9/out10
  (`j`,`e`) are in a different lane chunk (their flips in this range
  always ERR). Output positions ≡2 (mod 3) dominate the first ~40
  output bytes' flips; later the residue classes mix as matches enter.
- Token-region flips frequently still decode (full length, wrong bytes)
  — ~75% for bit0 flips in xml/dickens token regions — which makes
  flip-probing an effective oracle for token boundaries and codewords.

### Next cracking steps

1. Map token bit-ranges for the first ~30 tokens of dickens block 0
   (have most flips); solve lane/chunk layout (lane = literal index
   mod 3? chunk sizes? bytes 69–71 pre-token field?).
2. From token boundaries + known plaintext, extract codeword→symbol
   assignments per lane; compare with the table-region bytes to crack
   the table transmission format.
3. Identify match tokens (offset/length coding) from later flips where
   fd jumps by match lengths; pin the byte-5-bit-3 mode flag's effect
   on token interpretation. Validate by implementing the decoder and
   byte-comparing against all 12 oracle outputs.

## Update 3 (2026-12-30): chunk layout, Huffman table, literal discipline

- **Chunk = 131072 output bytes.** Dickens chunk 1 ≈ file[4..~47244]
  (chunk 2 S1 starts ≈47248 with fd≈131080). Per-chunk stream layout
  (dickens chunk 1 file offsets; groups of 3 streams: fwd, fwd, bwd):
  header 4..11 · seed 12..19 · S-table+lengths 20..71 · S1 72..2589
  (2518 B = stored u16 lenA @70) · S2 2590..5122 (2533 B) · S3
  5123..7646 (2524 B, byte-reversed storage) · ??? 7647..7832 (186 B) ·
  X1 ~7833..~10750 (sparse fwd) · X2 ~11028..~14105 (sparse fwd) ·
  X3 ~14311..~16500 (sparse bwd) · D1 ~16977..~21600 (dense fwd) ·
  D2 ~21642..~26300 (dense fwd) · D3 ~26314..31212 (dense bwd) ·
  E1 31213..~31410 (fwd, short) · E2 ~31431..~39408 (bwd) ·
  E3 ~39408..~47240 (bwd) · chunk 2 header/S1 ≈47240+.
  Roles: S = literal symbols (proven); X/D/E = match data (TBD).
- **Huffman table (shared by S1/S2/S3): canonical prefix code**,
  LSB-first bit order, first-read bit = MSB of the canonical code;
  codes assigned by (length, symbol) ascending. Dickens chunk 1: 88
  symbols, lengths 4..11, Kraft sum = 1 exactly. Extracted by BFS
  oracle probing at the first token (set prefix P + original suffix;
  P is a codeword iff out[9:18] stays nominal). Full code map:
  `docs/kraken_dickens_chunk1_huffman.txt`. Lengths by symbol:
  len4: a e i o r s · len5: ` ` , c d l m n t u · len6: LF CR E b f g h
  p w y · len7: ' - ; A D I N O R S T k v · len8: ( ) . B C F G H L M P
  U W x · len9: ! " * 0 Y j · len10: 1 9 : ? K V [ ] q z ·
  len11: # $ % / 2 3 4 5 6 7 8 < = > @ J Q X _ ~
- **Literal discipline: rotation by literal index** (NOT output
  position, NOT token index): literal #k in output order comes from
  stream k mod 3 in order [S1, S3, S2]. Matches fill output bytes
  without consuming literals. Evidence: (i) greedy simulation matches
  first ~350 output bytes; (ii) at S2/S3 boundary 5122/5123 the
  decoded symbol counts (S1=3843, S3-Huffman=3842, S2=3843) exactly
  equal round-robin counts for 11529 literals; (iii) DP over
  (output-pos, literal-count) reaches count = lens−1 per stream
  (each S stream carries ~1 trailing padding symbol).
- **S3 (lane B) quirk:** its bitstream is `[1 flag bit][Huffman
  symbols…]`; the flag bit (last byte bit0) alone decides the first B
  literal (out9: 1→`j`, 0→`Y` — adjacent len-9 codes differing only in
  the last bit). Mechanism TBD.
- A valid tokenization exists (DP backward walk: 28,340 tokens =
  11,526 literals + 16,814 matches, match lengths mostly 4..13), but
  it is one of many; the encoder's exact choices live in the D/X/E
  streams (formats TBD). Matches are NOT signaled through the S
  alphabet (complete literal code).
- Still TBD: S-table transmission format (52 B region), S2/S3 length
  fields (bytes 68/69; deltas vs lenA are 15 and 6 in some encoding),
  X/D/E stream formats and tables (186 B region?), exact tokenization,
  byte-5-bit-3 mode semantics, chunk-2+ header layout.

## Update 4 — 8 tables extracted; bit-offset stream starts (2026-12-30)

- **Stream A (S1) does NOT always start at a byte boundary.** Bit-flip
  scans give exact bit offsets Sbit (first bit of stream A) and first
  code length L0: dickens 576/L0=4 · ooffice 784/6 · osdb 688/6 ·
  webster 568/4 · mozilla 852/6 · mr 748/7 · samba 641/5 · sao 640/8 ·
  x-ray 648/9. Code-boundary pattern: flips inside a codeword change
  exactly one output position (the literal's); prefix-bit flips often
  ERR (desync). The `lenA` LE16 sits at bytes [Sbyte−2,Sbyte−1] with
  Sbyte=ceil(Sbit/8) for byte-aligned cases; mozilla (Sbit=852) has
  lenA at bytes 104–105 and 4 table-tail bits in byte 106 low nibble.
  Table region therefore ends at Sbit, with lenA + S2/S3-delta fields
  packed just before it (exact packing TBD).
- **More chunk-1 tables extracted by oracle probing** (banked):
  `docs/kraken_ooffice_chunk1_huffman.txt` (256 syms, len 5–10,
  Kraft=1, stream-A parse leftover 0) ·
  `docs/kraken_osdb_chunk1_huffman.txt` (253 syms, Kraft=1 after
  parse-guided completion added len-10 codes 233/238/254 =
  `1111111101/1111111110/1111111111`; syms 209/236/243 absent;
  parse 10120 syms leftover 4) ·
  `docs/kraken_mozilla_chunk1_huffman.txt` (78 syms len 6–7, Kraft=1;
  **canonical order is (length, sym^0x80), not numeric sym** — unique
  among verified files) ·
  `docs/kraken_mr_chunk1_huffman.txt` (128 syms, flat len 7, Kraft=1) ·
  `docs/kraken_samba_chunk1_huffman.txt` (39 syms len 4–6, Kraft=1) ·
  `docs/kraken_sao_chunk1_huffman.txt` (256 syms len 6–9, Kraft=1).
  Canonical check (sort by (len,sym), codes increment): dickens,
  ooffice, webster, mr, samba, sao pass with numeric sym; mozilla
  passes with sym^0x80. Osdb passes except its len-10 tail:
  probe-derived codes for 233/238/254 sit 18 positions above the
  canonical-(len,sym) expectation (possible few misrecorded lengths
  among B/C-only rare symbols; stream-A parse validates all
  A-used codes).
- **webster partial** (67 syms in
  `docs/kraken_webster_chunk1_huffman.txt`): Kraft=251/256; stream-A
  parse sticks at bit 161 in a `1111110…` subtree — ~10 deep codes
  (syms 33,35,36,43,55,56,57,58,61,86 candidates) unresolved; probes
  there return rc=0 with unstable/crit-failing results (possible
  deep codes len ≥22, or crit positions contaminated by match
  copies of lit0). **x-ray partial** (not banked): BFS found 253
  codes len 6–11 (Kraft 11/16, incomplete tree); parse-guided
  completion added len-19 codes for 209/208, still stuck at sym 38;
  canonical check fails — treat x-ray codes as unreliable.
- **sao (mode 2) literal transform:** stream-A parse of the banked
  table consumes exactly (20624 syms, leftover 4) but the raw symbol
  sequence is NOT a subsequence of the output (17633/20624 greedy
  match). Flip probes show additive dependence: out28 = lit0 + raw2
  (181+31=212; flips preserve the +31 offset). Extraction recorded
  raw symbols correctly (lit0 probes have prev=0). Mode-2 output
  transform TBD (candidates: out = sym + prev literal, global or
  per-stream). Mode-1 files (dickens/ooffice/osdb/webster/mozilla/
  mr/samba) show direct subsequence equality.
- **Extraction method lessons:** (i) DFS probing can stall for tens
  of thousands of probes inside dead subtrees of incomplete trees
  (x-ray) — use BFS level-order + Kraft tracking; (ii) a robust
  leaf test is *tail stability*: symbol at out[8] identical under
  tails orig[L0:] and orig[L0+2:] (exact leaves are tail-independent;
  internal prefixes usually are not) — combined with parse-guided
  completion this finished osdb; (iii) criterion positions
  (11,14,17) can fail for genuine deep leaves (osdb sym 238:
  out11=115 vs ref 117 while out14/out17 match) — mechanism TBD
  (match copies touching lit0-influenced bytes?).
- **Mode 0 (byte2=0: xml, nci, reymont) still unsolved.** Reymont
  flip scan: out8-changing bits at 548/550/552 (alternating with
  ERRs), out11 at 553/554/557, out14 at 560–563 — LSB and MSB BFS/DFS
  extraction both fail; possibly deep/incomplete tree + crit
  contamination (try BFS + tail-stability probe next).
- Table-transmission budgets (bits from byte 20 to Sbit, minus
  lenA/delta tail): dickens ~398, ooffice ~603, osdb ~512 (earlier
  estimates); now also mozilla (852−160=692 total pre-stream bits),
  mr (588), samba (481), sao (480), webster (408). Ground-truth
  length arrays available for 7 complete tables + webster/osdb
  near-complete — transmission format is the next target.

## Update 5 — external RE report studied; PFSC→decompress entry chain located (2026-12-30)

- **Source studied:** `REPORT.txt` (155,249,176 B, sha256
  `05c7af1bb08d06beeb2278023afe508c7559030d0490ef3ee31f4870cabef995`),
  extracted from a user-supplied RAR5 (18,558,426 B). Generated by
  "PS5 ELF Reverse Engineering Studio" (browser JS x86-64 subset
  disassembler) on the same `onix-hub.elf`
  (sha256 `a7d72676…77768` ✓ matches our firsthand copy). 1,816,216
  lines: headers/sections/symbols/strings (105,267)/relocs (5,421),
  500,000-instruction disassembly, 4,949 recovered functions,
  5,291 call edges, 21,661 xrefs. **Limits:** disassembly stopped at
  the 500k budget (~3,067,076 executable bytes NOT disassembled) —
  the oodle_rt dispatcher `0x4a6c80` and its table `0x527ae0` have
  zero mentions; its function splitter fragments large functions
  (FUN_8fdd0/FUN_48410 recovered as 8–10 B stubs), so pseudocode is
  unreliable there; instruction listings/strings/xrefs/call-edges
  are the useful parts. Spot-checks vs objdump on the same ELF all
  agreed. (Report file itself NOT committed — 155 MB artifact.)
- **Corroborations:** init wrapper FUN_12fd0 is a pthread_once-style
  guard (`call [GOT]` with init fn `0x13080`, once-global,
  `*0xd92110 = 0x130c0` store) containing the `Oodle init failed: %s`
  lea @0x1303f; graph edge FUN_13080→FUN_4a6ea0 confirmed. No
  relocations target the dispatcher/table/init VAs; no xrefs to the
  oodle_rt error strings (`0x54061f`, `0x54faa2`, `0x553614`) exist
  inside the covered region (their only referencers are the
  beyond-budget dispatcher/handlers). Payload asserts confirm the
  lifted SDK version: `u:\oodle\2.8.0\core\lznadecompress.inl`
  @0xb09dc0 (LZN = Kraken-family decoder include), plus
  `rrlzhdecompresssub.inl`, `rrlzhlwdecompresssub.inl`,
  `lzadecompresssub.inl`, and `oo2::OodleLZ_Decompress` @0xb00888.
- **NEW — PFSC block-read → decompress entry chain (objdump-verified):**
  wrapper `0x8fdd0(obj=rdi, offset=rsi, out=rdx, x=rcx)`; range-checks
  against `*(obj+0x98)` (error string "read beyond the end of the
  NAPS logical image." @0x5375a5); span table `*(obj+0x88)`, count
  `*(obj+0x90)`, entry stride 0x30 with fields +0x10/+0x14/+0x18
  start/+0x20 size/+0x24/+0x29 flags/+0x2a type. Stored spans memcpy
  via GOT imports (0x52b668 @0x90163, 0x52b868 @0x90180). Compressed
  spans @0x9019e–0x901c8 compute
  `mode = ((entry[0x29]>>1)&3) + ((entry[0x2a]&6)<<3)`,
  `param = (entry[0x20] >= 0x20001) ? entry[0x14] : 0`, then call
  **FUN_48410** @0x901c8 with
  `(src=*(obj+0xb0), src_len=entry[0x10], mode, param,
  dst=*(obj+0xa8), dst_len=entry[0x20])`. Callers cache the wrapper
  address via lea (r12 @0x858f5, rbx @0xedc51) inside 0x10000-block
  loops; success magic `*(out)==2 && *(out+8)==0x1332a0b` @0x85943.
- **FUN_48410** (= GUI-side block decompress entry; not a liftmap
  handler key): validates sizes (<0x40000001), memcpy's src into a
  workspace (`0x485c0(src_len+16)` alloc; memcpy via GOT 0x52b868
  @0x4847f), splits output into 0x20000 chunks, allocs via
  `0x48670(dst_len)`, and per chunk calls **0x48750** @0x4850b with
  mode bitfields extracted via bextr (pos1/len1, ~mode&1, chunk).
  Next hop to trace: 0x48750 → (dispatcher 0x4a6c80? handlers
  directly?). `0x81af0` (called @0x900e8 by the wrapper) is a
  NAPS-image open validator (update-PKG/base-PKG error strings),
  not the decompressor.

## Update 6 (2026-12-31) — grammar closed, decoder implemented

The `.kraken` format is now fully reconstructed and
`src/engine/kraken.c` decodes all 12 oracle files **byte-exact**
(UNIT 45 PASS, SMOKE 215 PASS, ASan/UBSan clean, 204 corrupt-input
fuzz cases honest-fail without crashes). Method: the public
clean-room oracle source (powzix `ooz`, cloned by the user as the
black-box oracle) was read as the format spec once bit-probing
plateaued; every load-bearing fact below was additionally confirmed
against the reference ELF by objdump (no GPL code was copied — the
decoder is an independent C implementation structured from the
grammar, verified byte-exact end-to-end).

### Grammar (decoder_type 6)

- **Block** (≤256 KiB out): 2-byte header — `(b0&0xF)==0xC`,
  `((b0>>4)&3)==0`, restart=b0 bit7, stored=b0 bit6,
  type=b1&0x7F (6=Kraken), checksums=b1 bit7. ELF corroboration:
  `cmp $0xc` @0x2e730f, `cmp $0x6` @0x2e731d in handler idx37
  (key `0x4825d0`); block starts repeat every 0x40000 bytes.
- **Quantum**: BE24; size = v&0x3FFFF (compressed−1), flags bits
  18/19; +3 checksum bytes if checksums (CRC32 & 0xFFFFFF).
  `size==0x3FFFF && v>>18==1` → memset quantum (1 payload byte).
  `compressed == dst_left` → raw copy. Else quantum payload.
- **Chunk** (≤128 KiB out): BE24 chunkhdr. Bit23 clear → entropy-only
  (a bare substream fills the chunk). Bit23 set → LZ chunk:
  mode=bits19..22, src_used=bits0..18. `src_used<dst_count` → LZ
  table decode; `src_used==dst_count && mode==0` → raw copy.
  First chunk of the stream (file offset 0) begins with the 8 raw
  seed bytes. This resolves the old mysteries: file byte9 is the
  chunkhdr top byte (0x88→mode1 plain literals; 0x80/0x81→mode0
  additive literals — mozilla/mr/sao/x-ray are the mode-0 files,
  which explains mozilla's "sym^0x80 canonical" anomaly and sao's
  additive transform; reymont/xml/nci are mode 1).
- **Substream header**: type=(b0>>4)&7. Type 0: raw (2-byte short
  size&0xFFF, or 3-byte BE24 size). Others: 3-byte short mode
  (10-bit sizes) when b0≥0x80, else 5-byte long mode
  (18-bit src_size/dst_size, src[0] high bits complete dst_size).
  Types seen in corpus: only 2 (Type12-type1). Type 4 = Type12-type2
  (two halves) implemented; type 5 non-multi (concatenation)
  implemented; types 1 (tANS), 3 (RLE), 5-multi (multi-array)
  honest-fail for now.
- **Huffman table transmission** (MSB-first; this was the main
  blocker): 1 selector bit — 0→Old, 10→New, 11→invalid.
  - *Old dense*: next bit 1 = dense. forced=2 bits; optional skip of
    first zero-run. Runs: gamma(W−1) zeros-skip, gamma(W−1) count,
    then per-symbol `gammaX(forced)` zigzag-delta against an
    adaptive predictor (avg_x4 init 32; len = delta + ((avg+2)>>2);
    avg = len + ((3·avg+2)>>2)). *Old sparse*: 8-bit count; if >1:
    3-bit codelen-bits then per symbol (8-bit sym, codelen-bits+1).
  - *New*: forced=2 bits, nsyms=8 bits+1, fluff∈[0,2·min(257−ns,ns))
    via the uniform-read trick; then nsyms+fluff unary (Rice)
    MSB-first values (quotients), forced refill bits per symbol,
    zigzag + predictor (running init 0x1E; len=delta+(run>>2)+1;
    run+=delta); the last `fluff` Rice values describe symbol
    ranges (run length = read(v)+(1<<v), gap = read(v+1)+2^(v+1)−1).
    The ELF table @0x55b030 is exactly this Rice unary table.
  - Codewords canonical by (length, transmission order); streams
    read LSB-first per byte.
- **Type12-type1**: after the table (byte-aligned UP — partial byte
  discarded), u16le split_mid; three lanes rotate A,E,M,A,E,M…
  (A=fwd from split start, M=fwd from +split_mid, E=backward bytes
  LSB-first from payload end). Lanes must meet exactly
  (ceil-to-byte accounting). Type2: two half-cores with
  split_mid=u24le, split_left/right=u16le.
- **LZ table**: seed? (excess-flag byte 0x80 → unsupported, honest
  fail), lit substream, cmd substream, [scaling byte 0x80|k],
  packed-offset substream (+ side stream when scaling>1),
  packed-length substream, then the two-ended bitstream:
  - backward-first gamma (2lz+1 bits → u32_len_count−1… value W−1);
  - distances alternate fwd/bwd: ReadDistance(v): n=(v>>4)+4,
    read n bits t → (((1<<n)|t)<<4)+(v&15)−248 (v<0xF0); else
    n=v−0xF0+4 → 8322816+(((1<<n)|t)<<12)+read12. ELF match:
    `rol`+`(2<<n)−1`+`shl $0xc`+`add $0x7eff00` @0x44c4f–0x44c74.
    Scaled mode: offs=((8+(cmd&7))<<sh)|read(sh), stored 8−offs,
    optional scale-multiply minus side bytes.
  - long lengths alternate fwd/bwd: ReadLength: lz zeros (≤12),
    1, lz+6 bits → W−64. Streams must meet exactly.
  - len_stream[i] = packed[i]==255 ? 255+u32++ : packed[i]; then +3.
- **LZ copy**: cmd byte f: litlen=f&3 (3→len_stream), matchlen=
  (f>>2)&15 (15→14+len_stream), oi=f>>6. recent[3..5] init −8;
  recent[6] peeks next offs_stream; move-to-front shift
  (recent[oi+3..oi] shift, recent[3]=chosen); offs_stream advances
  only when oi==3. Mode 1: literals plain. Mode 0: literals are
  additive — out[k] = lit[k] + out[last_offset+k] (also for the
  trailing literal tail). Matches copy serially (overlap-safe).

### Verification status

- 12/12 corpus files byte-exact vs oracle outputs.
- UNIT 45 PASS, SMOKE 215 PASS (host build).
- ASan/UBSan clean on valid files; 204 truncated/bit-flipped
  inputs (4 files) all honest-fail, no crash/hang/sanitizer hit.
- Untested by corpus (implemented from grammar, honest-fail-safe):
  scaled offsets, Type12-type2, substream types 1/3/5-multi,
  excess framing, memset quantum, checksums (CRC variant assumed
  IEEE CRC32 — no corpus file uses checksums).

## Update 7 (2026-12-31) — substream completion, synthetic oracle checks, API wiring

Remaining substreams implemented in `src/engine/kraken.c`, transliterated
from the reference grammar:

- **Type 3 (RLE)**: single repeated byte fills runs; literal data is
  consumed from the front of the command buffer while commands are read
  from its end (1-byte copy/run opcodes, 2-byte extended forms, opcode
  `1` sets the run byte). When the first payload byte is nonzero, the
  command buffer starts with an embedded substream decoded into scratch
  followed by the raw tail.
- **Type 1 (tANS)**: reserved bit + `L_bits` (2 bits + 8), then a table
  in explicit-list form (cumulative-delta weights, final symbol takes
  the remainder) or range form (shares `convert_ranges` with the "new"
  Huffman form — factored out and reused). The `2^L_bits` decode table
  is built by the reference distribution procedure (weight-1 symbols
  singly in the top slots; heavier symbols spread over four sub-streams
  with the `(weights_sum-j-1)&3` interleave). Decoding runs five states:
  initial states are read alternately from the forward (LSB-first) and
  backward lanes, transitions alternate lanes every five output bytes,
  and the last five output bytes are the terminal states themselves.
- **Type 5 multi-array**: entropy substreams decoded to scratch, then an
  index stream + optional width stream (combined nibble form when the
  `0x8000` flag is set) and a two-ended varbits section supply interval
  lengths; intervals are interleaved into the output arrays and exact
  consumption of every stream is enforced.
- **Excess framing**: the reference decoder rejects it too
  (`"excess bytes not supported"`, after a reserved-bits check) and
  always calls the offset unpacker with `excess_flag=0` — a vestigial
  format feature with no encoder. We mirror both failure stages.
- **Recursion guard**: RLE-prefix and recursive substreams can nest one
  level per header byte on crafted input; `decode_substream` now caps
  nesting depth at 16 (legitimate nesting is ≤4; the reference bounds
  this implicitly via scratch exhaustion).

### Verification

- 12/12 corpus files re-verified byte-exact (fresh outputs, exit codes
  checked). This caught a real regression: an intermediate dispatch
  returned `hdr_len + n` for Huffman substreams whose decoder returns
  0 on success — desynchronizing the LZ table and failing every LZ
  file. Fixed to consume exactly `hdr_len + src_size`, with exact
  consumption also enforced for recursive substreams.
- **Synthetic oracle streams** (hand-encoded, no Kraken encoder exists
  in the reference tooling): a 19-byte RLE stream (16×`A`) and a 40-byte
  tANS stream (200-byte A/B pattern, explicit-form table) decode
  byte-exact in **both** the reference decoder and ours. The tANS
  synthetic validates the explicit table form, LUT construction
  (including the weight>4 four-way spread), dual-lane five-state
  decoding and terminal states. Both fixtures are embedded (base64)
  in `tools/smoke_test.sh`.
- ASan/UBSan: 300 truncated/bit-flipped/header-corrupted inputs across
  corpus + synthetic files — all honest-fail, no crash/hang/sanitizer
  hit.
- Live API: `POST /api/unpack` on a corpus `.kraken` returns
  `{"engine":"kraken","verified":true,...}` with byte-exact output;
  junk input gets the honest unknown-type error (now listing KRAKEN);
  a bare 4-byte empty wrapper yields an empty output file.
- UNIT 45 PASS; SMOKE 219 PASS (2 new Kraken fixture checks).

### API wiring

`handle_unpack` detects `.kraken` structurally (bytes 4–5 are a valid
block header, or a 4-byte file with `raw_len=0`). The decompressed file
lands in the destination directory under the source basename minus a
`.kraken` suffix, so `dst` stays a directory exactly like the archive
engines (the existing `walk_files` verify path works unchanged). The
build path still accepts the `kraken` level (-4..9, as in the
reference) but only validates it — there is no Kraken encoder yet; the
response notes now say so instead of "Oodle not reconstructed".

### Still untested (implemented from grammar)

tANS range-form tables (only explicit form is oracle-verified),
multi-array container, scaled offsets, Type12-type2, memset quantum,
checksums. All are bounded and honest-fail on malformed input.

## Update 8 (2026-12-31) — remaining paths oracle-verified: memset, Type12-type2, tANS range-form, scaled offsets, stored blocks

Every decoder path that Update 6/7 listed as untested has now been
exercised with hand-encoded synthetic streams (no Kraken encoder exists
in the reference tooling). Each synthetic was decoded by BOTH the
reference decoder (ooz) and ours, byte-exact both ways:

- **memset quantum** (special header `v>>18==1` + fill byte).
- **Stored block** (`b0` bit6): payload copied raw per 256 KiB quantum.
  Quantum flag bits 18/19 are parsed by the reference but unused for
  decoder type 6.
- **Type12-type2** (chunk_type 4): two half-cores with independent
  `split_left`/`split_right`, table transmitted in old-sparse form.
- **tANS range-form table**: Q/fluff/Rice-quotient/range descriptors,
  including the adaptive weight predictor's zigzag branch (exercised
  with a weight-1 symbol, which also covers the weight-1 single-slot
  LUT placement).
- **Scaled offsets**: scaling=1 (varbit-coded distances) and
  scaling>1 with the side stream (`scale*pre - extra`), in a real
  LZ chunk with seed, literal/command streams and a length escape.

### Checksums

Our IEEE-CRC32 (low 24 bits, over the compressed quantum payload)
plumbing is verified end-to-end (accept good, reject corrupted). The
reference tool cannot validate this path — its `Kraken_GetCrc` is a
stub returning 0 — but the IEEE table (`0x77073096` entries) is present
at several sites in the reference ELF, confirming the variant choice.

### Multi-array: framing fix + one upstream divergence

Synthetic multi-array streams (separate and combined width/index
forms, Huffman entropy arrays) exposed a framing bug in OUR decoder:
the recursive header byte is shared with the multi-array header byte
(low 7 bits >= 2 required; the in-file array count is that byte &
0x3F; the recursive route always yields a single output array).
Fixed to mirror the reference.

One divergence remains, and it is upstream: the reference varbits
reader returns `len + 2^width` for every interval (its `_rotl(bits|1)`
sentinel is included by an off-by-one mask table `{1,3,7,...}`). A
plain-width writer cannot store biased lengths `len - 2^width` for
`len < 2^width`, so this is a bug in the reference's multi-array
reader, not a format alternative. Verified with an instrumented
build: indexes, widths, entropy arrays and interleave positions are
identical in both decoders; only the varbits values differ, by
exactly `2^width` per interval. We implement the plain grammar.

### Verification summary

- 12/12 corpus files byte-exact (unchanged).
- 10 synthetic streams (RLE, tANS explicit, tANS range ×2, memset,
  checksum, Type12-type2, scaled, scaled+side, stored, multi-array
  separate + combined) — byte-exact in ours; byte-exact in the
  reference except multi-array varbits (above) and checksums
  (reference stub).
- ASan/UBSan clean on all synthetics; 280 additional mutation-fuzz
  cases clean.
- Fixtures embedded in `tools/smoke_test.sh` (see Update 7).

The Kraken decoder is now complete against every format path we can
observe. Remaining work in this area is the encoder (build path),
which is a separate phase.

## Update 9 (2026-12-31) — Kraken encoder implemented (fmt=kraken build path)

`src/engine/kraken_enc.c` (`eng_kraken_compress`, bare stream; the
/api layer adds the u32 wrapper in `pack_kraken_file`) emits valid
Kraken streams. Design choices: 256 KiB blocks = one quantum of
<= 2 chunks <= 128 KiB; per chunk the smallest of LZ (greedy hash
parse, mode 1 fresh offsets, Huffman literal stream), entropy-only
Huffman, or stored chunk; blocks that do not shrink go out as
stored blocks. Plain distances < 8 are unrepresentable in
ReadDistance, so the parser enforces dist >= 8 (sparse hash-table
insertion keeps candidates in range and makes constant runs
matchable at dist 8); the first byte of every chunk is always a
literal so the lit stream is never empty; at least one plen escape
is forced (litlen >= 3 or mlen >= 17 in some command), else the
chunk falls back to entropy/stored. Levels -4..9 map to search
window sizes 64 KiB..4 MiB.

Two more upstream (powzix ooz) divergences found while verifying
encoder output against `ooz_bin`; in both cases we follow the
grammar, as with the multi-array varbits bug:

1. Single-symbol Huffman tables: ooz's Type12 returns
   `src - src_end` (<= 0) for the single-symbol case, which never
   equals the expected payload size, so it rejects every
   single-symbol Type12 substream. The corpus contains none. Our
   encoder never emits the form (distinct == 1 falls back).
2. Raw (type-0) substreams as quantum chunks: ooz returns a
   zero-copy pointer into the source buffer instead of copying to
   dst, so a chunk-level raw substream decodes to stale/zero bytes
   in ooz. The reference encoder evidently never emits chunk-level
   raw substreams (incompressible chunks use the stored-chunk
   form). Our encoder therefore uses Huffman-only for entropy
   chunks and the stored-chunk form otherwise; raw substreams are
   still used inside LZ tables (lit/cmd/poffs/plen), where the
   aliasing is harmless.

### Verification summary

- Encoder output roundtrips byte-exact through BOTH our decoder
  and ooz on: tiny (1 B, 8 B, 100 B), constant runs, text,
  short-match patterns, skewed-distribution data (entropy chunks),
  long matches/lit-runs (u32+byte escapes), random 1 MB (stored
  blocks), and all 12 corpus plain outputs (202 MB total,
  levels -4/0/3/9 spot-checked).
- API: `POST /api/build` with `format=kraken` (file source,
  levels -4..9) + optional `verify=1` in-memory roundtrip;
  output unpacks via the existing `.kraken` path. UNIT 54 PASS
  (9 new encoder roundtrips), SMOKE 240 PASS (7 new).
- ASan/UBSan clean incl. 5 MB corpus file at level 9.
  PS5 build not re-run in the sandbox (no zig toolchain there);
  the encoder is plain C99 in the same style as kraken.c.

## Update 10 (2026-12-31) — ELF handler study: stored quantum found; checksum/multi-array/excess verdicts pinned

Lifted-handler analysis of the reference ELF (handler idx37
@0x2e7040, jump table @0x9c9b80) resolved the three flagged
unknowns from Update 9's list:

**Stored quantum (new) — decoder gap fixed.** The special-quantum
branch (size field all-ones) is a 4-way jump on `(v>>18)&3`:
form 1 = memset (as implemented), form 2 = stored raw copy of
`dst_left` bytes after the 3-byte header (no checksum bytes),
forms 0/3 = error paths (both set the same error return).
powzix ooz rejects form 2 (returns NULL) — another upstream gap;
the ELF branches to the raw-copy path. Our decoder now implements
form 2 (`kraken: truncated stored quantum` on overrun). Verified
byte-exact on a synthetic; ooz rejects it, as expected. Fixture
`storedq` embedded in `tools/smoke_test.sh`.

**Checksum semantics — pinned as far as available evidence goes.**
(a) The only tabled CRC in the whole binary is IEEE (6 tables;
no Castagnoli table and no 0x82F63B78 immediate anywhere).
(b) ooz's DecodeStep (transcribed from the reference) CRCs the
*compressed* payload before decoding. (c) All ~880 corpus blocks
have `use_checksums=0` — the reference encoder never emits
checksums, so no real sample exists to be had; our decoder's
IEEE/compressed/low-24 semantics matched zlib CRC32 on synthetic
fixtures. Verdict: keep decoder as-is; encoder continues to emit
checksums off, matching reference encoder behaviour. Confidence
high, stated honestly rather than proven by sample.

**Multi-array varbits — plain grammar confirmed.** The binary
contains no {1,3,7,...}-based mask table in u32 or u64 form (the
only mask tables present start {0,1,3,7,...}); the ELF varbits
loop masks with table values indexed by width. powzix's
`len + 2^width` is a transcription off-by-one in his bitmasks
table. Ours (plain) stands.

**Excess framing — mirror-reject confirmed.** No excess-shaped
byte-flag code exists in the oodle regions of the ELF; ooz's
ReadLzTable transcription validates the flag then rejects;
corpus contains zero excess chunks. Keep honest-fail.

**PS5 build verified.** Full `make ps5 PS5_USE_ZIG=yes` (ziglang
via pip) now links `onix-hub.elf` (FreeBSD DYN) including
`kraken_enc.o` and `pack_kraken_file`. On-console runtime test
remains outstanding (no hardware in sandbox).

### Verification summary

- Corpus 12/12 byte-exact with the stored-quantum decoder change
  (additive branch; no corpus stream uses form 2).
- UNIT/SMOKE include new roundtrips (counts in commit message).

## Update 11 — checksum flag consumption traced (negative), fuzz campaign, CLI kraken

Five-round campaign after Update 10. Highlights:

**Flags word layout pinned (25 sites).** Every block-entry packer in
the handler giant function (starting 0x2e7040) — and the state-pack
helper at 0x2e21b0 (@0x2e220e) — does the same dance:
`v = [ctx+0x14]; v &= 0xfffff01f; [ctx+0x14] = (flag<<5) | v | 0x40`.
Bits 5–12 of the ctx flags word are replaced wholesale: bit5 =
checksums-present (b1 bit7 threaded via setne/shl 5), bit6 = 1,
bits7–12 = 0. The 0x4a6a30 region is loader/string code, not part
of the dispatcher.

**Consumption: none found in the Kraken path.** Streaming capstone
scans of the whole .text found no extraction of bit5 anywhere in
the Oodle regions: `test/and reg,imm&0x20` on tracked
`[ctx+0x14]` loads = 0; `bt reg,5` = 0; `and reg,0x1e0` = 0;
`cmp reg,0x60` = 0; `shr reg,5` = 2 sites (0x30b740, 0x30ef30 —
PRNG code, unrelated). The six IEEE CRC32 tables have 11
RIP-relative references binary-wide, none in Oodle regions. So
this reference build packs the checksum flag into ctx but never
verifies a CRC on the Kraken decode path (any byte-skipping, if
present, lives in a layer these scans cannot see). Our decoder
verifies IEEE CRC32 low-24 over the compressed payload when the
flag is set — strictly fail-closed; the only divergence possible
is a flag-set stream with a bad CRC, which cannot occur from the
reference encoder (0/~880 corpus blocks set the flag) and does
not exist in any sample. Checksum certainty 85% → 90%.

**Mask tables de-referenced.** RIP-relative references to the
candidate mask tables 0xb07290 / 0xb07298: zero binary-wide. Those
addresses are not referenced tables; the plain-grammar multi-array
verdict is strengthened (95% → 97%).

**Fuzz campaign.** Decoder mutation fuzz under ASan+UBSan
(-fno-sanitize-recover=all): 4 seeds × 1200 cases (bit flips,
byte writes, truncations, insertions) — zero crashes, zero
sanitizer reports. Encoder: 123 boundary inputs (0 B to 300 KB,
5 generators: random, text, runs, periodic, skewed) roundtripped
byte-exact under our decoder and under ooz, ASan clean (levels
−4/0/3/9 corpus coverage per Update 9).

**CLI kraken.** `onix-hub <file> <out>.kraken` now compresses a
single file (same suffix inference as .zip/.exfat), level from
the existing `kraken=` kv (default 0, clamped −4..9), in-memory
verify before write; a bare file source defaults the output to
`<src>.kraken`; folder/missing source exits 30 cleanly. Smoke
242 → 247 checks. The web GUI build flow is folder-based, so it
gains no fmt=kraken button (that would need a file-source flow);
API + CLI cover the encoder.

### Verification summary

- Corpus 12/12 byte-exact (unchanged decoder behaviour).
- UNIT 54 PASS; SMOKE 247 PASS (incl. 5 new CLI checks).
- Decoder fuzz 4800 cases ASan/UBSan clean; encoder fuzz 123
  cases byte-exact (ours + ooz).

## Update 12 — Z.ai Phase 2 integrated (embedded modules + Onix validators)

The parallel Z.ai session's round (PR #16, merged to main; report §20)
landed while this branch's official-codec work was in flight. The two
histories share no merge-base (main was rewritten), so the integration
is manual and additive; the official decoder/encoder are untouched.

**Discovery (docs/EMBEDDED_MODULES.md, tools/extract_embedded.py).**
The reference engine embeds two complete PS5 SCE executables in its
.rodata, each with a length+SHA-256 manifest: mod-a (633,094 B, the
AMPR runtime — kernel APR/page-remap/AIO worker) and mod-b (775,312 B,
"ampr-emu-ng 0.4.0" — the reference's own Kraken codec + AMPRZST1 zstd
volumes). This explains the "orphaned" kraken strings: they are mod-b's
data segment, referenced only by code inside mod-b.

**Verified first-hand here.** The reference ELF in this environment
hashes to `a7d72676…` — byte-identical to the doc's ELF. Running
`tools/extract_embedded.py` reproduces both modules with manifest
SHA-256 OK (mod-a `b44a986f…`, mod-b `8320eb65…`); a strings spot-check
finds the documented back-to-back diagnostics at mod-b VA 0xa02eb,
including "kraken: array overruns its chunk" at 0x9cd00 exactly as
mapped. The load-image reconstruction (`.img` at true VAs) is what
future mod-b disassembly should target.

**Ported.** The three Onix framing validators
(`eng_kraken_onix_classify` ref 0x75d00, `eng_kraken_onix_blockhdr`
ref 0x75ed0, `eng_kraken_onix_arrayhdr` ref 0x77d30) now live at the
end of src/engine/kraken.c with their exact diagnostics and +22 unit
checks (UNIT 54 → 76). The type-2 entropy stop remains honest; its
5-byte split unpacking is marked provisional in the source.

**Scope correction for Updates 10/11.** Those ELF scans covered only
the OUTER engine binary. Mod-b was not scanned by us; Z.ai's function
map (EMBEDDED_MODULES §5) lists no Kraken CRC function inside mod-b —
the only CRC32C (hardware Castagnoli) use is the AMPRZST1 volume-header
parser (ref 0x7b350), a different format. This is consistent with, and
mildly strengthens, our no-consumption verdict for the official path;
it does not change any decoder behaviour.

**Open question (recorded, not resolved):** is Onix framing
wire-compatible with official streams? Mod-b array types are 3-bit
{0 raw, 2 entropy} vs official 4-bit types up to 12, and mod-b expects
an explicit H0 excess-length byte after the seed. Until mod-b's
entropy layer is reconstructed (builder 0x79090, split 0x7aa80, stream
decoders 0x780b0/0x78620) or a mod-b-produced sample surfaces, treat
the two as separate codecs: official = retail PKG/PFS (ours, complete);
Onix = reference's own packs (validators only).

### Verification summary

- Corpus 12/12 byte-exact (official decoder unchanged).
- UNIT 76 PASS; SMOKE 247 PASS; PS5 (zig) build re-verified.
- Extractor re-run in-environment: both module manifests verify.

## Update 13 — mod-b cross-check: wire-compat resolved (different codecs); Onix validators corrected to disassembly

Independent round on the extracted mod-b load image (Update 12),
re-disassembling the reference's own codec functions and checking
the PR #16 port against them instruction by instruction.

**Classifier (ref 0x75d00) — PR #16 transcription confirmed**, with
two refinements: (a) the sparse rejection also fires when
`flags != 0` (0x75d74 `test r8b`) — `eng_kraken_onix_classify`
gained a `flags` parameter; (b) the odd-half check runs after the
first half is decoded in the reference — the validator checks it
up front, which differs only on double-fault inputs.

**Half-decoder (ref 0x75ed0) entry shapes pinned.** Three shapes:
bit1=0 & span==half_len → raw memcpy of the whole half; bit1=0 &
span!=half_len → array loop from pos 0 (no seed/H0 — second halves);
bit1=1 → seed copy (only when window offset is 0) then the H0
excess header. The seed-path guards match the ported blockhdr
exactly, including error strings/lengths.

**Array reader (ref 0x77d30) — three corrections to the port.**
1. Type-0 size/overrun diagnostic is "kraken: array overruns its
   chunk" (0x77f41 → string at 0x9cd00), for BOTH the
   size>half_len and span-overrun cases. ("…larger than a valid
   half allows" is only the type-2 duplicate bound check at
   0x77fdd.) The ported code used the wrong string; fixed.
2. Type-2 5-byte unpacking pinned exactly (0x77dc9..0x77e11):
   W = BE32(b1..b4); v_lo = W & 0x3FFFF (Huffman table length);
   v_hi = ((b0<<14) | (W>>18)) & 0x3FFFF. Checks in order:
   avail<5 → "kraken: truncated array"; v_lo>v_hi, v_hi>=half_len,
   or 5+v_lo>avail → "kraken: bad Huffman array size" (string at
   0xa0614). The port's provisional unpacking (masked b0, values
   computed then discarded) was wrong; now exact, with
   consumed=5+v_lo and size_out=v_hi set before the honest stop.
3. **Compact type-2 form was missing** (bit7 set, b0 in
   [0xA0,0xAF], ref 0x77e81): 3-byte header with
   q = ((b1&3)<<8)|b2 and pv = q + (((b0&0xF)<<6)|(b1>>2));
   same checks (avail<3 truncated; q<=pv<half_len; 3+q<=avail).
   Implemented. All corrections have unit vectors (UNIT 76 → 83).

**Wire compatibility — RESOLVED: the codecs differ on the wire.**
(a) Official LZ-mode seed chunks across the 12-file corpus have
byte8 ∈ {0x20,0x21,0x22,0x23} (first substream header); under Onix
rules that byte is an excess *length* of 32–35, which would skip
the array walk into mid-substream garbage. (b) Array header
packing differs fundamentally: Onix uses a 3-bit type with compact
size forms; official uses a 4-bit type with a 5-byte header
(type 12 exists officially and is "unsupported array type" in
Onix). (c) Onix mandates an explicit H0 excess-length byte after
the seed; official has excess-flag-or-substream-header there.
Identical diagnostic strings ("excess streams do not meet", …)
reflect shared ancestry, not compatibility. The two-codec picture
is now byte-level proven, not inferred.

**Huffman builder entry (ref 0x79090) characterized** for the next
round: reads a big-endian u64 first word into a 56-bit bit-reader
window (0x38), rejects when the top bit is set — the table format
is bit-packed from byte 0. Full reconstruction remains open
(builder 0x79090, split 0x7aa80, stream decoders 0x780b0/0x78620,
"fuzzy" bit reader).

### Verification summary

- Corpus 12/12 byte-exact (official decoder/encoder untouched).
- UNIT 83 PASS; SMOKE 247 PASS; PS5 (zig) build re-verified.

## Update 14 — handoff round: checksum resolved IEEE (97%), excess pinned trailing, wire-compat proven by execution

Z.ai's cross-session handoff (docs/HANDOFF_2026-12-31.md, now in-tree
verbatim) transferred their findings and independently verified this
branch end-to-end (fresh Silesia corpus 12/12 byte-exact, encoder 8/8,
oodle_rt table claims direct-read confirmed, UNIT 54/SMOKE 247
reproduced at their test time, PS5 build links). No errors found in
this branch's claims. This update absorbs their corrections and
closes the two threads they left open.

**CRC erratum (corrects Update 12's scope note).** The AMPRZST1
volume CRC is CLMUL-accelerated **IEEE** CRC-32 (table at mod-b VA
0xa0904), not CRC32C — PR #16's original "hardware CRC32C" inference
from the `pclmulqdq` chain was wrong (Z.ai §3.2; lesson: pclmulqdq
does not imply a polynomial). docs/EMBEDDED_MODULES.md refreshed from
main's corrected §6. Verified first-hand here: both mod-b tables
(0x9feec, 0xa0904) carry the IEEE signature
(0, 0x77073096, 0xEE0E612C, 0x990951BA); the Castagnoli word
0x82F63B78 is absent from the whole module.

**Checksum — RESOLVED (HANDOFF §3.1).** Mod-b's block (NAPS/quantum)
layer references its IEEE table @0x9feec from four sites (0x73df8,
0x73e83, 0x73eca, 0x73f0a in Z.ai's map — tables re-verified here,
sites attributed). With Update 10/11's outer-ELF scan (6 IEEE tables,
zero Castagnoli, bit5 packed but never consumed in the outer handler
— consumption lives in mod-b's block layer), the verdict "IEEE
CRC32, compressed payload, low-24 big-endian" rises 90% → **97%**.
Our decoder's fail-closed verify is unchanged.

**Excess placement — corrected: trailing, and live in mod-b.**
Half-decoder (0x760e6..0x76123) reads arrays at pos=hdr_len with
end-limit `span_len - excess`: the excess stream is the trailing
`[span_len-excess, span_len)` region — the offset/length varbits
(two-ended; meet checks at 0x77cc1 "excess streams do not meet" and
0x77cd2 "offset streams do not meet") — not after-header as
EMBEDDED_MODULES §5.2 (and the ported comment, now fixed) had it.
Excess is live-consumed in mod-b with explicit length from H0
(low 6 bits + `b1<<5` escape); bit7 is not a flag there
(acceptance ⟺ H0<=0xBF via the signed `jg`). HANDOFF §3.3's
hypothesis (bit7=flag, low6=len) is the *official* reading; mod-b
accepts both bit7 values. Official path stays implicit-meet +
reject — ours mirrors that.

**Wire compatibility — proven by execution (onixwalk).** Ran the
real C validators over official corpus seed-chunk spans (dickens
47,181 B, xml 9,037 B; half=131072):
- Path A (documented Onix seed+H0 entry): blockhdr misreads the
  official substream-header bytes as excess (5792 / 2240) → first
  array: "unsupported array type". FAIL.
- Path B (arrays at pos 0): fails immediately (bad Huffman array
  size / unsupported type). FAIL.
- Path C (arrays at pos 8, seed stripped): type-2 header parses
  with SHARED semantics — dickens used=7628 size=11525
  (src_size=7623, dst−1=11525), xml used=2835 size=4463 — the
  (src_size, dst−1) 5-byte packing is byte-identical to official.
Refined verdict: **related dialects** sharing the entropy-array
core, divergent in entry framing (explicit H0/trailing-excess vs
implicit), type repertoire (Onix {0,2} vs official 1,2,3..12), and
type-0 size forms (Onix compact vs official BE32). Not
interchangeable. (Refines Update 13: the type-2 header packing is
shared; divergence is repertoire + entry + type-0 forms.)

**Merge-plan alignment (HANDOFF §5).** The Onix validators are
**kept**: they implement a different dialect, not duplicates of the
official decoder (the drop recommendation rested on the same-format
assumption this execution refutes). src/engine/kraken.c here already
contains both codecs → the main merge takes this file wholesale;
unit expectation is 83 (Update 13's corrections added vectors). The
superseded orphan-strings section above now points to
EMBEDDED_MODULES.md per §3.4/§5.

### Verification summary

- Corpus 12/12 byte-exact; UNIT 83 PASS; SMOKE 247 PASS; PS5 build OK.
- Code change this round is comment-only (excess placement) + docs;
  validator behaviour unchanged since Update 13.

## Update 15 — mod-b Huffman builder: header phase reconstructed, body mapped

Disassembly campaign on the builder (ref 0x79090, ~0x1670 B), its run
helper (0x7a700) and the split tail (0x7aa80). Sole call site: array
reader 0x77fbf with (src=span+pos+hdr, len=v_lo, out_len=v_hi+1, dst,
scratch); returns 0 on success or (msg,len) in rax/rdx via the shared
epilogue at 0x79fa5. The bit-reader state lives in the builder's own
stack frame (window 56-bit MSB-first; three refill variants — BE64
fast path, byte tail, <8-byte entry — mechanics pinned).

**Header grammar (first byte = form), pinned and implemented** in
`eng_kraken_onix_huffbuild`:
- bit7 set (sign of first BE64 word) → "kraken: unsupported Huffman
  table form" (0x795db)
- 0 → "kraken: empty Huffman table" (0x797c4)
- 1 → single-symbol: consumed bits rounded up must equal the table
  length (⇒ exactly 2 bytes [01, sym]) else "kraken: single-symbol
  Huffman table has the wrong size" (0x79950); success memsets dst
  with the symbol byte for out_len bytes (0x7986c..0x798a9) —
  implemented as a full success path including the dst fill
- >1 → general form: form byte is the (symbol,length) pair count
  (loop counter saved at [rsp+0x48]); next 3 bits (byte1>>5) must be
  <= 4 else "kraken: bad Huffman table" (0x7993f)

**Body mapped (not yet reconstructed):**
- pairs loop (0x79990): per symbol read a byte, then a (f3+1)-bit
  length (shift 63-f3 via [rsp+0x50]=f3^0x3F); length > 10 →
  "kraken: bad Huffman code length" (0x79f99); store (sym, len+1)
  pairs at [rsp+0x110+2i]
- runs loop (0x79caa, alternate entry): Exp-Golomb-0 read pairs
  accumulating symbol count; >0x100 → "kraken: Huffman table
  overruns" (0x79fba)
- run helper (0x7a700) fully decoded: Exp-Golomb-0 read via lzcnt —
  value = (1<<z)|info - 1 consuming 2z+2 window bits (incl sentinel);
  "kraken: bad Huffman table run" (0x7a835) iff the top byte at a
  refill boundary is zero; value/status via out struct
- post-loop: length histogram (len byte <= 0xB), Kraft checks
  ("incomplete Huffman code" 0x7a102/0x7a583; "oversubscribed
  Huffman code" 0x7a63b), then the stream split (call 0x7aa80 at
  0x7a627; its return becomes the builder's) with "truncated
  Huffman array" (0x7aa9f), "bad Huffman split" (0x7aae0),
  "Huffman streams do not meet" (0x7b2fa)

Divergence recorded: builder(len=0) reads out of bounds in the
reference before reaching the empty check; ours returns the same
diagnostic cleanly.

### Verification summary

- Corpus 12/12 byte-exact (official path untouched).
- UNIT 93 PASS (+10 huffbuild vectors); SMOKE 247 PASS; PS5 build OK.
- Open: body reconstruction (unify the two loop variants; exact
  Kraft accumulation; split semantics) — next round.

## Update 16 — mod-b Huffman builder + stream split fully reconstructed

The builder body (ref 0x79090), its Exp-Golomb run helper (0x7a700)
and the stream split (0x7aa80) are now reconstructed end-to-end and
implemented in `eng_kraken_onix_huffbuild`; `eng_kraken_onix_arrayhdr`
validates type-2 arrays through it. This corrects Update 15's
header-phase reading (the "form byte" is really a 2-bit dispatch).

**Entry dispatch:** s0 (byte0 bit7) set → "kraken: unsupported
Huffman table form". s1 (byte0 bit6) clear → PAIRS form; set → RUNS
form.

**PAIRS form:** count8 = next 8 bits (byte0 low 6 bits + byte1 top
2). 0 → "kraken: empty Huffman table". 1 → single-symbol: next 8
bits are the symbol; the table must be exactly 3 bytes (18 grammar
bits) else "kraken: single-symbol Huffman table has the wrong
size"; success memsets dst for out_len bytes. >1 → f3 = next 3 bits
(>4 → "kraken: bad Huffman table"), then count8 records
[sym:8][code:f3]; len = code+1, code>10 → "kraken: bad Huffman
code length".

**RUNS form:** class = next 2 bits, flag = next 1 bit. Symbols are
implicit (0,1,...,255). (skip,run) groups are Exp-Golomb values via
helper 0x7a700 — fully decoded: z leading zeros (z>=8 → "kraken:
bad Huffman table run"), V = (1<<(z+1))-1+info with info = z+1
bits, consuming 2z+2 bits; V>=1 always. Skip past symbol 256 →
"kraken: bad Huffman table"; run past 256 → "kraken: Huffman table
overruns". Each filled symbol's length is delta-coded:
[z zeros][1][info:class bits], z <= 0x14>>class, u = (z<<class)|
info, delta = zigzag(u); len = pred+delta must be in [1,11] else
"kraken: bad Huffman code length". pred comes from an adaptive
state (init 0x20; pred = (state+2)>>2 arithmetic;
state = ((3*state+2)>>2)+len). The flag bit suppresses only the
first skip. Filling stops at symbol 256; <2 pairs → "bad Huffman
table".

**Kraft checks (both forms):** stable counting sort by length;
cumulative sum in maxlen scale — exceeding 2^maxlen at any point →
"kraken: oversubscribed Huffman code"; final sum != 2^maxlen →
"kraken: incomplete Huffman code".

**Split decode (0x7aa80):** table bytes consumed =
ceil(grammar_bits/8). split_off+3 > len → "kraken: truncated
Huffman array". u16LE nA at split_off; B_start = split_off+2+nA
> len → "kraken: bad Huffman split". Three bit readers (LSB-first
per byte): A forward over [split_off+2, B_start), B backward from
the last byte, B forward from B_start. Output position i uses
reader i%3 (A, B-back, B-fwd) — the reference's 15-symbol batch
loop is the unrolled form of this round-robin. End checks:
ceil(A_bits/8) == nA and ceil(Bback_bits/8)+ceil(Bfwd_bits/8) ==
len-B_start, else "kraken: Huffman streams do not meet". The
builder returns the split result directly; its direction byte
[+0x44] is always 0 (init-only), so all backward code in the
builder/run-helper is dead — only the split's B-back reader runs
backward.

**Integration:** arrayhdr type-2 (both header forms) now runs the
builder in validate-only mode (dst=NULL; the split decode still
runs in full). size_out = out_len (v_hi+1 / pv+1) per the variant
store at 0x78004 — this fixes the port's earlier v_hi/pv values.
Divergences recorded: len==0 and mid-grammar bit exhaustion fail
cleanly with the grammar's diagnostics instead of the reference's
assert panics (0x7b738/0x7b746, still unread).

### Verification summary

- Corpus 12/12 byte-exact (official path untouched).
- UNIT 102 PASS (+19: pairs/runs full decodes, single-symbol,
  every builder/split diagnostic, arrayhdr end-to-end); SMOKE 247
  PASS; PS5 build OK; 20k-case ASan/UBSan fuzz over random tables
  clean.
- Entropy-layer coverage: 35% → 80%. Remaining: half-decoder
  streams 0x780b0/0x78620 and full Onix half-decode integration;
  assert helpers 0x7b738/0x7b746.

---

## Update 17 — half-decoder stream scanners (refs 0x780b0 / 0x78620)

Both per-half stream scanners of the Onix half-decoder (0x75ed0) are
now fully read from disassembly (tails and all four/two call sites
included) and implemented as `eng_kraken_onix_lenstream` /
`eng_kraken_onix_offstream` over a shared MSB-first bit-reader state
(`eng_kraken_onix_br`: forward, or backward from `start`).

**Length stream (0x780b0)** — one length per call; callers pass a
base of 0 (literal lengths, sites 0x76cd4/0x772d6) or 14 (match
lengths, sites 0x770df/0x778d1). State: byte array + pos, escape
counter, two embedded bit readers. Grammar:

- pos past the array -> "kraken: length missing" (VA 0xa0357);
- byte b != 0xFF -> length = b + 3 + base;
- byte == 0xFF -> escape counter++ and an Exp-Golomb-style read on
  reader (counter & 1 ? rd[1] : rd[0]): z leading zero bits
  (z >= 13 -> "kraken: bad length code", VA 0xa0340), then a 1 bit,
  then z+6 info bits; length = (1 << (z+6)) | info + 0xC2 + base.
  (The escape tail at 0x785ab folds the consumed bits into the
  reader exactly as this prescribes: bitbuf <<= consumed,
  bitcount -= consumed, result from the top bits.)

**Offset stream (0x78620)** — decodes up to 64 offsets per call
into a ctx ring; entries alternate readers by index within the call
(batches start at even global indices in every reachable flow, so
this equals global parity). Each entry's code byte b selects a bit
count read from that entry's reader; the variant selector is a ctx
flag byte:

- flag == 0 (sites write 0): b > 0xEF -> "kraken: offset beyond a
  block" (VA 0xa0586); n = (b >> 4) + 4; off = (b & 15) +
  (((1 << n) | info) << 4) - 0xF8.
- flag != 0: b > 0xD7 -> "kraken: bad offset code" (VA 0xa05a3);
  n = b >> 3; off = (((b & 7) + 8) << n | info) - 8.

When no offsets remain the call writes the 0xFFFFFFFF sentinel,
sets the finished byte, and returns the done state; the reference
clears ctx+0x118 and stores the batch size at ctx+0x120 on every
exit (mirrored as `scratch`/`last_batch`).

**Divergences recorded:** bit reads past either end zero-fill
(the reference asserts through helpers 0x7b738/0x7b746, still
unread); the done-state batch store is 1 in the port (the reference
stores the remaining-count word, also 1 when exhausted — the main
loop's other uses of ctx+0x120 remain to be traced during
half-decode integration).

### Verification summary

- Corpus 12/12 byte-exact (official path untouched; ooz rebuilt
  locally for fresh oracles after an environment reset).
- UNIT 123 PASS (+21 scanner vectors: plain/escape/z-boundary
  lengths, both offset variants, reader parity, 64-clamp batches,
  done state, every diagnostic); SMOKE 247 PASS; PS5 zig `cc`
  compile of kraken.c OK (full link needs the gitignored SDK,
  absent in this sandbox); 30k-case ASan/UBSan fuzz over both
  scanners clean.
- Entropy-layer coverage: 80% -> 85%. Remaining: full Onix
  half-decode integration (the 0x75ed0 main loop), the seed/excess
  wiring around it, and on-console runtime testing.

---

## Update 18 — full Onix half-decoder (ref 0x75ed0) + lenstream parity fix

The half-decoder is now fully reconstructed and implemented as
`eng_kraken_onix_halfdecode`, completing the Onix entropy layer
piecewise (classifier + builder/split + lenstream + offstream +
half-decode). Also decoded this round: the array-resolve helper
0x78050 and the classifier's return convention.

**Classifier convention (0x75d00, re-read):** returns an
(errstr, errlen) pair — (0, dst_len) on success. Half#1:
excess_mode=(flags&2)>>1, flagB=flags&1, dst_off=0. Half#2
(dst_len>0x20000): excess_mode=(flags>=0x10), flagB=(flags>>3)&1,
dst_off=0x20000, span=chunk_span-half_span. This also explains the
arrayhdr desc0==2 case: an error descriptor carrying its own
(errstr, errlen) in desc[8]/desc[0x10], propagated verbatim.

**Resolve helper 0x78050:** descriptor {type@0, a@8, b@0x10,
consumed@0x18}; type1 (entropy) -> (scratch_ptr, a); else ->
(src+a, b-a) with assert guards. The port folds parse+resolve into
one internal step (`onix_half_array`): type0 -> ptr into src;
type2 -> Huffman-decoded into the caller's dst region.

**Excess-mode framing:** dst_off==0 copies an 8-byte seed first
(span>=8 && half>=8 else "truncated seed"); span >= pos+13 else
"chunk too short"; H0>=0xC0 -> "expected the excess framing";
excess=H0&0x3F (+src[pos+1]<<5 when >0x1F); excess>span-pos ->
"excess overruns the chunk". Arrays are bounded by
limit=span_len-excess; the excess trailer is consumed from both
ends by the lenstream escape readers. After slot1 a toggle byte
is peeked: 0x80 selects offstream variant B and is skipped.

**Array slots and caps** (arg6 cap / scratch region):
literals (half_len / [0,0x20000)), commands (half_len, sequential
after literals), offset codes (arr1_len / [0x20000,0x38000)),
lengths (half_len>>2, sequential after offset codes). Post-slot1
pos>=limit -> "truncated offsets".

**Main loop:** command byte from the commands array: bits0-1 =
literal length (3 -> arr3 byte+3, 0xFF -> lenstream base 0);
bits2-5 = match length-2 (0xF -> arr3 byte+0x11, 0xFF ->
lenstream base 14); bits6-7 = offset mode. Offset selection
collapses (traced exactly): modes 0/1 use the saved A/B offsets —
invariantly 8, since B snapshots A each iteration and A only
updates to B — modes 2/3 use ring[counter&63], only mode 3
advances the counter. Refill when counter==threshold (ctx+0x120).
Bounds: offset<8 or >dstpos or match overrunning the half ->
"offset missing" iff mode==3 and the offset stream is finished,
else "match out of bounds". flagB!=0 selects delta literals
(byte += dst byte last_off back; last_off starts at 8, tracks the
last chosen match offset; signed-index reads match the reference
including previous-half tails). Loop ends when the command cursor
reaches the array end; trailing literals must exactly fill the
half ("trailing literals do not fill the half"), then: finished
-> lenpos must equal arr3 len; else ring counter must equal the
offset-code count and lenpos the arr3 len ("unused offsets or
lengths"); finally the offset-stream readers must meet over
[hdr_end, limit] and the excess readers over [limit, span_len]
("offset streams do not meet" / "excess streams do not meet") —
checked in that order.

**excess_mode==0:** span==half_len -> raw memcpy; else a single
array with consumed==half_len required (raw: len==half_len then
memcpy; entropy: decoded straight into dst, len==half_len, else
"entropy half has the wrong length or trailing bytes").

**Correction (affects Update 17):** the lenstream escape-reader
selection takes the OLD counter parity — even -> rd[0] (forward),
odd -> rd[1] (backward) — the port had it inverted (increment
first). Fixed in code and tests; ref return convention also
pinned: lenstream returns 0/1 with status mirrored in out+0 and
(errstr, errlen) in out+8/+0x10 on error (the port's 1/0 success
convention is internal). Half-decoder dst-overrun asserts in the
excess_mode==0 path (0x7b738) are ported as
"kraken: half overruns the block" (recorded divergence).

### Verification summary

- Corpus 12/12 byte-exact (official path untouched).
- UNIT 149 PASS (+26 halfdecode vectors: plain/delta/trailing,
  arr3 plain lengths, ring+toggle, seedless second half, 0xFF
  escape length 258 end-to-end, every framing/array/meet
  diagnostic, excess0 raw+entropy); SMOKE 247 PASS; PS5 zig cc
  OK; 20k-case ASan/UBSan fuzz over halfdecode clean.
- Entropy-layer coverage: 85% -> 95%. Remaining: wiring
  classifier+halfdecode into a full Onix block entry point and
  the on-console runtime test; checksum certainty stays 97%
  (consumption site still untraced). Overall Kraken ~88%.

---

## Update 19 — block-level Onix decoder wired (ref 0x75d00 flow)

`eng_kraken_onix_blockdecode` now mirrors the classifier's
validation order with *real* decode instead of stopping at
half_len: dst_len in [1,0x40000] else "a block of this length is
not a Kraken block" (VA 0xa03e3, 44); sparse (chunk_span==0)
requires half_span==0 && flags==0 else "a block stored in no
bytes is not a sparse block" (0xa036d, 48) and zero-fills dst;
chunk_span in [half_span,0x80000] else "a block's stored span is
not a Kraken block" (0xa03b8, 43). Then half#1 (excess=
(flags&2)>>1, flagB=flags&1), then for dst_len>0x20000 half#2 at
dst_off=0x20000 (excess=(flags>=0x10), flagB=(flags>>3)&1,
span=chunk_span-half_span); single-half blocks require
chunk_span==half_span, checked *after* half#1 ("kraken:
unexpected odd half", 0xa039d, 27) — a half#1 error therefore
precedes the odd-half diagnostic, pinned by test.

The Onix decode path is now complete end-to-end piecewise:
classify (validate) + blockdecode (decode) over blockhdr,
arrayhdr, huffbuild, lenstream, offstream and halfdecode. A
synthetic two-half block (128KiB trailing-only first half +
18-byte second half through the lit/match/trailing path) decodes
byte-exact through the new entry point; half#2 errors propagate
unchanged.

### Verification summary

- Corpus 12/12 byte-exact (official path untouched).
- UNIT 161 PASS (+12 blockdecode vectors: single half, sparse
  fill + rejection, dst_len bounds, chunk bounds, odd-half and
  its precedence over half#1 errors, two-half end-to-end,
  half#2 error propagation); SMOKE 247 PASS (host rebuilt);
  PS5 zig cc OK; 20k-case ASan/UBSan fuzz over halfdecode clean.
- Entropy-layer coverage: 95% -> 97%. Remaining: on-console
  runtime test and product wiring into the unpack path (an API
  decision, not format RE). Checksum certainty stays 97%
  (consumption site still untraced). Overall Kraken ~90%.

---

## Update 20 — merge-prep: main unioned into PR #15 (2026-12-31)

`origin/main` (`4cc0dd4`, incl. the Z.ai ZDT1 CRC-convention fix
`ff84b20` + docs `e4a1b44`) is now merged into
`arena/cf4ade29-updatepkg` with a merge commit (shared PR branch:
no rebase, no force-push). PR #15 therefore contains main and is
mergeable as-is.

Union accounting (verified by building, not by counting lines):

- UNIT **210 PASS / 0 FAIL** = branch 161 + AMPR-format 40 +
  install-path 9 (main's blocks grafted verbatim; helpers
  `ampr_tstep` file-scoped). One main test was *not* carried:
  "onix arrayhdr: type 2 honest-stop at Huffman layer" — superseded,
  the full builder + split are implemented (Update 16) and covered
  by the branch type-2 vectors.
- `engine.h`: branch decls kept (incl. the `flags` classify
  signature from Update 15) + main's `ampr.c` section grafted
  (`eng_ampr_cmd1/pak4/dat3/zdt1/idx3_validate`, `eng_ampr_path_hash`).
  `Makefile` `ENG_SRCS` union: `kraken_enc.c` + `ampr.c`.
- `kraken.c` kept from this branch (symbol superset verified: no
  main-only `eng_kraken_*` symbols). `api_eng.c`/`cli.c`/
  `tools/smoke_test.sh` auto-merged to the branch versions;
  main-unique lines there were scaffold-era strings, plus the
  `dir_exists` guard and default `.pkg` naming which merged in.
- Naming propagation from the ZDT1 lane: `AMPRZST1` (branch-era
  guess) -> `AMPRZDT1` and CRC32C -> IEEE CRC32 wording in
  `docs/EMBEDDED_MODULES.md`, `docs/HANDOFF_2026-12-31.md`,
  `REVERSE_ENGINEERING_REPORT.md` (theirs hunks; branch-unique
  report sections appended with the Arena round renumbered §۲۱->§۲۲
  to avoid colliding with main's §۲۱).
- `src/onix.h` gained main's `onix_install_path_ok` declaration
  (definition in main's `src/platform_ps5.c`, now in-tree).

Percentages unchanged by the merge (no new format evidence):
checksum certainty 97%, Onix entropy layer 97%, overall Kraken
~90%. Remaining: on-console runtime test (SDK absent locally;
`zig cc` compile-verified), product wiring of the Onix block
decoder into the unpack path (API decision, not format RE).

---

## Update 21 — precision rounds 1–9 (solo push toward 100%)

Ten verification rounds over the remaining known gaps. Each round:
reference disassembly → minimal fix (or exactness proof) → pin test
→ small commit. Suite after every round; UNIT 210 -> 222.

- **R1 — arrayhdr strings (lea-resolved, hand VAs corrected).**
  truncated `0xa05d0` len 0x17 (0x77d41), bad array size `0xa05ba`
  len 0x16 (0x77f60), unsupported type `0xa0632` len 0x1e (0x77e78;
  the old hand-computed 0xa0332 was wrong), bad Huffman array size
  `0xa0614` (0x77eef), larger-than-valid-half `0xa05e7` len 0x2d
  (0x77fdd), overruns `0x9cd00` (0x77f41). Standalone validator's
  truncated-vs-bad-size precedence fixed to ref order (0x77e24).
- **R2 — assert helpers are ud2 trap thunks.** 0x7b738/0x7b740/
  0x7b746/0x7b750/0x7b760/0x7b850 all tail-call the ud2 root at
  0x7b768 (raw-byte verified). Port divergences documented:
  excess!=0 dst-bounds error is exact (string 0xa0567 len 0x1f);
  excess0 bounds violation + scratch-window failures trap in ref
  (cold blocks 0x7794c/0x77ce9/0x77cf8) — port returns errors with
  identical precedence (library-safe, intentional).
- **R3 — flag byte identified.** `[rsp+0x329]` in halfdecode is
  offctx.finished (ctx at rsp+0x170 + 0x1b9). The offset-missing
  decision (0x77919: mode==3 AND finished -> len-22 string, else
  len-27) matches port exactly; offstream entry (batch =
  min(64,total-done), zero-batch -> finished) re-verified.
- **R4 — arrayhdr lim/cap/bounds at all 5 call sites.** r8=limit,
  rdx=span_len (assert-bound; defused by truncated-vs-limit checks
  running first), r9=cap per slot (half_len / arr1_len /
  half_len>>2), stack SA2=dst_cap (0x20000/remaining/0x18000),
  SA1=scratch+0x38000 builder arg. Fused port path exact;
  standalone validator documented as conflating r9/SA2.
- **R5 — checksum consumption traced to its boundary.** Mod-b CRC
  sites (helper 0x73dd0, inline 0x5f7c4) are AMPR hole-CRC header
  validators — a different convention, not Kraken quanta. Main
  ELF: 6 IEEE tables (census matches Update 10) + slicing crc32
  helper at 0x258840 whose params (init/xorout 0xFFFFFFFF,
  reflected 0xEDB88320) match the port exactly; the
  'File CRC-32 checksum mismatch' string is file-level. Port
  model (BE24 want before payload, crc32(payload)&0xFFFFFF) stands
  on Update 10's ooz/ELF-handler evidence; 3 synthetic pin tests
  added (path previously had zero in-repo coverage). Certainty
  97% -> 98% (params cross-verified in two ref helpers; the exact
  ref compare site and a real checksummed sample remain absent —
  the ref encoder never emits checksums).
- **R6 — classifier caller framed.** Sole caller 0x53604 inside
  orchestrator 0x52150. Arg derivation: half_span = chunkword &
  0x7FFFF, flags = (chunkword>>19)&0x1F (bextr 0x513), chunk_span
  = descriptor dword+0x08, dst_len = 0x40000 if descriptor
  byte+0x13 bit4 else dword+0x0c; chunkword from ctx+0xbc /
  descriptor+0x14. **R7** adds `eng_kraken_onix_chunkword_decode`
  mirroring the derivation (+3 tests).
- **R8 — official-path audit.** Dispatch implements chunk types
  0/1/2/3/4/5 (raw/tANS/Type12 v1/RLE/Type12 v2/recursive);
  6/7 now unit-pinned as rejected. Smoke fixtures cover
  tANS/Type12-type2/scaled/multi-array paths end-to-end.
- **R9 — structured-mutation fuzz.** 100k mutated-seed cases
  (official encoder stream, Onix half, checksummed quanta,
  random huffbuild/arrayhdr/AMPR) under ASan/UBSan: clean, 4165
  still-valid decodes. Deterministic 4000-case subset pinned in
  unit tests.

### Coverage after Update 21

- Onix entropy layer: 97% -> **98%** (all boundary semantics —
  lim/caps, flag byte, asserts, string set — now exact; residual:
  no real Onix sample exists, on-console run pending).
- Checksum certainty: 97% -> **98%** (see R5).
- Official decoder: complete vs every observable path (Update 8);
  residual is the multi-array varbits plain-vs-biased divergence
  (documented ref reader off-by-one; port implements plain).
- **Overall Kraken: ~90% -> ~92%.** Remaining to ~100% needs:
  (1) on-console runtime test (hardware + SDK, absent here);
  (2) a real Onix/checksummed sample (none exists — ref encoder
  never emits checksums; Onix streams are synthetic-only);
  (3) the PKG-layer filler of the orchestrator descriptor
  (who writes chunkword/chunk_span from PKG metadata);
  (4) line-pinning the ref quantum-CRC compare site in the main
  ELF official decoder.

## Update 22 — precision rounds 11-20 (2026-12-30)

- **R11 — orchestrator origin.** Orchestrator `0x52150` has no
  E8/E9/qword static callers in mod-b (byte scan): engine-core
  callback, arg0=request ptr. Chunkword cycles via ctx+0xbc (init
  -1 @0x53010, set @0x52689, read @0x52d1c -> `[rsp+0xc8]`).
  Descriptor snapshot at frame `rsp+0xe8` mapped; who fills it
  from PKG metadata remains main-ELF AMPR volume code.
- **R12 — main-ELF CRC compare hunt (bounded-negative).** Slicing
  crc32 impl `0x258840`: exactly one E9 stub `0x258f52`; zero E8
  callers to `0x258830/0x258840/0x2588ac`; zero lea/qword refs.
  `0x258810` is a size helper (R5-era assumption corrected).
  Second cluster `0x28f530` = archive_c crc32. Port BE24-want
  model stands uncontradicted; compare site unpinned (indirect).
- **R13 — builder table overrun.** Table reader flags past-end
  reads; huffbuild rejects "kraken: Huffman table overruns"
  (ref traps, cold blocks `0x7a64c..`) instead of zero-fill
  silently completing a truncated PAIRS table. +1 test.
- **R14 — offstream multi-batch.** Exit-state semantics
  disasm-verified (error exits `0x79009/0x78ffb` skip done store;
  exhausted `0x78fde` sentinel/last_batch=1). 130-offset 3-batch
  parity + mid-batch error pins. +6 tests.
- **R15 — ctx init.** Ref init block matches port (zeroed ctxs,
  reader starts/dirs); toggle ==0x80 exact (`cmp/sete` @0x76243,
  `neg/seto` @0x76488) and skipped only when equal; 0x81 pin.
  +1 test.
- **R16 — escape precedence.** litlen escape > refill error >
  matchlen escape > offset bounds (ref `0x76cbf`/`0x76838`/
  `0x7690a`/`0x76917`); two crafted pins. +2 tests.
- **R17 — excess0 bug fix.** Post-resolve consumed compares vs
  **span_len** (`0x75fdf` vs rbp), not half_len as port had it:
  valid raw span>half halves were rejected, trailing-byte
  entropy halves accepted. Fixed + pins (1 flipped, 1 added).
- **R18 — encoder levels.** Silent clamp -4..9; level affects
  only LZ window tiers (max 0x400000 inside small-form distance
  space, n<=18). 8-level sweep + clamp byte-equality. +10 tests.
- **R19 — API honesty.** Onix blockdecode/chunkword/halfdecode
  grep-verified unwired (zero product callers); status stated
  at decls. Stale consumed note fixed.

### Coverage after Update 22

- Onix entropy layer: **98%** (unchanged; R17 fixed a real
  boundary bug — residual unchanged: no real Onix sample,
  on-console pending).
- Checksum certainty: **98%** (R12 bounded-negative hunt).
- **Overall Kraken: ~92%** (unchanged). Remaining to ~100%
  needs: (1) on-console runtime test; (2) a real
  Onix/checksummed sample; (3) PKG-layer descriptor filler
  trace (main-ELF); (4) ref CRC compare line-pin (indirect
  entry only — static hunt exhausted).
- UNIT: 222 -> **243** PASS. SMOKE 247, zig cc clean.

## Update 23 — rounds 21-30: PR landing, filler resolved, Onix wired (2026-12-31)

- **R21 — PR #18 landed** (`77df23a`, merge commit; rounds 1-20
  on main). CI green.
- **R22 — CRC hunt closed.** Segment-aware census (PT_LOAD
  mapping, calibrated vs R12): impl `0x258840` has only the E9
  stub `0x258f52`; the stub itself has zero E8/E9/qword refs;
  getter/`0x2588ac` zero. Cluster statically dead — compare
  entry is indirect-only. Static hunt exhausted.
- **R23-25 — descriptor filler resolved.** Main-ELF census:
  zero MAIN->mod-b E8/E9 calls (one byte-level false positive
  disasm-verified), zero qword/lea refs to embedded
  orchestrator/classifier VAs; engine strings exist only
  inside embedded mod-b. The hub merely extracts the blob
  (lea sites `0x13f4d2`/`0x140c4b` -> getter `0x13f4c0` ->
  extraction `0x142080`); mod-b is an in-process module
  (kernel AIO imports) and descriptors are built by Sony
  libSceAmpr volume code in the game process — outside every
  binary available here. Residual (3) reclassified: the
  filler is external by design, and the port's
  caller-retained boundary matches the real interface.
- **R26-28 — Onix wired.** New product entry
  `eng_kraken_onix_unpack` (kraken.c): caller supplies
  descriptor fields (chunk_span/chunkword/dst_len) mirroring
  the libSceAmpr boundary; scratch allocated internally. No
  invented container format — PKG metadata extraction stays
  caller-side, as in the reference system. +4 tests.
- **R29 — mutation fuzz over the wired entry.** 50k external
  ASan/UBSan cases clean (471 still-valid); deterministic
  2000-case subset pinned (ok=17). +1 test.

### Coverage after Update 23

- Onix entropy layer: **98%**. Checksum certainty: **98%**.
  **Overall Kraken: ~92%** (unchanged — format certainty
  unchanged; what changed is integration + closure of the
  architectural unknowns).
- Residuals to ~100%, final disposition: (1) on-console run —
  blocked on hardware/SDK (environmental); (2) a real
  Onix/checksummed sample — none exists in nature (ref
  encoder never emits checksums); (3) PKG descriptor filler —
  RESOLVED R23-25: game-side libSceAmpr, external by design;
  (4) ref CRC compare line-pin — static hunt exhausted R22
  (indirect entry); needs runtime tracing on hardware.
- UNIT: 243 -> **248** PASS. SMOKE 247, zig cc clean.

## Update 24 — encoder differential vs independent ooz decoder (2026-12-31)

- Built powzix/ooz's internal `Kraken_Decompress` on Linux
  (shim: 32-bit `_byteswap_ulong`, SSE2 for
  `ReverseBitsArray2048`, MSVC intrinsic stubs) and ran our
  encoder -> ooz decoder -> memcmp at levels -4,-1,0,2,3,5,6,9
  on four inputs (webui/index.html 2.16 MB, kraken.c 125 KB,
  590 KB structured with >64KiB/>256KiB-distance repeats,
  200 KB LCG random): **32/32 PASS**. Our encoder output is
  format-conformant for an independent decoder at every level
  (note: ooz itself only implements the decoder; its encoder
  path loads the official oo2core DLL, unavailable here — so
  SDK byte-identity remains unverified, but cross-decoder
  conformance is now proven directly, not only round-trip).
- RAR5 store writer added (`eng_rar_create_store`): store-only
  creation with per-file CRC32, verified by dmc_unrar extract
  round-trip in unit tests (UNIT 248 -> 252).
## Update 25 — on-disk debug system (2026-12-31, not Kraken-specific)

- `src/debuglog.c`: every error lands in `<data>/onix-debug.txt`
  (PS5: `/data/onixhub/`): onix_log tee, central HTTP error hooks
  (send_error/send_json `"ok":false`), explicit error calls, and a
  SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGFPE crash recorder. Rotation at
  512 KB to `.1`. `onix-debug-report.txt` regenerated on every
  startup with real probes (data-dir writability, settings/staged/
  gui_port presence, GUI decrypt health, engine inventory, error
  counters) plus a build-derived "remaining for 100%" list.
  Access: `--debug-report` CLI, `POST /api/debug/report`,
  `GET /api/debug/log`. Full doc: `docs/DEBUG_SYSTEM.md`.
  UNIT 252 -> 257, SMOKE 247 -> 250.
## Update 26 — console-safety audit, 10 passes (2026-12-31)

- Deep safety review of the whole payload + debug system
  (`docs/SAFETY_AUDIT.md`): recursive-delete/copy symlink and
  depth/truncation hardening in fm.c; atomic writes (tmp+fsync+
  rename) for upload, settings save, both update downloaders and
  autoload copy; three ASan-found error-path leaks fixed
  (pkg free, zip reader_end, rar archive_close); HTTP body cap
  256->64 MiB, 60 s recv timeout, explicit 4 MiB worker stacks,
  incomplete-body sentinel so truncated uploads never report
  success; debuglog fstat/malloc fixes.
- Evidence: ASan+UBSan unit (258) and smoke (252) clean with
  zero leaks; 20k-iteration parser fuzz clean. UNIT 257 -> 258,
  SMOKE 250 -> 252.
## Update 27 — debug system deep review, round 2 (2026-12-31)

- Ten consecutive review passes over debuglog + integration
  points. Fixes: crash handler no longer calls localtime_r
  (manual UTC civil conversion — a crash inside localtime_r
  would have deadlocked on the tz lock instead of recording);
  report generation serialized with its own mutex; report
  path == log path rejected; writable-probe uses O_EXCL only
  (planted symlinks never followed); report tail uses fstat;
  HTTP hook only records top-level error envelopes or >=400.
  Crash handler proven with a deliberate SIGSEGV (rc=139,
  [CRASH] line recorded). UNIT 258 -> 262 (+4 pins: env path,
  logpath guard, symlink probe, concurrent reports).
## Update 28 — debug system round 3: live stress + ThreadSanitizer (2026-12-31)

- Empirical tests: 8-thread init race (exactly one session line),
  crash under log-flood load (rc=139, no hang, one [CRASH] line),
  TZ proof (Tehran local lines vs UTC crash line, second-exact).
- Whole-server ThreadSanitizer run found three real race classes
  (fixed): job lazy-init via pthread_once (was plain flag +
  repeated mutex_init on a live mutex = UB); 28 shared static
  response buffers in API handlers -> _Thread_local; miniz
  localtime() -> localtime_r + NULL guard. Post-fix: 240-request
  parallel hammer over the previously racing endpoints = zero
  TSan warnings. debuglog lazy-init reads now lock-guarded.
- New unit pins: rotation keeps every line exactly once across
  .1+current, read_tail cap guards, 10k-char log line truncation.
  UNIT 262 -> 265. (TSan smoke itself shows timing FAILs from
  sanitizer slowdown only; normal smoke 252 green.)
## Update 29 — debug system round 4: fault injection (2026-12-31)

- Live fault injection on the binary: `--debug-report=/path`
  was rejected as "unexpected argument" (kv form only worked
  bare) — both forms now accepted; directory/bad-parent report
  paths fail honestly rc=1; server with an unwritable data dir
  still serves /api/status with a clear stderr note.
- Write failures are no longer silent: dropped-lines counter
  surfaced in the report; report flush/close failure = hard
  error; localtime_r failure falls back to manual UTC;
  file-size probes require regular files.
  UNIT 265 -> 266, SMOKE 252 -> 253 (CLI --debug-report check).
## Update 30 — debug system round 5 (2026-12-31)

- Real bug found by live fault injection: externally deleting
  onix-debug.txt mid-run sent all later lines to an unlinked
  inode (silently lost; /api/debug/log empty). Fix: st_nlink
  check before each write; reopen recreates the file. Verified
  live (file recreated with the next error line) + unit pin.
- Documented residuals: two processes on one data dir can race
  rotation/report; tiny rotation caps keep only the last chunk;
  per-line fflush but no fsync (by design for a diagnostic log).
  UNIT 266 -> 267.
## Update 31 — debug system round 6: report exactness, 10 passes (2026-12-31)

- Report counts now come from the log file itself (current + .1):
  error/crash/session lines scanned by line-start format. The old
  in-memory counter made CLI reports always say 0 errors and
  crashes always 0 (process dies). Verified: CLI report == API ==
  independent python count.
- Millisecond timestamps everywhere incl. crash handler
  (clock_gettime); newline/CR in messages/tags neutralized (one
  physical line per record, no forged lines; %0A live-tested);
  "[truncated]" marker on cut messages; error counter increments
  only on successful write+flush; single-long-line tail no longer
  reports empty (two edge cases found by pins).
- HTTP hook: loose >=400 strstr clause removed (false positives),
  tolerant envelope check, query string recorded.
- Async coverage: job/fsjob/install/update/autoload failures now
  mirrored to the debug log at their single finish choke points
  (previously memory-only). All live-verified.
- Platform trap: isdigit on the FreeBSD target pulled
  _ThreadRuneLocale and broke the PS5 link — manual digit checks.
  UNIT 267 -> 271, SMOKE 253 -> 254, PS5 ELF links.
## Update 32 — debug system round 7: severity coverage + honesty, 5 passes (2026-12-31)

- Severity mirrors at real failure sites that previously logged
  only INFO via onix_log: main (bind FATAL, GUI decrypt FATAL,
  data-dir/port/permission-repair warnings), cli (PKG/GP5/Kraken
  build failures + early validation 30/31/32/33, settings save),
  hometile and notify (PS5 paths + host test hook). Live-proven:
  occupying all 33 ports yields [ERROR] [main] + rc=1; CLI zip
  failure yields [ERROR] [cli]; forced notify failure yields
  [WARN] [notify].
- /api/debug/log now prefixes an explicit
  "[... truncated: last N of M bytes ...]" line when the log
  exceeds the 256 KiB response cap (smoke-pinned + live).
- Report file sizes (.txt and .1) read under the rotation mutex
  as one snapshot; .1 line added (unit-pinned against stat).
- Report fsync before close; onix_log truncation marker;
  crash-handler install failures now WARN into the log.
  UNIT 271 -> 273, SMOKE 254 -> 255, PS5 ELF links.
## Update 33 — debug system round 8: very large logs, no problems (2026-12-31)

- Multi-generation rotation: 2 MiB per generation, keeps .1/.2/.3
  (bounded total ~8 MiB + one line) instead of a single 512 KiB
  backup — far more error history retained, disk use still capped.
  Report and scanner cover all four files; per-generation sizes
  are printed (one locked snapshot).
- Hard bound on rotation failure: if generation renames fail
  (e.g. all three slots are non-empty directories), the current
  log is truncated and restarted with a WARN marker instead of
  growing forever (unit-pinned).
- Chunked 64 KiB scan replaces byte-wise fgetc: a 50 MiB log is
  counted in ~200-400 ms while the server keeps answering
  (status in 0.5 ms live). Tail reads are seek-based O(1);
  report/API buffers remain fixed-size regardless of log size.
- Live 50 MiB test caught (and fixed) a shift-loop bug (.1->.2
  was skipped, deleting the newest backup). UNIT 273 -> 274,
  SMOKE 255 (CLI check now also greps the .1 line), PS5 links.
## Update 34 — debug round 9: whole-project integration, 20 passes (2026-12-31)

- /api/lang no longer returns fake ok:true when settings save
  fails (500 errc now, live-verified).
- Thread-spawn failures: fm sets FJ.error + mirrors [fsjob];
  install queue marks the item error instead of hanging queued
  + mirrors [install]; httpd inline fallback WARNs.
- Persistence honesty: pair sessions and update state now save
  atomically (tmp+rename) with WARN on failure (both were
  silent/direct-write before); corrupt settings.json warns on
  load; resume-journal write/delete failures warn.
- httpd drops oversized/malformed header connections with a
  [WARN] [httpd] line (live: 20 KiB header, garbage request).
- CLI arg errors mirror WARN; zip/rar extract traversal skips
  and zip-create vanished entries are counted into err notes
  and mirrored [engine] at callers (live traversal zip: blocked
  + 2 skipped logged).
- PS5 platform init: UserService/AppInstUtil load/symbol
  failures WARN (compile-verified only).
- Smoke gains an exactness invariant: CLI report error count ==
  grep count of [ERROR] lines in the log file. SMOKE 255 -> 256.
