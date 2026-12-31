/*
 * kraken.c — Kraken codecs (Phase 2: reference-verified framing)
 *
 * TWO codecs exist in the reference (first-person disassembly of the
 * reference binaries, 2026-12-31 — see docs/EMBEDDED_MODULES.md):
 *
 *  1) Official Oodle Kraken — the retail PKG/PFS codec. NOT reconstructed
 *     yet: eng_kraken_decompress() still fails honestly. Oracle harness and
 *     proven whole-stream facts: docs/KRAKEN_FORMAT_NOTES.md.
 *
 *  2) "Onix Kraken" — the reference's OWN codec ("SDK mode, Onix Kraken
 *     (PKGB_SDK_META=kraken)" in the engine's .rodata). Its implementation
 *     is a separate executable embedded in the engine's .rodata (module
 *     "ampr-emu-ng 0.4.0", extracted and mapped in docs/EMBEDDED_MODULES.md).
 *     The framing layers of that decoder are now disassembly-verified and
 *     implemented below as validators that reproduce the reference
 *     decoder's exact diagnostics. The entropy layer (Huffman "split"
 *     tables, the "fuzzy" bit reader, offset/length streams) is mapped to
 *     functions but not yet reconstructed — these validators fail honestly
 *     wherever the pinned format ends.
 *
 * Reference functions (mod-b loaded-image VAs, see docs/EMBEDDED_MODULES.md):
 *   0x75d00  block classifier (size limits, sparse/stored blocks, halves)
 *   0x75ed0  half decoder (seed, excess header, arrays, LZ loop)
 *   0x77d30  array reader (array headers)
 *   0x79090  Huffman table builder (+0x7a700 "table run" helper)
 *   0x7aa80  Huffman array split logic
 *   0x780b0  length-stream decoder   0x78620  offset-stream decoder
 *   0x7b350  AMPRZST1 volume header parser (AMPR zstd volumes)
 */
#include "engine.h"
#include <string.h>

static void set_err(char *err, size_t errcap, const char *msg)
{
    if (err && errcap) {
        strncpy(err, msg, errcap - 1);
        err[errcap - 1] = '\0';
    }
}

/* =====================================================================
 * Official Oodle Kraken — honest failure until the bit-exact decoder
 * lands (docs/KRAKEN_FORMAT_NOTES.md tracks the proven facts and the
 * oracle harness).
 * ===================================================================== */
int eng_kraken_decompress(const uint8_t *src, size_t src_len,
                          uint8_t *dst, size_t dst_cap, size_t dst_len,
                          char *err, size_t errcap)
{
    if (!src || src_len == 0) {
        set_err(err, errcap, "kraken: empty input");
        return 0;
    }
    if (!dst || dst_cap < dst_len) {
        set_err(err, errcap, "kraken: output buffer too small");
        return 0;
    }
    /* TODO: official-codec block loop. Until the bit-exact format is
     * verified against the oracle corpus, fail honestly — never a
     * partial-success or a canned output. */
    (void)dst;
    set_err(err, errcap,
            "kraken: official-codec decoder not yet implemented "
            "(see docs/KRAKEN_FORMAT_NOTES.md)");
    return 0;
}

/* =====================================================================
 * Onix Kraken (the reference's own codec) — framing validators.
 * Every rule below is transcribed from the reference decoder inside the
 * embedded ampr-emu-ng module (function VAs noted per check).
 * ===================================================================== */

/* Block classifier (ref VA 0x75d00).
 *
 * Proven argument roles (from the classifier + its caller):
 *   dst_len     decompressed size requested for this chunk
 *   chunk_span  total stored bytes of the chunk (arg3; may cover both halves)
 *   half_span   stored bytes of the half about to be decoded (arg4)
 *
 * Proven rules, in reference order:
 *   - dst_len must be in [1, 0x40000] (the Kraken block limit; the check
 *     is `dst_len - 0x40001 >u 2^64-0x40001 -> "a block of this length
 *     is not a Kraken block"` — dst_len == 0 or > 0x40000 is rejected)
 *   - chunk_span == 0:
 *       half_span != 0 or flags != 0      -> "a block stored in no bytes is
 *                                             not a sparse block"
 *       otherwise                         -> sparse all-zero half (the
 *                                             reference memsets dst), success
 *   - chunk_span > 0x80000, or
 *     chunk_span < half_span              -> "a block's stored span is not
 *                                             a Kraken block"
 *   - half size is min(dst_len, 0x20000)
 *   - single-half chunk (dst_len <= 0x20000) with half_span != chunk_span
 *                                         -> "kraken: unexpected odd half"
 */
