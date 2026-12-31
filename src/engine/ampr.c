/* ampr.c — AMPR format-family validators (first-person reconstruction).
 *
 * Every layout below was pinned by disassembling the reference v18
 * binaries (onix-hub.elf + the two embedded SCE modules mod-a/mod-b,
 * extracted with tools/extract_embedded.py) and cross-confirming each
 * format against BOTH its writer and its reader. Full derivations,
 * reference VAs and confidence notes: docs/AMPR_FORMATS.md.
 *
 * Five magics, all little-endian:
 *   AMPRCMD1  command-log ring buffer      (mod-a  writer 0x3191, checks 0x1f8c)
 *   AMPRPAK4  pack volume header           (mod-a  checks 0x14241)
 *   AMPRDAT3  pack data-file header        (mod-a  checks 0x2a28f)
 *   AMPRZDT1  zstd pack-volume header      (mod-b  checks 0x7b350)  — 'D', not 'S'
 *   AMPRIDX3  path index file              (outer  writer 0xfb860, reader 0x118895;
 *                                           mod-a   writer 0x9835, reader 0x5da7)
 *
 * Honesty note: these are validators for the *pinned* parts of each
 * format. Fields whose semantics are not yet pinned are documented in
 * docs/AMPR_FORMATS.md and deliberately NOT checked here.
 */

#include "engine/engine.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---- shared IEEE CRC-32 (reflected, poly 0xEDB88320, zlib-compatible) ----
 * mod-b's AMPRZDT1 parser rounds through the IEEE table at load-image VA
 * 0xa0904 (signature 00000000 77073096 EE0E612C…); Castagnoli is absent
 * from the whole module. */
static uint32_t ampr_crc32_tab[256];
static int ampr_crc32_ready = 0;

static uint32_t ampr_crc32(const uint8_t *d, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    if (!ampr_crc32_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++)
                v = (v & 1) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
            ampr_crc32_tab[i] = v;
        }
        ampr_crc32_ready = 1;
    }
    for (size_t i = 0; i < n; i++)
        c = ampr_crc32_tab[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

static uint64_t rd_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd_u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

static void set_err(char *err, size_t errcap, const char *msg)
{
    if (err && errcap) { snprintf(err, errcap, "%s", msg); }
}

/* ================= AMPRCMD1 — command-log ring buffer ================= */
/* Header (0x60 bytes), mod-a checks at 0x1f8c:
 *   +0x00 u64 magic "AMPRCMD1"
 *   +0x08 u16 version  == 1
 *   +0x0A u16 hdrsize   == 0x60
 *   +0x0C u32 total     in [0x60, 0x400000]   (4 MiB ring)
 * Records (writer 0x3191), 0x60 bytes each, appended in the ring:
 *   +0x00 u64 magic "AMPRCMD1"
 *   +0x08 u32 0x600001  (version 1 | record size 0x60 << 16)
 *   +0x0C u32 sequence
 *   +0x10 u64 nanosecond timestamp (sec*0x3b9aca00 + nsec)
 *   +0x18 …   command payload (layout not fully pinned — not checked)
 */
int eng_ampr_cmd1_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap)
{
    if (len < 0x60) { set_err(err, errcap, "ampr-cmd1: truncated header"); return 0; }
    if (rd_u64(buf) != UINT64_C(0x31444d4352504d41)) {
        set_err(err, errcap, "ampr-cmd1: bad magic"); return 0;
    }
    if (rd_u16(buf + 8) != 1)      { set_err(err, errcap, "ampr-cmd1: unsupported version"); return 0; }
    if (rd_u16(buf + 0xA) != 0x60) { set_err(err, errcap, "ampr-cmd1: unsupported header size"); return 0; }
    uint32_t total = rd_u32(buf + 0xC);
    if (total < 0x60 || total > 0x400000) {
        set_err(err, errcap, "ampr-cmd1: ring size out of range"); return 0;
    }
    /* First record, if the buffer carries one (a fresh ring holds none). */
    if (len >= 0x60 + 0x60) {
        const uint8_t *rec = buf + 0x60;
        if (rd_u64(rec) != UINT64_C(0x31444d4352504d41) ||
            rd_u32(rec + 8) != 0x600001u) {
            set_err(err, errcap, "ampr-cmd1: bad record header"); return 0;
        }
    }
    return 1;
}

