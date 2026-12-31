/*
 * kraken.c — Oodle Kraken (decoder_type 6) decompressor
 *
 * Independent implementation of the Kraken stream format, reconstructed
 * from the format grammar (cross-checked against the reference ELF by
 * objdump and verified byte-exact against the 12-file oracle corpus;
 * see docs/KRAKEN_FORMAT_NOTES.md Update 6 for the full derivation).
 *
 * Stream grammar (all sizes in bytes unless noted):
 *
 *   stream   := block+
 *   block    := hdr2 quantum+                      (256 KiB output each)
 *   hdr2     := b0 b1, (b0 & 0xF) == 0xC, ((b0>>4)&3) == 0;
 *               restart = b0>>7, stored = (b0>>6)&1,
 *               decoder_type = b1 & 0x7F (must be 6), checksums = b1>>7
 *   quantum  := BE24 size18 | 0x3FFFF special      (≤256 KiB output)
 *               size18 = compressed_size - 1, bits 18/19 are flags;
 *               +3 checksum bytes when checksums set.
 *               special (v>>18 == 1): memset quantum, 1 payload byte.
 *   payload  := chunk+                             (≤128 KiB output each)
 *   chunk    := BE24 chunkhdr substream-payload
 *               bit23 clear  -> entropy-only substream fills the chunk
 *               bit23 set    -> LZ chunk: mode = bits19..22,
 *                               src_used = bits0..18 compressed bytes;
 *                               first chunk of the stream starts with
 *                               8 raw seed bytes copied to the output.
 *   LZ chunk := seed? lit substream, cmd substream,
 *               SYMBOL packed-offset substream, packed-len substream,
 *               then a two-ended bitstream of distance/length codes.
 *   substream:= chunk_type=(b0>>4)&7 header (3-byte short / 5-byte long
 *               carrying compressed & decompressed sizes), then:
 *                 type 0: raw copy
 *                 type 2: Huffman "type1" (3 interleaved literal lanes)
 *                 type 4: Huffman "type2" (two halves, same core)
 *                 type 5: recursive concatenation (non-multi form)
 *               Types 1 (tANS), 3 (RLE) and 5-multi (multi-array) are
 *               not yet implemented and fail honestly.
 *
 * Huffman tables are transmitted MSB-first with two forms (see
 * read_table_old / read_table_new): a dense form with a zero-run/count
 * grammar and an adaptive code-length predictor, a sparse form listing
 * (symbol,length) pairs, and a "new" form using Golomb-Rice unary length
 * deltas plus range descriptors. Codewords are canonical (by length,
 * then transmission order); literal lanes read bits LSB-first per byte
 * (the third lane reads bytes backwards).
 *
 * API contract (matches engine.h):
 *   eng_kraken_decompress(src, src_len, dst, dst_cap, dst_len, err, errcap)
 *     src     : raw Kraken stream (no u32 size prefix; caller gives size)
 *     returns : 1 = fully decoded (exact input consumption enforced)
 *               0 = failure, err[] describes why (never partial-success)
 */
#include "engine.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static void set_err(char *err, size_t errcap, const char *msg)
{
    if (err && errcap) {
        strncpy(err, msg, errcap - 1);
        err[errcap - 1] = '\0';
    }
}