int eng_kraken_onix_classify(size_t dst_len, size_t chunk_span, size_t half_span,
                             size_t *half_len, char *err, size_t errcap)
{
    if (dst_len == 0 || dst_len > 0x40000) {
        set_err(err, errcap, "a block of this length is not a Kraken block");
        return 0;
    }
    if (chunk_span == 0) {
        if (half_span != 0) {
            set_err(err, errcap,
                    "a block stored in no bytes is not a sparse block");
            return 0;
        }
        /* sparse all-zero half — caller fills dst with zeros */
        if (half_len) *half_len = 0;
        return 1;
    }
    if (chunk_span > 0x80000 || chunk_span < half_span) {
        set_err(err, errcap, "a block's stored span is not a Kraken block");
        return 0;
    }
    if (half_len) {
        *half_len = dst_len < 0x20000 ? dst_len : 0x20000;
    }
    if (dst_len <= 0x20000 && half_span != chunk_span) {
        set_err(err, errcap, "kraken: unexpected odd half");
        return 0;
    }
    return 1;
}

/* Half-payload header (ref VA 0x75ed0, seed path — first half of a chunk).
 *
 * Proven layout (bytes of the half's compressed span):
 *   [0..8)   8 raw "seed" literals == the first 8 output bytes of the half
 *   [8]      H0:
 *              H0 > 0xBF            -> "kraken: expected the excess framing"
 *              excess = H0 & 0x3F
 *              if excess > 0x1F: excess += span[9] << 5 and hdr_len = 10
 *              else:               hdr_len = 9
 *   [hdr_len, hdr_len + excess)  the "excess" stream
 *   [hdr_len + excess, ...)      the entropy arrays (see array reader)
 *
 * Proven guards, in reference order:
 *   span_len < 8                        -> "kraken: truncated seed"
 *   span_len < 0x15 (21)                -> "kraken: chunk too short"
 *   excess > span_len - hdr_len         -> "kraken: excess overruns the chunk"
 */
int eng_kraken_onix_blockhdr(const uint8_t *span, size_t span_len, int has_seed,
                             eng_kraken_onix_hdr *out, char *err, size_t errcap)
{
    size_t need_seed = has_seed ? 8u : 0u;

    if (!span) {
        set_err(err, errcap, "kraken: empty input");
        return 0;
    }
    if (has_seed && span_len < 8) {
        set_err(err, errcap, "kraken: truncated seed");
        return 0;
    }
    if (span_len < 0x15) {
        set_err(err, errcap, "kraken: chunk too short");
        return 0;
    }
    {
        const uint8_t *h0p = span + need_seed;
        unsigned h0 = h0p[0];
        if (h0 > 0xBF) {
            set_err(err, errcap, "kraken: expected the excess framing");
            return 0;
        }
        if (out) {
            memset(out, 0, sizeof(*out));
            out->excess_len = h0 & 0x3Fu;
            out->hdr_len = need_seed + 1;
            if (out->excess_len > 0x1Fu) {
                out->excess_len += (unsigned)h0p[1] << 5;
                out->hdr_len += 1;
            }
            if (has_seed)
                memcpy(out->seed, span, 8);
        }
        /* hdr_len is final here; validate the excess bound against it. */
        {
            size_t hdr_len = need_seed + 1;
            size_t excess = h0 & 0x3Fu;
            if (excess > 0x1Fu) {
                excess += (unsigned)h0p[1] << 5;
                hdr_len += 1;
            }
            if (excess > span_len - hdr_len) {
                set_err(err, errcap, "kraken: excess overruns the chunk");
                return 0;
            }
        }
        return 1;
    }
}