/* ================= AMPRPAK4 — pack volume header ================= */
/* mod-a checks at 0x14241 (all equality, byte-exact):
 *   +0x00 u64 magic "AMPRPAK4"; +0x08 u32 version==4; +0x0C u32 hdrsize==0x80;
 *   +0x10 u32 == 0; +0x14 u32 == 0x01020304; +0x3C u32 == 0x30;
 *   +0x40 u32 == 0xC; +0x44 u32 == 0x20; +0x78 u64 == 0.
 * All other fields are volume parameters (sizes/counts) whose ranges are
 * context-dependent and not pinned — not checked. */
int eng_ampr_pak4_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap)
{
    if (len < 0x80) { set_err(err, errcap, "ampr-pak4: truncated header"); return 0; }
    if (rd_u64(buf) != UINT64_C(0x344b415052504d41)) {
        set_err(err, errcap, "ampr-pak4: bad magic"); return 0;
    }
    if (rd_u32(buf + 0x08) != 4)   { set_err(err, errcap, "ampr-pak4: unsupported version"); return 0; }
    if (rd_u32(buf + 0x0C) != 0x80){ set_err(err, errcap, "ampr-pak4: unsupported header size"); return 0; }
    if (rd_u32(buf + 0x10) != 0)   { set_err(err, errcap, "ampr-pak4: bad field +0x10"); return 0; }
    if (rd_u32(buf + 0x14) != 0x01020304u) { set_err(err, errcap, "ampr-pak4: bad field +0x14"); return 0; }
    if (rd_u32(buf + 0x3C) != 0x30){ set_err(err, errcap, "ampr-pak4: bad field +0x3c"); return 0; }
    if (rd_u32(buf + 0x40) != 0xC) { set_err(err, errcap, "ampr-pak4: bad field +0x40"); return 0; }
    if (rd_u32(buf + 0x44) != 0x20){ set_err(err, errcap, "ampr-pak4: bad field +0x44"); return 0; }
    if (rd_u64(buf + 0x78) != 0)   { set_err(err, errcap, "ampr-pak4: bad field +0x78"); return 0; }
    return 1;
}

/* ================= AMPRDAT3 — pack data-file header ================= */
/* mod-a checks at 0x2a28f:
 *   +0x00 u64 magic "AMPRDAT3"; +0x08 u32 version==3; +0x0C u32 hdrsize==0x40;
 *   +0x3C u32 == 0; +0x14 u32 codec in [0,3] (and == index record's codec
 *   — the cross-check needs the index and is documented, not checked here);
 *   +0x10 u16 index slot (must match the caller's slot — context-dependent);
 *   +0x18..+0x27 16-byte volume identity (== index record identity — ditto).
 */
int eng_ampr_dat3_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap)
{
    if (len < 0x40) { set_err(err, errcap, "ampr-dat3: truncated header"); return 0; }
    if (rd_u64(buf) != UINT64_C(0x3354414452504d41)) {
        set_err(err, errcap, "ampr-dat3: bad magic"); return 0;
    }
    if (rd_u32(buf + 0x08) != 3)   { set_err(err, errcap, "ampr-dat3: unsupported version"); return 0; }
    if (rd_u32(buf + 0x0C) != 0x40){ set_err(err, errcap, "ampr-dat3: unsupported header size"); return 0; }
    if (rd_u32(buf + 0x3C) != 0)   { set_err(err, errcap, "ampr-dat3: bad field +0x3c"); return 0; }
    if (rd_u32(buf + 0x14) > 3)    { set_err(err, errcap, "ampr-dat3: bad codec"); return 0; }
    return 1;
}