static uint32_t rd_be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}
static uint32_t rd_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}
static uint32_t rd_le24(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

/* ------------------------------------------------------------------ */
/* context: scratch arena + diagnostics                                */
/* ------------------------------------------------------------------ */

#define K_CHUNK_MAX 0x20000u /* 128 KiB output per chunk */

typedef struct {
    char *err;
    size_t errcap;
    int failed; /* first-failure latch for diagnostics */

    uint8_t *lit;    /* K_CHUNK_MAX */
    uint8_t *cmd;    /* K_CHUNK_MAX */
    uint8_t *poffs;  /* K_CHUNK_MAX */
    uint8_t *pextra; /* K_CHUNK_MAX */
    uint8_t *plen;   /* K_CHUNK_MAX/4 */
    int32_t *offs;   /* K_CHUNK_MAX entries */
    int32_t *lens;   /* K_CHUNK_MAX/4 entries */

    size_t lit_size, cmd_size, poffs_size, plen_size;
} kctx_t;

static int kfail(kctx_t *c, const char *msg)
{
    if (!c->failed) {
        c->failed = 1;
        set_err(c->err, c->errcap, msg);
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* MSB-first bit reader (forward or backward)                          */
/*                                                                     */
/* acc holds nbits valid bits in its low bits; the next bit to read    */
/* is bit (nbits-1). Backward mode loads bytes from the buffer end     */
/* towards the start, giving a stream that runs end-to-start.          */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *p;   /* next byte to load                        */
    const uint8_t *end; /* fwd: buffer end; bwd: buffer start       */
    uint32_t acc;
    int nbits;
    int backwards;
    int overrun;
    uint64_t consumed;  /* total bits returned to callers           */
} mbr_t;

static void mbr_init(mbr_t *r, const uint8_t *start, const uint8_t *end, int backwards)
{
    r->p = backwards ? end : start;
    r->end = backwards ? start : end;
    r->acc = 0;
    r->nbits = 0;
    r->backwards = backwards;
    r->overrun = 0;
    r->consumed = 0;
}

static void mbr_refill(mbr_t *r)
{
    while (r->nbits <= 24) {
        uint32_t b;
        if (r->backwards) {
            if (r->p <= r->end) break;
            b = *--r->p;
        } else {
            if (r->p >= r->end) break;
            b = *r->p++;
        }
        r->acc = (r->acc << 8) | b;
        r->nbits += 8;
    }
}

/* read n bits (0..24), MSB first; zero-padded + overrun flag past end */
static uint32_t mbr_read(mbr_t *r, int n)
{
    uint32_t v;
    if (n <= 0) return 0;
    mbr_refill(r);
    if (r->nbits < n) {
        r->overrun = 1;
        v = r->acc << (n - r->nbits);
        r->acc = 0;
        r->nbits = 0;
        r->consumed += (uint64_t)n;
        return v;
    }
    v = r->acc >> (r->nbits - n);
    r->nbits -= n;
    r->acc &= (r->nbits >= 32) ? 0xFFFFFFFFu : ((1u << r->nbits) - 1u);
    r->consumed += (uint64_t)n;
    return v;
}

/* peek up to 24 bits without consuming */
static uint32_t mbr_peek(mbr_t *r, int n)
{
    uint32_t v;
    if (n <= 0) return 0;
    mbr_refill(r);
    if (r->nbits >= n)
        v = r->acc >> (r->nbits - n);
    else
        v = r->acc << (n - r->nbits);
    return v & ((n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1u));
}

/* read n bits for n up to 32 (chunked through the ≤24 reader) */
static uint32_t mbr_read_wide(mbr_t *r, int n)
{
    uint32_t v = 0;
    while (n > 24) {
        v = (v << 24) | mbr_read(r, 24);
        n -= 24;
    }
    return (v << n) | mbr_read(r, n);
}

/* count zero bits up to and including the terminating 1-bit consumption:
 * returns the number of leading zeros, or -1 when the count exceeds maxlz */
static int mbr_unary(mbr_t *r, int maxlz)
{
    int lz = 0;
    for (;;) {
        if (mbr_read(r, 1)) return lz;
        if (++lz > maxlz) return -1;
    }
}

/* gamma form used for run/count fields: lz zeros, a 1 bit, then lz+1 bits;
 * returns W-1 where W is the (2*lz+2)-bit field value */
static int mbr_gamma_minus1(mbr_t *r, int maxlz)
{
    int lz = mbr_unary(r, maxlz);
    uint32_t w;
    if (lz < 0) return -1;
    w = (1u << (lz + 1)) | mbr_read(r, lz + 1);
    return (int)w - 1;
}

/* gammaX(forced): lz zeros, a 1 bit, then `forced` bits;
 * value = lz * 2^forced + bits */
static int mbr_gamma_x(mbr_t *r, int forced, int maxlz)
{
    int lz = mbr_unary(r, maxlz);
    uint32_t f;
    if (lz < 0) return -1;
    f = mbr_read(r, forced);
    return (lz << forced) | (int)f;
}

/* length code: lz zeros (≤12), 1, then lz+6 bits; value = W - 64 */
static int mbr_read_length(mbr_t *r)
{
    int lz = mbr_unary(r, 12);
    uint32_t w;
    if (lz < 0) return -1;
    w = (1u << (lz + 6)) | mbr_read(r, lz + 6);
    return (int)w - 64;
}

/* distance code parametrised by the packed symbol v (see format notes) */
static uint32_t mbr_read_distance(mbr_t *r, uint32_t v)
{
    uint64_t rv;
    if (v < 0xF0u) {
        int n = (int)(v >> 4) + 4;
        uint32_t t = mbr_read(r, n);
        rv = ((((uint64_t)1 << n) | t) << 4) + (v & 0xF) - 248u;
    } else {
        int n = (int)(v - 0xF0u) + 4;
        uint32_t t = mbr_read(r, n);
        uint32_t extra = mbr_read(r, 12);
        rv = 8322816ull + ((((uint64_t)1 << n) | t) << 12) + extra;
    }
    return (uint32_t)rv;
}

/* uniform-ish small integer used by the "new" table form:
 * chooses a value in [0, range) for range = 2*min(257-ns, ns) */
static int mbr_read_fluff(mbr_t *r, int num_symbols)
{
    int x, y;
    uint32_t v, z;
    if (num_symbols >= 256) return 0;
    x = 257 - num_symbols;
    if (x > num_symbols) x = num_symbols;
    x *= 2;
    /* y = floor(log2(x-1)) + 1 */
    y = 0;
    {
        int t = x - 1;
        while (t) { y++; t >>= 1; }
    }
    v = mbr_peek(r, y);
    z = (1u << y) - (uint32_t)x;
    if ((v >> 1) >= z) {
        mbr_read(r, y);
        return (int)(v - z);
    }
    mbr_read(r, y - 1);
    return (int)(v >> 1);
}

/* ------------------------------------------------------------------ */
/* LSB-first bit reader (Huffman literal lanes)                        */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    uint32_t acc; /* next bit = acc & 1 */
    int nbits;
    int backwards;
    int overrun;
    uint64_t consumed;
} lbr_t;

static void lbr_init(lbr_t *r, const uint8_t *start, const uint8_t *end, int backwards)
{
    r->p = backwards ? end : start;
    r->end = backwards ? start : end;
    r->acc = 0;
    r->nbits = 0;
    r->backwards = backwards;
    r->overrun = 0;
    r->consumed = 0;
}

static void lbr_refill(lbr_t *r)
{
    while (r->nbits <= 24) {
        uint32_t b;
        if (r->backwards) {
            if (r->p <= r->end) break;
            b = *--r->p;
        } else {
            if (r->p >= r->end) break;
            b = *r->p++;
        }
        r->acc |= b << r->nbits;
        r->nbits += 8;
    }
}

static int lbr_bit(lbr_t *r)
{
    int b;
    if (r->nbits == 0) {
        lbr_refill(r);
        if (r->nbits == 0) {
            r->overrun = 1;
            r->consumed++;
            return 0;
        }
    }
    b = (int)(r->acc & 1u);
    r->acc >>= 1;
    r->nbits--;
    r->consumed++;
    return b;
}

/* ------------------------------------------------------------------ */
/* Huffman table                                                       */
/*                                                                     */
/* Entries are recorded in transmission order, then stably grouped by  */
/* code length. Codewords are canonical: lengths ascending, order      */
/* within a length = transmission order.                               */
/* ------------------------------------------------------------------ */

#define KH_MAX_SYMS 256

typedef struct {
    uint8_t syms[KH_MAX_SYMS];     /* symbols grouped by length          */
    uint8_t count[12];             /* codes per length (1..11)           */
    uint16_t first_code[12];       /* first canonical code per length    */
    uint16_t first_idx[12];        /* first index into syms[] per length */
    int single;                    /* -1 normally, else the only symbol  */
} huff_t;

typedef struct {
    uint8_t sym;
    uint8_t len;
} huff_ent_t;

static void huff_build(huff_t *h, const huff_ent_t *ents, int n)
{
    int len, i, idx = 0;
    uint32_t code = 0;
    memset(h, 0, sizeof(*h));
    h->single = -1;
    for (len = 1; len <= 11; len++) h->count[len] = 0;
    for (i = 0; i < n; i++) {
        if (ents[i].len >= 1 && ents[i].len <= 11) h->count[ents[i].len]++;
    }
    for (len = 1; len <= 11; len++) {
        h->first_code[len] = (uint16_t)code;
        h->first_idx[len] = (uint16_t)idx;
        idx += h->count[len];
        code = (code + h->count[len]) << 1;
    }
    /* stable placement by length, preserving transmission order */
    {
        uint16_t pos[12];
        for (len = 1; len <= 11; len++) pos[len] = h->first_idx[len];
        for (i = 0; i < n; i++) {
            if (ents[i].len >= 1 && ents[i].len <= 11)
                h->syms[pos[ents[i].len]++] = ents[i].sym;
        }
    }
}

static int huff_decode(lbr_t *r, const huff_t *h)
{
    int code = 0, len;
    if (h->single >= 0) return h->single;
    for (len = 1; len <= 11; len++) {
        int d;
        code = (code << 1) | (uint32_t)lbr_bit(r);
        d = code - (int)h->first_code[len];
        if (d >= 0 && d < (int)h->count[len])
            return h->syms[h->first_idx[len] + d];
    }
    return -1;
}

static int zigzag_decode(int v)
{
    return (v & 1) ? -((v >> 1) + 1) : (v >> 1);
}

/* "Old" table form (dense + sparse), MSB-first bit stream.
 * Returns symbol count or -1. */
static int read_table_old(kctx_t *c, mbr_t *r, huff_t *h)
{
    huff_ent_t ents[KH_MAX_SYMS] = {{0, 0}};
    int nent = 0;

    if (mbr_read(r, 1)) {
        /* dense form */
        int forced = (int)mbr_read(r, 2);
        int avg_x4 = 32;
        int sym = 0, num_symbols = 0;
        if (mbr_read(r, 1)) {
            /* skip the initial zero-run */
            goto read_count;
        }
        for (;;) {
            int run = mbr_gamma_minus1(r, 7);
            int cnt, i;
            if (run < 0) return kfail(c, "kraken: bad Huffman zero run");
            sym += run;
            if (sym >= 256) break;
        read_count:
            cnt = mbr_gamma_minus1(r, 7);
            if (cnt < 0 || sym + cnt > 256)
                return kfail(c, "kraken: bad Huffman symbol count");
            num_symbols += cnt;
            for (i = 0; i < cnt; i++) {
                int v = mbr_gamma_x(r, forced, 20);
                int len;
                if (v < 0) return kfail(c, "kraken: bad Huffman length code");
                len = zigzag_decode(v) + ((avg_x4 + 2) >> 2);
                if (len < 1 || len > 11)
                    return kfail(c, "kraken: Huffman codelen out of range");
                avg_x4 = len + ((3 * avg_x4 + 2) >> 2);
                ents[nent].sym = (uint8_t)sym;
                ents[nent].len = (uint8_t)len;
                nent++;
                sym++;
            }
            if (sym >= 256) break;
        }
        if (sym != 256 || num_symbols < 2)
            return kfail(c, "kraken: truncated Huffman table");
    } else {
        /* sparse form */
        int num_symbols = (int)mbr_read(r, 8);
        if (num_symbols == 0)
            return kfail(c, "kraken: empty Huffman table");
        if (num_symbols == 1) {
            int s = (int)mbr_read(r, 8);
            memset(h, 0, sizeof(*h)); h->single = s; (void)ents;
            return 1;
        }
        {
            int clbits = (int)mbr_read(r, 3);
            int i;
            if (clbits > 4)
                return kfail(c, "kraken: bad sparse Huffman header");
            for (i = 0; i < num_symbols; i++) {
                int s = (int)mbr_read(r, 8);
                int len = (int)mbr_read(r, clbits) + 1;
                if (len > 11)
                    return kfail(c, "kraken: Huffman codelen out of range");
                ents[nent].sym = (uint8_t)s;
                ents[nent].len = (uint8_t)len;
                nent++;
            }
        }
    }
    if (r->overrun) return kfail(c, "kraken: Huffman table overruns stream");
    huff_build(h, ents, nent);
    return nent;
}

/* "New" table form: Golomb-Rice unary deltas + range descriptors. */
static int read_table_new(kctx_t *c, mbr_t *r, huff_t *h)
{
    huff_ent_t ents[KH_MAX_SYMS] = {{0, 0}};
    uint8_t codelen[KH_MAX_SYMS];
    uint8_t qv[KH_MAX_SYMS + 128];
    int forced = (int)mbr_read(r, 2);
    int num_symbols = (int)mbr_read(r, 8) + 1;
    int fluff = mbr_read_fluff(r, num_symbols);
    int total, i, sym_idx = 0, syms_used = 0;
    int num_ranges, running = 0x1E;

    if (fluff < 0 || num_symbols > 256)
        return kfail(c, "kraken: bad Huffman header");
    total = num_symbols + fluff;
    if (total > (int)sizeof(qv))
        return kfail(c, "kraken: Huffman table too large");

    /* unary (Rice) quotient parts for symbols + range parameters */
    for (i = 0; i < total; i++) {
        int q = mbr_unary(r, 24);
        if (q < 0) return kfail(c, "kraken: bad Huffman Rice code");
        qv[i] = (uint8_t)q;
    }
    /* refill bits + adaptive predictor -> code lengths */
    for (i = 0; i < num_symbols; i++) {
        int v = ((int)qv[i] << forced) | (int)mbr_read(r, forced);
        int zig = zigzag_decode(v);
        int len = zig + (running >> 2) + 1;
        if (len < 1 || len > 11)
            return kfail(c, "kraken: Huffman codelen out of range");
        codelen[i] = (uint8_t)len;
        running += zig;
    }
    /* ranges over the remaining Rice values: each range is a run of
     * consecutive symbols; gaps between runs are coded with a width
     * taken from the next Rice value. Symbols are emitted in ascending
     * order, paired with the code lengths in stream order. */
    {
        const uint8_t *sp = qv + num_symbols;
        int i2, nent = 0;
        num_ranges = fluff >> 1;
        if (fluff & 1) {
            int v = *sp++;
            int space;
            if (v >= 8) return kfail(c, "kraken: bad Huffman range");
            space = (int)mbr_read(r, v + 1) + (1 << (v + 1)) - 1;
            sym_idx = space;
        }
        for (i2 = 0; i2 < num_ranges; i2++) {
            int v = *sp++;
            int num, v2, space, k;
            if (v >= 9) return kfail(c, "kraken: bad Huffman range");
            num = (int)mbr_read(r, v) + (1 << v);
            v2 = *sp++;
            if (v2 >= 8) return kfail(c, "kraken: bad Huffman range");
            space = (int)mbr_read(r, v2 + 1) + (1 << (v2 + 1)) - 1;
            if (sym_idx + num > 256 || syms_used + num > num_symbols)
                return kfail(c, "kraken: Huffman ranges out of bounds");
            for (k = 0; k < num; k++) {
                ents[nent].sym = (uint8_t)(sym_idx + k);
                ents[nent].len = codelen[syms_used + k];
                nent++;
            }
            syms_used += num;
            sym_idx += num + space;
        }
        if (sym_idx >= 256 || syms_used >= num_symbols ||
            sym_idx + num_symbols - syms_used > 256)
            return kfail(c, "kraken: Huffman ranges out of bounds");
        {
            int k, left = num_symbols - syms_used;
            for (k = 0; k < left; k++) {
                ents[nent].sym = (uint8_t)(sym_idx + k);
                ents[nent].len = codelen[syms_used + k];
                nent++;
            }
        }
        if (r->overrun) return kfail(c, "kraken: Huffman table overruns stream");
        huff_build(h, ents, nent);
        return nent;
    }
}

/* ------------------------------------------------------------------ */
/* substream decoding                                                  */
/* ------------------------------------------------------------------ */

static int decode_substream(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                            uint8_t *dst, size_t dst_cap, size_t *decoded_out);

/* Huffman three-lane core (type1 payload): lanes A (forward), M
 * (forward from split), E (backward from end), rotated A,E,M,... */
static int huff_core(kctx_t *c, const uint8_t *a_start, const uint8_t *mid_start,
                     const uint8_t *end, uint8_t *dst, size_t dst_size,
                     const huff_t *h)
{
    lbr_t ra, rm, re;
    size_t i;
    lbr_init(&ra, a_start, mid_start, 0);
    lbr_init(&rm, mid_start, end, 0);
    lbr_init(&re, mid_start, end, 1);
    for (i = 0; i < dst_size; i++) {
        lbr_t *r = (i % 3 == 0) ? &ra : (i % 3 == 1) ? &re : &rm;
        int s = huff_decode(r, h);
        if (s < 0 || r->overrun)
            return kfail(c, "kraken: Huffman stream error");
        dst[i] = (uint8_t)s;
    }
    /* streams must meet at segment boundaries (ceil-to-byte accounting) */
    {
        uint64_t a_bytes = (ra.consumed + 7u) >> 3;
        uint64_t m_bytes = (rm.consumed + 7u) >> 3;
        uint64_t e_bytes = (re.consumed + 7u) >> 3;
        if (a_bytes != (uint64_t)(mid_start - a_start))
            return kfail(c, "kraken: Huffman streams do not meet");
        if (m_bytes + e_bytes != (uint64_t)(end - mid_start))
            return kfail(c, "kraken: Huffman streams do not meet (tail)");
    }
    return 0;
}

/* Type12 payload (chunk_type 2 -> type 1, chunk_type 4 -> type 2) */
static int decode_type12(kctx_t *c, const uint8_t *src, size_t src_size,
                         uint8_t *dst, size_t dst_size, int type)
{
    mbr_t r;
    huff_t h;
    const uint8_t *end = src + src_size;
    const uint8_t *p;
    int n;

    if (src_size < 1) return kfail(c, "kraken: truncated Huffman array");
    mbr_init(&r, src, end, 0);
    if (!mbr_read(&r, 1)) {
        n = read_table_old(c, &r, &h);
    } else if (!mbr_read(&r, 1)) {
        n = read_table_new(c, &r, &h);
    } else {
        return kfail(c, "kraken: unsupported Huffman table form");
    }
    if (n < 1 || r.overrun)
        return kfail(c, "kraken: bad Huffman table");

    p = src + (size_t)((r.consumed + 7) >> 3); /* discard partial byte */
    if (p > end) return kfail(c, "kraken: Huffman table overruns stream");

    if (h.single >= 0) {
        memset(dst, h.single, dst_size);
        return 0;
    }

    if (type == 1) {
        uint32_t split_mid;
        if (end - p < 2) return kfail(c, "kraken: truncated Huffman array");
        split_mid = rd_le16(p);
        p += 2;
        if (split_mid > (uint32_t)(end - p))
            return kfail(c, "kraken: bad Huffman split");
        return huff_core(c, p, p + split_mid, end, dst, dst_size, &h);
    } else {
        uint32_t split_mid, split_left, split_right;
        const uint8_t *src_mid;
        size_t half = (dst_size + 1) >> 1;
        if (end - p < 3) return kfail(c, "kraken: truncated Huffman array");
        split_mid = rd_le24(p);
        p += 3;
        if (split_mid > (uint32_t)(end - p))
            return kfail(c, "kraken: bad Huffman split");
        src_mid = p + split_mid;
        if (end - p < 2) return kfail(c, "kraken: truncated Huffman array");
        split_left = rd_le16(p);
        p += 2;
        if (src_mid - p < (ptrdiff_t)(split_left + 2) || end - src_mid < 3)
            return kfail(c, "kraken: Huffman streams do not meet");
        if (huff_core(c, p, p + split_left, src_mid, dst, half, &h) < 0)
            return -1;
        if (end - src_mid < 2) return kfail(c, "kraken: truncated Huffman array");
        split_right = rd_le16(src_mid);
        if (end - (src_mid + 2) < (ptrdiff_t)(split_right + 2))
            return kfail(c, "kraken: Huffman streams do not meet");
        return huff_core(c, src_mid + 2, src_mid + 2 + split_right, end,
                         dst + half, dst_size - half, &h);
    }
}

/* type 5 substream, non-multi form: n concatenated substreams */
static int decode_recursive(kctx_t *c, const uint8_t *src, size_t src_size,
                            uint8_t *dst, size_t dst_size)
{
    int nfold, i;
    uint8_t *cur = dst;
    size_t left = dst_size;
    const uint8_t *p = src, *end = src + src_size;
    if (src_size < 6) return kfail(c, "kraken: truncated recursive stream");
    nfold = src[0] & 0x7F;
    if (nfold < 2) return kfail(c, "kraken: bad recursive stream");
    if (src[0] & 0x80)
        return kfail(c, "kraken: multi-array streams not supported");
    p++;
    for (i = 0; i < nfold; i++) {
        size_t dec = 0;
        int used = decode_substream(c, p, end, cur, left, &dec);
        if (used < 0) return -1;
        p += used;
        cur += dec;
        left -= dec;
    }
    if (left != 0) return kfail(c, "kraken: recursive stream size mismatch");
    return 0;
}

/* generic substream: header + typed payload.
 * Returns bytes consumed from src, or -1. */
static int decode_substream(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                            uint8_t *dst, size_t dst_cap, size_t *decoded_out)
{
    int chunk_type;
    uint32_t src_size, dst_size;
    const uint8_t *payload, *payload_end;
    size_t hdr_len;

    if (src_end - src < 2) return kfail(c, "kraken: truncated substream");
    chunk_type = (src[0] >> 4) & 7;

    if (chunk_type == 0) {
        if (src[0] >= 0x80) {
            src_size = (((uint32_t)src[0] << 8) | src[1]) & 0xFFFu;
            hdr_len = 2;
        } else {
            uint32_t v;
            if (src_end - src < 3) return kfail(c, "kraken: truncated substream");
            v = rd_be24(src);
            if (v & ~0x3FFFFu) return kfail(c, "kraken: bad raw substream header");
            src_size = v;
            hdr_len = 3;
        }
        payload = src + hdr_len;
        if (src_size > dst_cap || (size_t)(src_end - payload) < src_size)
            return kfail(c, "kraken: raw substream overruns buffer");
        memcpy(dst, payload, src_size);
        *decoded_out = src_size;
        return (int)(hdr_len + src_size);
    }

    if (src[0] >= 0x80) {
        uint32_t bits;
        if (src_end - src < 3) return kfail(c, "kraken: truncated substream");
        bits = rd_be24(src);
        src_size = bits & 0x3FFu;
        dst_size = src_size + ((bits >> 10) & 0x3FFu) + 1;
        hdr_len = 3;
    } else {
        uint32_t bits;
        if (src_end - src < 5) return kfail(c, "kraken: truncated substream");
        bits = ((uint32_t)src[1] << 24) | ((uint32_t)src[2] << 16) |
               ((uint32_t)src[3] << 8) | src[4];
        src_size = bits & 0x3FFFFu;
        dst_size = (((bits >> 18) | ((uint32_t)src[0] << 14)) & 0x3FFFFu) + 1;
        hdr_len = 5;
        if (src_size >= dst_size)
            return kfail(c, "kraken: bad substream header");
    }
    payload = src + hdr_len;
    payload_end = payload + src_size;
    if (payload_end > src_end || dst_size > dst_cap)
        return kfail(c, "kraken: substream overruns buffer");

    switch (chunk_type) {
    case 2:
    case 4:
        if (decode_type12(c, payload, src_size, dst, dst_size, chunk_type >> 1) < 0)
            return -1;
        break;
    case 5:
        if (decode_recursive(c, payload, src_size, dst, dst_size) < 0)
            return -1;
        break;
    case 1:
        return kfail(c, "kraken: tANS substreams not supported");
    case 3:
        return kfail(c, "kraken: RLE substreams not supported");
    default:
        return kfail(c, "kraken: unsupported substream type");
    }
    *decoded_out = dst_size;
    return (int)(hdr_len + src_size);
}

/* ------------------------------------------------------------------ */
/* offset/length unpacking (two-ended bitstream)                       */
/* ------------------------------------------------------------------ */

static int unpack_offsets(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                          const uint8_t *poffs, size_t poffs_size, int scaling,
                          const uint8_t *pextra,
                          const uint8_t *plen, size_t plen_size)
{
    mbr_t ra, rb;
    uint32_t u32buf[512];
    uint32_t u32_size;
    size_t i, oi = 0;
    int lz;

    mbr_init(&ra, src, src_end, 0);
    mbr_init(&rb, src, src_end, 1);

    /* number of long-length entries, coded from the backward end */
    lz = mbr_unary(&rb, 18);
    if (lz < 0) return kfail(c, "kraken: bad length-stream size");
    u32_size = ((1u << lz) | mbr_read(&rb, lz)) - 1u;
    if (u32_size > 512) return kfail(c, "kraken: length stream too large");

    if (scaling == 0) {
        size_t pi = 0;
        while (pi < poffs_size) {
            c->offs[oi++] = -(int32_t)mbr_read_distance(&ra, poffs[pi++]);
            if (pi >= poffs_size) break;
            c->offs[oi++] = -(int32_t)mbr_read_distance(&rb, poffs[pi++]);
        }
    } else {
        size_t pi = 0;
        while (pi < poffs_size) {
            uint32_t cmd = poffs[pi++];
            uint32_t sh = cmd >> 3, v;
            if (sh > 26) return kfail(c, "kraken: bad scaled offset");
            v = (((8u + (cmd & 7u)) << sh) | mbr_read_wide(&ra, (int)sh));
            c->offs[oi++] = 8 - (int32_t)v;
            if (pi >= poffs_size) break;
            cmd = poffs[pi++];
            sh = cmd >> 3;
            if (sh > 26) return kfail(c, "kraken: bad scaled offset");
            v = (((8u + (cmd & 7u)) << sh) | mbr_read_wide(&rb, (int)sh));
            c->offs[oi++] = 8 - (int32_t)v;
        }
        if (scaling != 1) {
            for (i = 0; i < oi; i++)
                c->offs[i] = scaling * c->offs[i] - (int32_t)pextra[i];
        }
    }

    {
        uint32_t ui = 0;
        while (ui + 1 < u32_size) {
            int va = mbr_read_length(&ra);
            int vb = mbr_read_length(&rb);
            if (va < 0 || vb < 0) return kfail(c, "kraken: bad length code");
            u32buf[ui] = (uint32_t)va;
            u32buf[ui + 1] = (uint32_t)vb;
            ui += 2;
        }
        if (ui < u32_size) {
            int va = mbr_read_length(&ra);
            if (va < 0) return kfail(c, "kraken: bad length code");
            u32buf[ui++] = (uint32_t)va;
        }
    }

    if (ra.overrun || rb.overrun)
        return kfail(c, "kraken: offset/length stream overruns chunk");
    {
        uint64_t a_bytes = (ra.consumed + 7u) >> 3;
        uint64_t b_bytes = (rb.consumed + 7u) >> 3;
        if (a_bytes + b_bytes != (uint64_t)(src_end - src))
            return kfail(c, "kraken: excess streams do not meet");
    }

    {
        uint32_t ui = 0;
        for (i = 0; i < plen_size; i++) {
            uint32_t v = plen[i];
            if (v == 255) {
                if (ui >= u32_size) return kfail(c, "kraken: length stream exhausted");
                v = 255u + u32buf[ui++];
            }
            c->lens[i] = (int32_t)(v + 3u);
        }
        if (ui != u32_size)
            return kfail(c, "kraken: unused lengths remain");
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* LZ table read + run processing                                      */
/* ------------------------------------------------------------------ */

static int read_lz_table(kctx_t *c, int mode, const uint8_t *src, const uint8_t *src_end,
                         uint8_t *dst, size_t dst_size, size_t file_offset)
{
    const uint8_t *p = src;
    int used;
    int scaling = 0;

    if (mode > 1) return kfail(c, "kraken: unsupported LZ chunk mode");
    if (src_end - src < 13) return kfail(c, "kraken: chunk too short");

    if (file_offset == 0) {
        memcpy(dst, src, 8);
        p += 8;
    }
    if (p >= src_end) return kfail(c, "kraken: chunk too short");
    if (*p & 0x80)
        return kfail(c, "kraken: excess framing not supported");

    used = decode_substream(c, p, src_end, c->lit, dst_size, &c->lit_size);
    if (used < 0) return -1;
    p += used;

    used = decode_substream(c, p, src_end, c->cmd, dst_size, &c->cmd_size);
    if (used < 0) return -1;
    p += used;

    if (src_end - p < 3) return kfail(c, "kraken: truncated offsets");

    if (*p & 0x80) {
        scaling = *p - 127;
        p++;
    }
    used = decode_substream(c, p, src_end, c->poffs, c->cmd_size, &c->poffs_size);
    if (used < 0) return -1;
    p += used;

    if (scaling != 0 && scaling != 1) {
        size_t extra_size = 0;
        used = decode_substream(c, p, src_end, c->pextra, c->poffs_size, &extra_size);
        if (used < 0) return -1;
        if (extra_size != c->poffs_size)
            return kfail(c, "kraken: bad scaled offset side stream");
        p += used;
    }

    used = decode_substream(c, p, src_end, c->plen, dst_size >> 2, &c->plen_size);
    if (used < 0) return -1;
    p += used;

    return unpack_offsets(c, p, src_end, c->poffs, c->poffs_size, scaling,
                          scaling > 1 ? c->pextra : NULL, c->plen, c->plen_size);
}

static int process_runs(kctx_t *c, int mode, uint8_t *dst, size_t dst_size,
                        size_t file_offset, uint8_t *out_base)
{
    uint8_t *dst_end = dst + dst_size;
    uint8_t *cur = dst + (file_offset == 0 ? 8 : 0);
    size_t cmd_i = 0, len_i = 0, lit_i = 0, offs_i = 0;
    int32_t recent[7];
    int32_t last_offset = -8;
    int additive = (mode == 0);

    recent[0] = recent[1] = recent[2] = 0;
    recent[3] = recent[4] = recent[5] = -8;

    while (cmd_i < c->cmd_size) {
        uint32_t f = c->cmd[cmd_i++];
        uint32_t litlen = f & 3u;
        uint32_t oi = f >> 6;
        uint32_t matchlen = (f >> 2) & 0xFu;
        int32_t offset;
        const uint8_t *from;
        uint32_t k, mlen;

        if (litlen == 3) {
            if (len_i >= c->plen_size) return kfail(c, "kraken: length missing");
            litlen = (uint32_t)c->lens[len_i++];
        }
        recent[6] = (offs_i < c->poffs_size) ? c->offs[offs_i] : -8;

        if (lit_i + litlen > c->lit_size || (size_t)(dst_end - cur) < litlen)
            return kfail(c, "kraken: literal run overrun");
        if (additive) {
            const uint8_t *ref = cur + last_offset;
            if (ref < out_base) return kfail(c, "kraken: match out of bounds");
            for (k = 0; k < litlen; k++)
                cur[k] = (uint8_t)(c->lit[lit_i + k] + ref[k]);
        } else {
            memcpy(cur, c->lit + lit_i, litlen);
        }
        cur += litlen;
        lit_i += litlen;

        offset = recent[oi + 3];
        recent[oi + 3] = recent[oi + 2];
        recent[oi + 2] = recent[oi + 1];
        recent[oi + 1] = recent[oi];
        recent[3] = offset;
        last_offset = offset;
        if (oi == 3) offs_i++;

        if (offset > 0 || cur + offset < out_base)
            return kfail(c, "kraken: offset beyond a block");
        from = cur + offset;

        if (matchlen != 15) {
            mlen = matchlen + 2;
        } else {
            if (len_i >= c->plen_size) return kfail(c, "kraken: length missing");
            mlen = 14u + (uint32_t)c->lens[len_i++];
        }
        if ((size_t)(dst_end - cur) < mlen)
            return kfail(c, "kraken: match overruns chunk");
        for (k = 0; k < mlen; k++)
            cur[k] = from[k];
        cur += mlen;
    }

    if (offs_i != c->poffs_size || len_i != c->plen_size)
        return kfail(c, "kraken: unused offsets or lengths");

    {
        size_t final_len = (size_t)(dst_end - cur);
        if (final_len != c->lit_size - lit_i)
            return kfail(c, "kraken: trailing literals do not fill the half");
        if (additive) {
            const uint8_t *ref = cur + last_offset;
            size_t k;
            if (ref < out_base) return kfail(c, "kraken: match out of bounds tag");
            for (k = 0; k < final_len; k++)
                cur[k] = (uint8_t)(c->lit[lit_i + k] + ref[k]);
        } else {
            memcpy(cur, c->lit + lit_i, final_len);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* quantum (≤256 KiB) and block loop                                   */
/* ------------------------------------------------------------------ */

static uint32_t kraken_crc32(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    static int table_ready = 0;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    if (!table_ready) {
        uint32_t t;
        int k;
        for (t = 0; t < 256; t++) {
            uint32_t v = t;
            for (k = 0; k < 8; k++)
                v = (v & 1) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
            table[t] = v;
        }
        table_ready = 1;
    }
    for (i = 0; i < n; i++)
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

static int decode_quantum(kctx_t *c, uint8_t *dst, uint8_t *dst_end, uint8_t *out_base,
                          const uint8_t *src, const uint8_t *src_end)
{
    const uint8_t *src_in = src;
    while (dst < dst_end) {
        size_t dst_count = (size_t)(dst_end - dst);
        uint32_t chunkhdr;
        if (dst_count > K_CHUNK_MAX) dst_count = K_CHUNK_MAX;
        if (src_end - src < 4) return kfail(c, "kraken: chunk too short");
        chunkhdr = rd_be24(src);
        if (!(chunkhdr & 0x800000u)) {
            size_t written = 0;
            int used = decode_substream(c, src, src_end, dst, dst_count, &written);
            if (used < 0) return -1;
            if (written != dst_count)
                return kfail(c, "kraken: entropy chunk size mismatch");
            src += used;
        } else {
            uint32_t src_used = chunkhdr & 0x7FFFFu;
            int mode = (int)((chunkhdr >> 19) & 0xFu);
            src += 3;
            if ((size_t)(src_end - src) < src_used)
                return kfail(c, "kraken: chunk overruns quantum");
            if (src_used < dst_count) {
                if (read_lz_table(c, mode, src, src + src_used, dst, dst_count,
                                  (size_t)(dst - out_base)) < 0)
                    return -1;
                if (process_runs(c, mode, dst, dst_count,
                                 (size_t)(dst - out_base), out_base) < 0)
                    return -1;
            } else if (src_used > dst_count || mode != 0) {
                return kfail(c, "kraken: bad stored chunk");
            } else {
                memcpy(dst, src, dst_count);
            }
            src += src_used;
        }
        dst += dst_count;
    }
    return (int)(src - src_in);
}

int eng_kraken_decompress(const uint8_t *src, size_t src_len,
                          uint8_t *dst, size_t dst_cap, size_t dst_len,
                          char *err, size_t errcap)
{
    kctx_t ctx;
    const uint8_t *p, *end;
    uint8_t *out;
    size_t offset = 0;
    int use_checksums = 0, stored = 0;
    void *arena;

    if (!src || src_len == 0) {
        set_err(err, errcap, "kraken: empty input");
        return 0;
    }
    if (!dst || dst_cap < dst_len) {
        set_err(err, errcap, "kraken: output buffer too small");
        return 0;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.err = err;
    ctx.errcap = errcap;

    arena = malloc(K_CHUNK_MAX * 4 + (K_CHUNK_MAX / 4) +
                   K_CHUNK_MAX * sizeof(int32_t) + (K_CHUNK_MAX / 4) * sizeof(int32_t) + 64);
    if (!arena) {
        set_err(err, errcap, "kraken: out of memory");
        return 0;
    }
    {
        uint8_t *a = (uint8_t *)arena;
        ctx.lit = a; a += K_CHUNK_MAX;
        ctx.cmd = a; a += K_CHUNK_MAX;
        ctx.poffs = a; a += K_CHUNK_MAX;
        ctx.pextra = a; a += K_CHUNK_MAX;
        ctx.plen = a; a += K_CHUNK_MAX / 4;
        ctx.offs = (int32_t *)a; a += K_CHUNK_MAX * sizeof(int32_t);
        ctx.lens = (int32_t *)a;
    }

    p = src;
    end = src + src_len;
    out = dst;

    while (offset < dst_len) {
        size_t dst_left;
        uint32_t v, comp;
        const uint8_t *payload;

        if ((offset & 0x3FFFFu) == 0) {
            int b0, b1;
            if (end - p < 2) { kfail(&ctx, "kraken: truncated block header"); goto fail; }
            b0 = p[0];
            b1 = p[1];
            if ((b0 & 0xF) != 0xC || ((b0 >> 4) & 3) != 0) {
                kfail(&ctx, "kraken: bad block header");
                goto fail;
            }
            stored = (b0 >> 6) & 1;
            if ((b1 & 0x7F) != 6) {
                kfail(&ctx, "kraken: unsupported decoder type");
                goto fail;
            }
            use_checksums = (b1 >> 7) & 1;
            p += 2;
        }

        dst_left = dst_len - offset;
        if (dst_left > 0x40000u) dst_left = 0x40000u;

        if (stored) {
            if ((size_t)(end - p) < dst_left) {
                kfail(&ctx, "kraken: truncated stored block");
                goto fail;
            }
            memcpy(out + offset, p, dst_left);
            p += dst_left;
            offset += dst_left;
            continue;
        }

        if (end - p < 3) { kfail(&ctx, "kraken: truncated quantum header"); goto fail; }
        v = rd_be24(p);
        if ((v & 0x3FFFFu) != 0x3FFFFu) {
            comp = (v & 0x3FFFFu) + 1;
            payload = p + 3;
            if (use_checksums) {
                uint32_t want;
                if (end - payload < 3) { kfail(&ctx, "kraken: truncated quantum"); goto fail; }
                want = rd_be24(payload);
                payload += 3;
                if ((size_t)(end - payload) < comp ||
                    (kraken_crc32(payload, comp) & 0xFFFFFFu) != want) {
                    kfail(&ctx, "kraken: quantum checksum mismatch");
                    goto fail;
                }
            }
            if ((size_t)(end - payload) < comp) {
                kfail(&ctx, "kraken: truncated quantum");
                goto fail;
            }
            if (comp > dst_left) {
                kfail(&ctx, "kraken: quantum larger than block");
                goto fail;
            }
            if (comp == dst_left) {
                memcpy(out + offset, payload, comp);
            } else {
                int used = decode_quantum(&ctx, out + offset, out + offset + dst_left,
                                          out, payload, payload + comp);
                if (used < 0 || (uint32_t)used != comp) {
                    if (!ctx.failed) kfail(&ctx, "kraken: quantum decode failed");
                    goto fail;
                }
            }
            p = payload + comp;
            offset += dst_left;
        } else {
            /* special quantum: size field all-ones, v>>18 selects form */
            if ((v >> 18) != 1) {
                kfail(&ctx, "kraken: unsupported special quantum");
                goto fail;
            }
            if (end - p < 4) { kfail(&ctx, "kraken: truncated quantum"); goto fail; }
            memset(out + offset, p[3], dst_left);
            p += 4;
            offset += dst_left;
        }
    }

    if (p != end) {
        kfail(&ctx, "kraken: trailing garbage after stream");
        goto fail;
    }

    free(arena);
    return 1;

fail:
    free(arena);
    if (!ctx.failed)
        set_err(err, errcap, "kraken: decompression failed");
    return 0;
}