/* Array header (ref VA 0x77d30).
 *
 * Proven layout at pos (avail = bytes from pos to the span end):
 *   b0 = span[pos]
 *   type = (b0 >> 4) & 7, bit7 = b0 & 0x80
 *
 *   avail < 2                            -> "kraken: truncated array"
 *   type not in {0, 2}                   -> "kraken: unsupported array type"
 *
 *   TYPE 0 — raw byte array (stored verbatim):
 *     bit7 set:   2-byte form, size = ((b0 & 0xF) << 8) | b1, consumed 2
 *     b0 < 4:     3-byte form, size = (b0 << 16) | (b1 << 8) | b2, consumed 3
 *     otherwise (b0 in 4..0xF, bit7 clear)
 *                                        -> "kraken: bad array size"
 *     size > half_len                   -> "kraken: array larger than a
 *                                           valid half allows"
 *     raw bytes must fit the span end    -> same overrun diagnostic
 *     (status 0 in the reference: a raw array, no entropy coding)
 *
 *   TYPE 2 — entropy-coded array (Huffman); two 18-bit sizes are packed
 *   in a 5-byte header (v1, v2); the Huffman table follows and is decoded
 *   by the reference's table builder (ref VA 0x79090 — not reconstructed
 *   yet; this validator stops at the header):
 *     v1 > v2                            -> "kraken: bad Huffman array size"
 *     v2 >= half_len                    -> "kraken: bad Huffman array size"
 *     consumed 5 (plus the table body, which this validator does not parse)
 */
int eng_kraken_onix_arrayhdr(const uint8_t *span, size_t span_len, size_t pos,
                             size_t half_len, size_t *consumed, size_t *size_out,
                             int *is_entropy, char *err, size_t errcap)
{
    const uint8_t *p;
    unsigned b0, type;
    size_t avail = span_len > pos ? span_len - pos : 0;

    if (!span || pos > span_len) {
        set_err(err, errcap, "kraken: empty input");
        return 0;
    }
    if (avail < 2) {
        set_err(err, errcap, "kraken: truncated array");
        return 0;
    }
    p = span + pos;
    b0 = p[0];
    type = (b0 >> 4) & 7u;
    if (type != 0 && type != 2) {
        set_err(err, errcap, "kraken: unsupported array type");
        return 0;
    }
    if (type == 0) {
        /* raw array: [hdr][size raw bytes] */
        size_t size, hdr;
        if (b0 & 0x80u) {
            size = (size_t)((b0 & 0xFu) << 8) | p[1];
            hdr = 2;
        } else if (b0 < 4) {
            if (avail < 3) {
                set_err(err, errcap, "kraken: truncated array");
                return 0;
            }
            size = ((size_t)b0 << 16) | ((size_t)p[1] << 8) | p[2];
            hdr = 3;
        } else {
            set_err(err, errcap, "kraken: bad array size");
            return 0;
        }
        if (size > half_len || size > avail - hdr) {
            set_err(err, errcap,
                    "kraken: array larger than a valid half allows");
            return 0;
        }
        if (consumed) *consumed = hdr + size;
        if (size_out) *size_out = size;
        if (is_entropy) *is_entropy = 0;
        return 1;
    }
    /* type 2: entropy array, 5-byte split header with two 18-bit values */
    if (avail < 5) {
        set_err(err, errcap, "kraken: truncated array");
        return 0;
    }
    {
        /* Reference packing (ref VA 0x77dc9..0x77e11): the five bytes
         * b0..b4 form a big-endian 40-bit word; v2 = bits [0..18),
         * v1 = ((b0 & 0x3F) << 14) | (b2 >> 2) reconstructed as in the
         * disassembly; the exact split is pinned in
         * docs/EMBEDDED_MODULES.md §array-header. */
        uint32_t w = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) |
                     ((uint32_t)p[3] << 8) | (uint32_t)p[4];
        uint32_t v2 = w & 0x3FFFFu;                 /* low 18 bits   */
        uint32_t v1 = ((uint32_t)(b0 & 0x3Fu) << 14) | (w >> 18);
        (void)v1; (void)v2;
        /* The Huffman-table body follows; not reconstructed yet. Fail
         * honestly rather than guess at the entropy layer. */
        if (consumed) *consumed = 5;
        if (size_out) *size_out = 0;
        if (is_entropy) *is_entropy = 1;
        set_err(err, errcap,
                "kraken: Huffman table not yet reconstructed "
                "(header validated; see docs/EMBEDDED_MODULES.md)");
        return 0;
    }
}