/* ================= AMPRZDT1 — zstd pack-volume header ================= */
/* mod-b parser at 0x7b350. NOTE the magic is AMPRZDT1 ('D' = 0x44) — this
 * was first misread as "AMPRZST1"; the movabs at 0x7b350 is
 * $0x3154445a52504d41 and "AMPRZST1" appears nowhere in the module.
 *
 *   +0x00 u64 magic "AMPRZDT1"
 *   +0x08 u32 version == 1; +0x0C u32 hdrsize == 0x40
 *   +0x10 u32 A  <  +0x14 u32 B;  B in [1, 0x1000]
 *   +0x28 u64 volume size in [1, 0xFFFEFFC0]
 *   +0x30 u64 == 0 and +0x38 u32 == 0 (reserved — the u32 at +0x3C is the CRC)
 *   +0x3C u32 CRC
 *
 * CRC convention (derived from the CLMUL chain at 0x7b384-0x7b497; see
 * docs/AMPR_FORMATS.md §5.1 and §8): the chain folds the FULL header
 * prefix [0x00..0x3C) — the tail register (vmovq 0x30 + vpinsrd $2,0x38
 * + vpslldq $4) carries all of hdr[0x30..0x3C) in its high lanes; the
 * vpslldq drops only the low zero-fill — then the slot's four bytes are
 * zero-substituted, i.e. exactly the hole-at-slot convention of the
 * other AMPR headers:
 *     stored == crc32_hole(hdr, 0x40, 0x3C)
 *            == crc32_ieee(hdr[0..0x3C) ++ 4 zero bytes)
 * Correction 2026-12-31 (lane #17): an earlier revision misread the
 * vpslldq as excluding hdr[0x30..0x34) and used a skip-coverage chain;
 * the two conventions produce different CRCs, so that check was wrong
 * (self-consistent with its fixtures, which hid it). Still no real
 * volume fixture exists in-repo; the convention now derives from the
 * same primitive as the four cross-verified consumption sites (§8). */
int eng_ampr_zdt1_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap)
{
    if (len < 0x40) { set_err(err, errcap, "ampr-zdt1: truncated header"); return 0; }
    if (rd_u64(buf) != UINT64_C(0x3154445a52504d41)) {
        set_err(err, errcap, "ampr-zdt1: bad magic"); return 0;
    }
    if (rd_u32(buf + 0x08) != 1)   { set_err(err, errcap, "ampr-zdt1: unsupported version"); return 0; }
    if (rd_u32(buf + 0x0C) != 0x40){ set_err(err, errcap, "ampr-zdt1: unsupported header size"); return 0; }
    if (rd_u64(buf + 0x30) != 0 || rd_u32(buf + 0x38) != 0) {
        set_err(err, errcap, "ampr-zdt1: reserved fields not zero"); return 0;
    }
    uint32_t a = rd_u32(buf + 0x10), b = rd_u32(buf + 0x14);
    if (b < 1 || b > 0x1000u) { set_err(err, errcap, "ampr-zdt1: field B out of range"); return 0; }
    if (a >= b)               { set_err(err, errcap, "ampr-zdt1: field A must be < B"); return 0; }
    uint64_t vol = rd_u64(buf + 0x28);
    if (vol < 1 || vol > UINT64_C(0xFFFEFFC0)) {
        set_err(err, errcap, "ampr-zdt1: volume size out of range"); return 0;
    }
    /* stored == crc32_hole(hdr, 0x40, 0x3C): IEEE CRC over hdr[0..0x3C)
     * with the slot's 4 bytes zero-substituted — the unified convention
     * (docs/AMPR_FORMATS.md §8). zlib-style final complement. */
    if (!ampr_crc32_ready) (void)ampr_crc32(buf, 0); /* build the table */
    {
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < 0x3C; i++)
            c = ampr_crc32_tab[(c ^ buf[i]) & 0xFF] ^ (c >> 8);
        for (int k = 0; k < 4; k++)   /* the slot, zero-substituted */
            c = ampr_crc32_tab[c & 0xFF] ^ (c >> 8);
        if (~c != rd_u32(buf + 0x3C)) {
            set_err(err, errcap, "ampr-zdt1: volume header CRC mismatch");
            return 0;
        }
    }
    return 1;
}

/* ================= path hash (both index dialects) ================= */
/* Case-folded FNV-1a 64. Seed 0x14650FB0739D0383, prime 0x100000001B3
 * (outer engine: 0xfcb65/0xfcb77, mod-a: 0x993d/0x9954). ASCII
 * lower-case folding in both. mod-a additionally folds '\\' (0x5C) to
 * '/' (0x2F) (mod-a 0x995e: cmp $0x5c; cmove 0x2f) — the outer engine
 * does not. The hash==0 → 1 adjustment happens at slot-index time
 * (outer 0xfcbbe), not inside the hash. */
uint64_t eng_ampr_path_hash(const char *path, int fold_backslash)
{
    uint64_t h = UINT64_C(0x14650FB0739D0383);
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        unsigned c = *p;
        if (fold_backslash && c == 0x5C) c = 0x2F;
        if (c >= 'A' && c <= 'Z') c += 0x20;
        h = (h ^ c) * UINT64_C(0x100000001B3);
    }
    return h;
}

/* ================= AMPRIDX3 — the path index file ================= */
/* Container (identical in both dialects; three writers/readers agree):
 *
 *   header, 0x30 bytes:
 *     +0x00 u64 magic "AMPRIDX3"
 *     +0x08 u32 version == 3
 *     +0x0C u32 recordSize == 0x18
 *     +0x10 u64 entries
 *     +0x18 u64 pathBytes
 *     +0x20 u64 fileSize
 *     +0x28 u32 hashEntSize == 0x10
 *     +0x2C u32 hashSlots
 *   entries × 0x18-byte records:
 *     +0x00 u32 pathOff (byte offset into the paths blob)
 *     +0x04 u32 pathLen (strlen, NUL not counted)
 *     +0x08 u64 field A  (from the in-memory entry +0x00)
 *     +0x10 u64 field B  (from the in-memory entry +0x08)
 *   paths blob, pathBytes bytes total: each record's path, NUL-terminated,
 *     pathOff accumulating strlen+1 per record (writer 0xfbb97).
 *   zero padding to a 16-byte boundary (writer: fileSize = align16(
 *     0x30 + entries*0x18 + pathBytes); the readers accept fileSize >=
 *     that value, 16-aligned).
 *   hash tail: hashSlots × 0x10-byte slots { u64 hash; u32 entryIdxPlus1;
 *     u32 flags } — empty slots all zero, entryIdxPlus1 == 0 marks empty.
 *     The tail sits AFTER the fileSize offset; total file length must be
 *     >= fileSize + hashSlots*0x10 (outer reader 0x11893e).
 *
 * Dialects (see docs/AMPR_FORMATS.md §6):
 *   outer engine (ampr_emu.index reader 0x118895): hashSlots =
 *     next_pow2(2*entries) (min 2), LINEAR probing, requires
 *     entries <= hashSlots, flags bit0 = duplicate hash seen.
 *   mod-a (reader 0x5da7): requires entries > hashSlots (compact table,
 *     chaining) and folds '\\' to '/' in the path hash.
 *
 * The checks below mirror the OUTER reader exactly (its four diagnostics
 * are byte-exact), plus our own record/path bounds checks which are a
 * reconstruction (marked as such). */
int eng_ampr_idx3_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap)
{
    if (len < 0x30) { set_err(err, errcap, "ampr-idx3: truncated header"); return 0; }
    if (rd_u64(buf) != UINT64_C(0x3358444952504d41)) {
        set_err(err, errcap, "ampr_emu.index: not a path index (bad magic)"); return 0;
    }
    if (rd_u32(buf + 0x08) != 3 || rd_u32(buf + 0x0C) != 0x18 ||
        rd_u32(buf + 0x28) != 0x10) {
        set_err(err, errcap, "ampr_emu.index: unsupported version/record size"); return 0;
    }
    uint64_t entries    = rd_u64(buf + 0x10);
    uint64_t pathBytes  = rd_u64(buf + 0x18);
    uint64_t fileSize   = rd_u64(buf + 0x20);
    uint32_t hashSlots  = rd_u32(buf + 0x2C);

    if (entries < 1 || entries > 2000000u ||
        pathBytes < 1 || pathBytes > UINT64_C(0x10000000)) {
        set_err(err, errcap, "ampr_emu.index: bad record count"); return 0;
    }
    uint32_t pow2 = hashSlots & (hashSlots - 1);
    uint64_t need = 0x30 + entries * 0x18 + pathBytes;
    if (hashSlots < 2 || pow2 != 0 || entries > hashSlots ||
        (fileSize & 0xF) != 0 || fileSize < need ||
        fileSize + (uint64_t)hashSlots * 0x10 > len) {
        set_err(err, errcap, "ampr_emu.index: damaged (slot table)"); return 0;
    }
    /* Record/path bounds — OUR reconstruction (the reference validates
     * these against its in-memory structures; the on-disk rules shown
     * here follow from the writer and are consistent with it). */
    const uint8_t *recs = buf + 0x30;
    const uint8_t *paths = buf + 0x30 + entries * 0x18;
    for (uint64_t i = 0; i < entries; i++) {
        const uint8_t *r = recs + i * 0x18;
        uint32_t off = rd_u32(r), plen = rd_u32(r + 4);
        if ((uint64_t)off + plen + 1 > pathBytes ||
            paths[off + plen] != 0) {
            if (err && errcap)
                snprintf(err, errcap,
                         "ampr-idx3: damaged record %llu (pathOff/pathLen)",
                         (unsigned long long)i);
            return 0;
        }
    }
    return 1;
}
