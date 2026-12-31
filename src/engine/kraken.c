/*
 * kraken.c — Oodle Kraken (decoder_type 6) decompressor
 *
 * Independent implementation of the Kraken stream format, reconstructed
 * from the format grammar (cross-checked against the reference ELF by
 * objdump and verified byte-exact against the 12-file oracle corpus,
 * plus synthetic tANS/RLE streams cross-checked against the reference
 * decoder; see docs/KRAKEN_FORMAT_NOTES.md Updates 6-7).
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
 *                 type 1: tANS (5 states, forward/backward lanes)
 *                 type 2: Huffman "type1" (3 interleaved literal lanes)
 *                 type 3: RLE (commands read from the buffer end)
 *                 type 4: Huffman "type2" (two halves, same core)
 *                 type 5: recursive concatenation; with bit7 set, the
 *                         interleaved multi-array container
 *               All substream types are implemented. The LZ "excess"
 *               framing flag is rejected, mirroring the reference
 *               decoder, which also fails on it ("excess bytes not
 *               supported"). Nesting depth is capped (see
 *               decode_substream) so crafted inputs cannot exhaust
 *               the stack via RLE-prefix/recursive nesting.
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

    int depth; /* substream recursion depth (stack-exhaustion guard) */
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
/* Symbol-range descriptors shared by the "new" Huffman form and the
 * tANS table form: the last `fluff` Rice values describe runs of
 * consecutive symbols separated by gaps. Each run length is coded in
 * v bits (value + 2^v), each gap in v+1 bits (value + 2^(v+1) - 1),
 * where v is the corresponding Rice value. An odd fluff starts with
 * an initial gap. Fills range_sym/range_num (cap 133) and returns the
 * range count, or -1 on malformed input. */
static int convert_ranges(kctx_t *c, mbr_t *r, int num_symbols, int fluff,
                          const uint8_t *symlen, uint16_t *range_sym, uint16_t *range_num)
{
    int num_ranges = fluff >> 1;
    int sym_idx = 0, syms_used = 0, i;

    if (fluff & 1) {
        int v = *symlen++;
        int space;
        if (v >= 8) return kfail(c, "kraken: bad symbol range");
        space = (int)mbr_read(r, v + 1) + (1 << (v + 1)) - 1;
        sym_idx = space;
    }
    for (i = 0; i < num_ranges; i++) {
        int v = *symlen++;
        int num, v2, space;
        if (v >= 9) return kfail(c, "kraken: bad symbol range");
        num = (int)mbr_read(r, v) + (1 << v);
        v2 = *symlen++;
        if (v2 >= 8) return kfail(c, "kraken: bad symbol range");
        space = (int)mbr_read(r, v2 + 1) + (1 << (v2 + 1)) - 1;
        if (sym_idx + num > 256 || syms_used + num > num_symbols)
            return kfail(c, "kraken: symbol ranges out of bounds");
        range_sym[i] = (uint16_t)sym_idx;
        range_num[i] = (uint16_t)num;
        syms_used += num;
        sym_idx += num + space;
    }
    if (sym_idx >= 256 || syms_used >= num_symbols ||
        sym_idx + num_symbols - syms_used > 256)
        return kfail(c, "kraken: symbol ranges out of bounds");
    range_sym[num_ranges] = (uint16_t)sym_idx;
    range_num[num_ranges] = (uint16_t)(num_symbols - syms_used);
    return num_ranges + 1;
}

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
    /* ranges over the remaining Rice values; symbols in ascending
     * order, paired with the code lengths in stream order */
    {
        uint16_t rsym[133], rnum[133];
        int nranges = convert_ranges(c, r, num_symbols, fluff, qv + num_symbols, rsym, rnum);
        int ri, nent = 0, cp = 0;
        if (nranges < 0) return -1;
        for (ri = 0; ri < nranges; ri++) {
            int k;
            for (k = 0; k < (int)rnum[ri]; k++) {
                ents[nent].sym = (uint8_t)(rsym[ri] + k);
                ents[nent].len = codelen[cp++];
                nent++;
            }
        }
        (void)sym_idx; (void)syms_used; (void)num_ranges;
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

/* ------------------------------------------------------------------ */
/* substream header size query (for multi-array index streams)         */
/* ------------------------------------------------------------------ */

static int get_substream_block_size(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                                    size_t *dest_size, size_t dest_capacity)
{
    int chunk_type;
    uint32_t src_size, dst_size;
    if (src_end - src < 2) return kfail(c, "kraken: truncated substream");
    chunk_type = (src[0] >> 4) & 7;
    if (chunk_type == 0) {
        const uint8_t *p;
        if (src[0] >= 0x80) {
            src_size = (((uint32_t)src[0] << 8) | src[1]) & 0xFFFu;
            p = src + 2;
        } else {
            uint32_t v;
            if (src_end - src < 3) return kfail(c, "kraken: truncated substream");
            v = rd_be24(src);
            if (v & ~0x3FFFFu) return kfail(c, "kraken: bad raw substream header");
            src_size = v;
            p = src + 3;
        }
        if (src_size > dest_capacity || (size_t)(src_end - p) < src_size)
            return kfail(c, "kraken: substream block too large");
        *dest_size = src_size;
        return (int)((p + src_size) - src);
    }
    if (chunk_type >= 6) return kfail(c, "kraken: bad substream type");
    if (src[0] >= 0x80) {
        uint32_t bits;
        if (src_end - src < 3) return kfail(c, "kraken: truncated substream");
        bits = rd_be24(src);
        src_size = bits & 0x3FFu;
        dst_size = src_size + ((bits >> 10) & 0x3FFu) + 1;
    } else {
        uint32_t bits;
        if (src_end - src < 5) return kfail(c, "kraken: truncated substream");
        bits = ((uint32_t)src[1] << 24) | ((uint32_t)src[2] << 16) |
               ((uint32_t)src[3] << 8) | src[4];
        src_size = bits & 0x3FFFFu;
        dst_size = (((bits >> 18) | ((uint32_t)src[0] << 14)) & 0x3FFFFu) + 1;
        if (src_size >= dst_size) return kfail(c, "kraken: bad substream header");
    }
    if ((size_t)(src_end - src) < src_size || dst_size > dest_capacity)
        return kfail(c, "kraken: substream block too large");
    *dest_size = dst_size;
    return (int)src_size;
}

/* ------------------------------------------------------------------ */
/* multi-array container (type-5 substream with bit7 set)              */
/*                                                                     */
/* Several entropy-coded arrays are interleaved into the output        */
/* arrays by an index stream; per-interval bit widths come from a      */
/* length-log2 stream; interval lengths themselves are packed into a   */
/* two-ended varbits section (forward/backward alternating).           */
/* ------------------------------------------------------------------ */

static int decode_multiarray(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                             uint8_t *dst, uint8_t *dst_end,
                             uint8_t **array_data, int *array_lens, int array_count)
{
    const uint8_t *src_org = src;
    int num_arrays_in_file, i;
    size_t total_size = 0;
    uint8_t *aux;
    size_t aux_cap;

    if (src_end - src < 4) return kfail(c, "kraken: truncated multi-array");
    num_arrays_in_file = *src++;
    if (!(num_arrays_in_file & 0x80))
        return kfail(c, "kraken: bad multi-array header");
    num_arrays_in_file &= 0x3F;
    if (array_count < 1 || array_count > 32)
        return kfail(c, "kraken: bad multi-array count");

    aux_cap = (size_t)(dst_end - dst) * 9 + (size_t)(src_end - src) * 2 + 0x10000u;
    aux = (uint8_t *)malloc(aux_cap);
    if (!aux) return kfail(c, "kraken: out of memory");

    if (num_arrays_in_file == 0) {
        /* ooz stops after the array_count-th plain substream without
         * checking that it exactly filled the output; callers compare
         * the produced total against the declared destination size. */
        for (i = 0; i < array_count; i++) {
            size_t dec = 0;
            int used = decode_substream(c, src, src_end, dst, (size_t)(dst_end - dst), &dec);
            if (used < 0) { free(aux); return -1; }
            array_data[i] = dst;
            array_lens[i] = (int)dec;
            dst += dec;
            src += used;
        }
        free(aux);
        return (int)(src - src_org);
    }

    {
        uint8_t *ent_data[64];
        size_t ent_size[64];
        /* ooz caps the in-file array count at 32 (its entropy buffer
         * is uint8*[32]); the 6-bit header field can carry up to 63,
         * and we mirror the reference's cap. */
        if (num_arrays_in_file > 32) { free(aux); return kfail(c, "kraken: too many arrays"); }
        uint8_t *scratch_cur = aux;
        uint8_t *interval_indexes, *interval_lenlog2;
        uint32_t *intervals;
        const uint8_t *varbits_end;
        size_t num_indexes, num_lens;
        uint32_t q;
        int indi = 0, leni = 0;

        for (i = 0; i < num_arrays_in_file; i++) {
            size_t dec = 0;
            int used = decode_substream(c, src, src_end, scratch_cur,
                                        aux_cap - (size_t)(scratch_cur - aux), &dec);
            if (used < 0) { free(aux); return -1; }
            ent_data[i] = scratch_cur;
            ent_size[i] = dec;
            scratch_cur += dec;
            total_size += dec;
            src += used;
        }

        if (src_end - src < 3) { free(aux); return kfail(c, "kraken: truncated multi-array"); }
        q = rd_le16(src);
        src += 2;

        {
            size_t out_size = 0;
            if (get_substream_block_size(c, src, src_end, &out_size, total_size) < 0) {
                free(aux);
                return -1;
            }
            num_indexes = out_size;
        }
        if (num_indexes < (size_t)array_count) { free(aux); return kfail(c, "kraken: bad multi-array indexes"); }
        num_lens = num_indexes - (size_t)array_count;

        interval_indexes = scratch_cur;
        scratch_cur += num_indexes;
        interval_lenlog2 = scratch_cur;
        scratch_cur += num_indexes;
        if ((size_t)(scratch_cur - aux) > aux_cap) { free(aux); return kfail(c, "kraken: multi-array scratch overrun"); }

        if (q & 0x8000u) {
            size_t size_out = 0;
            int used = decode_substream(c, src, src_end, interval_indexes, num_indexes, &size_out);
            if (used < 0 || size_out != num_indexes) { free(aux); return kfail(c, "kraken: bad interval indexes"); }
            src += used;
            for (i = 0; (size_t)i < num_indexes; i++) {
                int t = interval_indexes[i];
                interval_lenlog2[i] = (uint8_t)(t >> 4);
                interval_indexes[i] = (uint8_t)(t & 0xF);
            }
            num_lens = num_indexes;
        } else {
            size_t size_out = 0;
            int used = decode_substream(c, src, src_end, interval_indexes, num_indexes, &size_out);
            if (used < 0 || size_out != num_indexes) { free(aux); return kfail(c, "kraken: bad interval indexes"); }
            src += used;
            used = decode_substream(c, src, src_end, interval_lenlog2, num_lens, &size_out);
            if (used < 0 || size_out != num_lens) { free(aux); return kfail(c, "kraken: bad interval widths"); }
            src += used;
            for (i = 0; (size_t)i < num_lens; i++)
                if (interval_lenlog2[i] > 16) { free(aux); return kfail(c, "kraken: bad interval width"); }
        }

        intervals = (uint32_t *)((uintptr_t)scratch_cur & ~(uintptr_t)3);
        scratch_cur = (uint8_t *)(intervals + num_lens);
        if ((size_t)(scratch_cur - aux) > aux_cap) { free(aux); return kfail(c, "kraken: multi-array scratch overrun"); }

        {
            uint32_t varbits_complen = q & 0x3FFFu;
            mbr_t rf, rb;
            size_t vi;
            if ((size_t)(src_end - src) < varbits_complen) { free(aux); return kfail(c, "kraken: truncated varbits"); }
            varbits_end = src + varbits_complen;
            mbr_init(&rf, src, varbits_end, 0);
            mbr_init(&rb, src, varbits_end, 1);
            for (vi = 0; vi + 2 <= num_lens; vi += 2) {
                intervals[vi] = mbr_read(&rf, interval_lenlog2[vi]);
                intervals[vi + 1] = mbr_read(&rb, interval_lenlog2[vi + 1]);
            }
            if (vi < num_lens)
                intervals[vi] = mbr_read(&rf, interval_lenlog2[vi]);
            if (rf.overrun || rb.overrun) { free(aux); return kfail(c, "kraken: varbits overrun"); }
        }

        if (num_indexes == 0 || interval_indexes[num_indexes - 1] != 0) {
            free(aux);
            return kfail(c, "kraken: multi-array indexes not terminated");
        }

        {
            int increment_leni = (q & 0x8000u) != 0;
            int arri;
            for (arri = 0; arri < array_count; arri++) {
                int source;
                array_data[arri] = dst;
                if ((size_t)indi >= num_indexes) { free(aux); return kfail(c, "kraken: multi-array index overrun"); }
                while ((source = interval_indexes[indi++]) != 0) {
                    uint32_t cur_len;
                    if (source > num_arrays_in_file) { free(aux); return kfail(c, "kraken: bad array source"); }
                    if ((size_t)leni >= num_lens) { free(aux); return kfail(c, "kraken: multi-array length overrun"); }
                    cur_len = intervals[leni++];
                    if (cur_len > ent_size[source - 1] || cur_len > (uint32_t)(dst_end - dst)) {
                        free(aux);
                        return kfail(c, "kraken: interval overruns array");
                    }
                    memcpy(dst, ent_data[source - 1], cur_len);
                    ent_data[source - 1] += cur_len;
                    ent_size[source - 1] -= cur_len;
                    dst += cur_len;
                }
                leni += increment_leni;
                array_lens[arri] = (int)(dst - array_data[arri]);
            }
        }

        if ((size_t)indi != num_indexes || (size_t)leni != num_lens) {
            free(aux);
            return kfail(c, "kraken: multi-array trailing data");
        }
        for (i = 0; i < num_arrays_in_file; i++) {
            if (ent_size[i] != 0) {
                free(aux);
                return kfail(c, "kraken: multi-array entropy not consumed");
            }
        }
        free(aux);
        return (int)(varbits_end - src_org);
    }
}

/* ------------------------------------------------------------------ */
/* RLE substream (chunk_type 3)                                        */
/*                                                                     */
/* Commands are read from the END of the command buffer while literal  */
/* data is taken from the front; a single repeated byte fills runs.    */
/* When src[0] != 0 the command buffer starts with an embedded         */
/* substream decoded into scratch, followed by the raw tail.           */
/* ------------------------------------------------------------------ */

static int decode_rle(kctx_t *c, const uint8_t *src, size_t src_size,
                      uint8_t *dst, size_t dst_size)
{
    const uint8_t *cmd_ptr, *cmd_end;
    uint8_t *dst_end = dst + dst_size;
    uint8_t *ownbuf = NULL;
    uint8_t rle_byte = 0;

    if (src_size <= 1) {
        if (src_size != 1) return kfail(c, "kraken: truncated RLE stream");
        memset(dst, src[0], dst_size);
        return 0;
    }

    cmd_ptr = src + 1;
    cmd_end = src + src_size;
    if (src[0]) {
        size_t dec_size = 0;
        size_t cap = src_size + dst_size + 64;
        int n;
        ownbuf = (uint8_t *)malloc(cap);
        if (!ownbuf) return kfail(c, "kraken: out of memory");
        n = decode_substream(c, src, src + src_size, ownbuf, cap, &dec_size);
        if (n <= 0) { free(ownbuf); return kfail(c, "kraken: bad RLE command prefix"); }
        if ((size_t)(src_size - (size_t)n) + dec_size > cap) {
            free(ownbuf);
            return kfail(c, "kraken: RLE command buffer overrun");
        }
        memcpy(ownbuf + dec_size, src + n, src_size - (size_t)n);
        cmd_ptr = ownbuf;
        cmd_end = ownbuf + dec_size + (src_size - (size_t)n);
    }

    while (cmd_ptr < cmd_end) {
        uint32_t cmd = cmd_end[-1];
        if (cmd - 1u >= 0x2Fu) {
            uint32_t bytes_to_copy = (0u - 1u - cmd) & 0xFu;
            uint32_t bytes_to_rle = cmd >> 4;
            cmd_end--;
            if ((size_t)(dst_end - dst) < bytes_to_copy + bytes_to_rle ||
                (size_t)(cmd_end - cmd_ptr) < bytes_to_copy) {
                free(ownbuf);
                return kfail(c, "kraken: RLE run overruns output");
            }
            memcpy(dst, cmd_ptr, bytes_to_copy);
            cmd_ptr += bytes_to_copy;
            dst += bytes_to_copy;
            memset(dst, rle_byte, bytes_to_rle);
            dst += bytes_to_rle;
        } else if (cmd >= 0x10u) {
            uint32_t data, bytes_to_copy, bytes_to_rle;
            if (cmd_end - cmd_ptr < 2) { free(ownbuf); return kfail(c, "kraken: truncated RLE command"); }
            data = rd_le16(cmd_end - 2) - 4096u;
            cmd_end -= 2;
            bytes_to_copy = data & 0x3Fu;
            bytes_to_rle = data >> 6;
            if ((size_t)(dst_end - dst) < bytes_to_copy + bytes_to_rle ||
                (size_t)(cmd_end - cmd_ptr) < bytes_to_copy) {
                free(ownbuf);
                return kfail(c, "kraken: RLE run overruns output");
            }
            memcpy(dst, cmd_ptr, bytes_to_copy);
            cmd_ptr += bytes_to_copy;
            dst += bytes_to_copy;
            memset(dst, rle_byte, bytes_to_rle);
            dst += bytes_to_rle;
        } else if (cmd == 1) {
            if (cmd_ptr >= cmd_end) { free(ownbuf); return kfail(c, "kraken: truncated RLE command"); }
            rle_byte = *cmd_ptr++;
            cmd_end--;
        } else if (cmd >= 9u) {
            uint32_t bytes_to_rle;
            if (cmd_end - cmd_ptr < 2) { free(ownbuf); return kfail(c, "kraken: truncated RLE command"); }
            bytes_to_rle = (rd_le16(cmd_end - 2) - 0x8FFu) * 128u;
            cmd_end -= 2;
            if ((size_t)(dst_end - dst) < bytes_to_rle) {
                free(ownbuf);
                return kfail(c, "kraken: RLE run overruns output");
            }
            memset(dst, rle_byte, bytes_to_rle);
            dst += bytes_to_rle;
        } else {
            uint32_t bytes_to_copy;
            if (cmd_end - cmd_ptr < 2) { free(ownbuf); return kfail(c, "kraken: truncated RLE command"); }
            bytes_to_copy = (rd_le16(cmd_end - 2) - 511u) * 64u;
            cmd_end -= 2;
            if ((size_t)(cmd_end - cmd_ptr) < bytes_to_copy ||
                (size_t)(dst_end - dst) < bytes_to_copy) {
                free(ownbuf);
                return kfail(c, "kraken: RLE copy overruns output");
            }
            memcpy(dst, cmd_ptr, bytes_to_copy);
            dst += bytes_to_copy;
            cmd_ptr += bytes_to_copy;
        }
    }
    free(ownbuf);
    if (cmd_ptr != cmd_end) return kfail(c, "kraken: RLE command leftover");
    if (dst != dst_end) return kfail(c, "kraken: RLE output size mismatch");
    return 0;
}

/* ------------------------------------------------------------------ */
/* tANS substream (chunk_type 1)                                       */
/*                                                                     */
/* Five interleaved tANS states alternate between a forward and a      */
/* backward LSB-first bit lane; the last five output bytes are the     */
/* terminal states themselves. The decode table (L = 2^L_bits entries) */
/* is built from per-symbol weights by the standard distribution       */
/* procedure (weight-1 symbols occupy the top slots singly; heavier    */
/* symbols are spread over four sub-streams).                          */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t x;      /* bit mask: (1 << bits_x) - 1 */
    uint32_t w;      /* added to the just-read bits for the next state */
    uint8_t bits_x;  /* bits consumed per visit */
    uint8_t symbol;
} tans_lut_t;

typedef struct {
    uint8_t a_syms[256];
    uint32_t a_used;
    uint32_t b_packed[256]; /* (symbol << 16) | weight */
    uint32_t b_used;
} tans_data_t;

static int tans_bsr(uint32_t x)
{
    int n = 0;
    while (x >>= 1) n++;
    return n;
}
static int tans_bsf(uint32_t x)
{
    int n = 0;
    while (!(x & 1u)) { x >>= 1; n++; }
    return n;
}

static int tans_build_lut(kctx_t *c, const tans_data_t *td, int l_bits, tans_lut_t *lut)
{
    uint32_t L = 1u << l_bits;
    uint32_t slots_left = L - td->a_used;
    uint32_t sa = slots_left >> 2;
    uint32_t off[4];
    uint32_t i, weights_sum = 0;

    off[0] = 0;
    off[1] = sa + ((slots_left & 3u) > 0);
    off[2] = off[1] + sa + ((slots_left & 3u) > 1);
    off[3] = off[2] + sa + ((slots_left & 3u) > 2);

    for (i = 0; i < td->a_used; i++) {
        tans_lut_t *e = &lut[slots_left + i];
        e->w = 0;
        e->bits_x = (uint8_t)l_bits;
        e->x = L - 1;
        e->symbol = td->a_syms[i];
    }

    for (i = 0; i < td->b_used; i++) {
        uint32_t packed = td->b_packed[i];
        uint32_t weight = packed & 0xFFFFu;
        uint32_t symbol = packed >> 16;
        if (weight == 0) return kfail(c, "kraken: bad tANS weight");
        if (weight > 4) {
            uint32_t sym_bits = (uint32_t)tans_bsr(weight);
            int z_bits = l_bits - (int)sym_bits;
            tans_lut_t le;
            uint32_t what_to_add, xleft;
            int j;
            if (z_bits < 0) return kfail(c, "kraken: bad tANS weight");
            le.symbol = (uint8_t)symbol;
            le.bits_x = (uint8_t)z_bits;
            le.x = (z_bits >= 32) ? 0xFFFFFFFFu : ((1u << z_bits) - 1u);
            le.w = (L - 1) & (weight << z_bits);
            what_to_add = 1u << z_bits;
            xleft = (1u << (sym_bits + 1)) - weight;
            for (j = 0; j < 4; j++) {
                uint32_t y = (weight + (((uint32_t)(weights_sum - (uint32_t)j - 1u)) & 3u)) >> 2;
                if (xleft >= y) {
                    uint32_t n;
                    for (n = 0; n < y; n++) {
                        if (off[j] >= slots_left + td->a_used) return kfail(c, "kraken: tANS table overrun");
                        lut[off[j]++] = le;
                        le.w += what_to_add;
                    }
                    xleft -= y;
                } else {
                    uint32_t n;
                    for (n = 0; n < xleft; n++) {
                        if (off[j] >= slots_left + td->a_used) return kfail(c, "kraken: tANS table overrun");
                        lut[off[j]++] = le;
                        le.w += what_to_add;
                    }
                    z_bits--;
                    what_to_add >>= 1;
                    le.bits_x = (uint8_t)z_bits;
                    le.w = 0;
                    le.x >>= 1;
                    for (n = 0; n < y - xleft; n++) {
                        if (off[j] >= slots_left + td->a_used) return kfail(c, "kraken: tANS table overrun");
                        lut[off[j]++] = le;
                        le.w += what_to_add;
                    }
                    xleft = weight;
                }
            }
        } else {
            uint32_t bits_pat = (((1u << weight) - 1u) << (weights_sum & 3u));
            uint32_t ww = weight, n;
            bits_pat |= bits_pat >> 4;
            for (n = 0; n < weight; n++) {
                uint32_t idx = (uint32_t)tans_bsf(bits_pat);
                uint32_t wb;
                tans_lut_t *e;
                bits_pat &= bits_pat - 1;
                if (idx > 3 || off[idx] >= slots_left + td->a_used)
                    return kfail(c, "kraken: tANS table overrun");
                wb = (uint32_t)tans_bsr(ww);
                e = &lut[off[idx]++];
                e->symbol = (uint8_t)symbol;
                e->bits_x = (uint8_t)(l_bits - (int)wb);
                e->x = (1u << (l_bits - (int)wb)) - 1u;
                e->w = (L - 1) & (ww << (l_bits - (int)wb));
                ww++;
            }
        }
        weights_sum += weight;
    }
    return 0;
}

static void sort_u32(uint32_t *a, size_t n)
{
    size_t i;
    for (i = 1; i < n; i++) {
        uint32_t t = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > t) { a[j] = a[j - 1]; j--; }
        a[j] = t;
    }
}
static void sort_u8(uint8_t *a, size_t n)
{
    size_t i;
    for (i = 1; i < n; i++) {
        uint8_t t = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > t) { a[j] = a[j - 1]; j--; }
        a[j] = t;
    }
}

static int tans_read_table(kctx_t *c, mbr_t *r, int l_bits, tans_data_t *td)
{
    uint32_t L = 1u << l_bits;
    memset(td, 0, sizeof(*td));
    if (mbr_read(r, 1)) {
        /* range form, mirroring the "new" Huffman table */
        int qbits = (int)mbr_read(r, 3);
        int num_symbols = (int)mbr_read(r, 8) + 1;
        int fluff, total, i;
        uint8_t rice[512 + 16];
        uint16_t rsym[133], rnum[133];
        int nranges, average = 6, somesum = 0;
        uint32_t a_used = 0, b_used = 0;

        if (num_symbols < 2) return kfail(c, "kraken: bad tANS table");
        fluff = mbr_read_fluff(r, num_symbols);
        total = fluff + num_symbols;
        if (fluff < 0 || total > (int)sizeof(rice))
            return kfail(c, "kraken: bad tANS table");
        for (i = 0; i < total; i++) {
            int qv = mbr_unary(r, 24);
            if (qv < 0) return kfail(c, "kraken: bad tANS Rice code");
            rice[i] = (uint8_t)qv;
        }
        nranges = convert_ranges(c, r, num_symbols, fluff, rice + num_symbols, rsym, rnum);
        if (nranges < 0) return -1;
        {
            int ri;
            const uint8_t *rp = rice;
            for (ri = 0; ri < nranges; ri++) {
                int symbol = rsym[ri];
                int num = rnum[ri];
                int k;
                for (k = 0; k < num; k++) {
                    int nextra = qbits + *rp++;
                    int v, avg4, limit;
                    if (nextra > 15) return kfail(c, "kraken: bad tANS weight code");
                    v = (int)mbr_read(r, nextra) + (1 << nextra) - (1 << qbits);
                    avg4 = average >> 2;
                    limit = 2 * avg4;
                    if (v <= limit) v = avg4 + zigzag_decode(v);
                    if (limit > v) limit = v;
                    v += 1;
                    average += limit - avg4;
                    if (v < 1) return kfail(c, "kraken: bad tANS weight");
                    if (v == 1) {
                        if (a_used >= 256) return kfail(c, "kraken: tANS table too large");
                        td->a_syms[a_used++] = (uint8_t)symbol;
                    } else {
                        if (b_used >= 256) return kfail(c, "kraken: tANS table too large");
                        td->b_packed[b_used++] = ((uint32_t)symbol << 16) | (uint32_t)v;
                    }
                    somesum += v;
                    symbol += 1;
                }
            }
        }
        td->a_used = a_used;
        td->b_used = b_used;
        if ((uint32_t)somesum != L) return kfail(c, "kraken: tANS weights do not sum to table size");
        return 0;
    } else {
        /* explicit list form: cumulative-delta weights */
        int seen[256];
        int count = (int)mbr_read(r, 3) + 1;
        int bits_per_sym = tans_bsr((uint32_t)l_bits) + 1;
        int max_delta = (int)mbr_read(r, bits_per_sym);
        uint32_t a_used = 0, b_used = 0;
        int weight = 0, total_weights = 0, i, sym;

        if (max_delta == 0 || max_delta > l_bits)
            return kfail(c, "kraken: bad tANS delta width");
        memset(seen, 0, sizeof(seen));
        for (i = 0; i < count; i++) {
            int delta;
            sym = (int)mbr_read(r, 8);
            if (seen[sym]) return kfail(c, "kraken: duplicate tANS symbol");
            delta = (int)mbr_read(r, max_delta);
            weight += delta;
            if (weight == 0) return kfail(c, "kraken: bad tANS weight");
            seen[sym] = 1;
            if (weight == 1) td->a_syms[a_used++] = (uint8_t)sym;
            else td->b_packed[b_used++] = ((uint32_t)sym << 16) | (uint32_t)weight;
            total_weights += weight;
        }
        sym = (int)mbr_read(r, 8);
        if (seen[sym]) return kfail(c, "kraken: duplicate tANS symbol");
        if ((int)L - total_weights < weight || (int)L - total_weights <= 1)
            return kfail(c, "kraken: tANS weights overrun table");
        td->b_packed[b_used++] = ((uint32_t)sym << 16) | (uint32_t)((int)L - total_weights);
        td->a_used = a_used;
        td->b_used = b_used;
        sort_u8(td->a_syms, a_used);
        sort_u32(td->b_packed, b_used);
        return 0;
    }
}

static uint32_t lbr_read_bits(lbr_t *r, int n)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < n; i++)
        v |= (uint32_t)lbr_bit(r) << i;
    return v;
}

static int decode_tans(kctx_t *c, const uint8_t *src, size_t src_size,
                       uint8_t *dst, size_t dst_size)
{
    mbr_t r;
    tans_data_t td;
    tans_lut_t *lut;
    int l_bits;
    uint32_t L;
    const uint8_t *body, *body_end;
    lbr_t rf, rb;
    uint32_t state[5];
    size_t pos;

    if (src_size < 8 || dst_size < 5) return kfail(c, "kraken: truncated tANS stream");
    mbr_init(&r, src, src + src_size, 0);
    if (mbr_read(&r, 1)) return kfail(c, "kraken: tANS reserved bit set");
    l_bits = (int)mbr_read(&r, 2) + 8;
    if (tans_read_table(c, &r, l_bits, &td) < 0) return -1;
    if (r.overrun) return kfail(c, "kraken: tANS table overruns stream");

    body = src + (size_t)((r.consumed + 7) >> 3);
    body_end = src + src_size;
    if (body >= body_end) return kfail(c, "kraken: truncated tANS stream");

    L = 1u << l_bits;
    lut = (tans_lut_t *)malloc(L * sizeof(tans_lut_t));
    if (!lut) return kfail(c, "kraken: out of memory");
    if (tans_build_lut(c, &td, l_bits, lut) < 0) { free(lut); return -1; }

    lbr_init(&rf, body, body_end, 0);
    lbr_init(&rb, body, body_end, 1);
    state[0] = lbr_read_bits(&rf, l_bits);
    state[1] = lbr_read_bits(&rb, l_bits);
    state[2] = lbr_read_bits(&rf, l_bits);
    state[3] = lbr_read_bits(&rb, l_bits);
    state[4] = lbr_read_bits(&rf, l_bits);

    for (pos = 0; pos + 5 < dst_size; pos++) {
        int si = (int)(pos % 5);
        lbr_t *lane = ((pos / 5) & 1) ? &rb : &rf;
        tans_lut_t *e;
        uint32_t st = state[si];
        if (st >= L) { free(lut); return kfail(c, "kraken: tANS state out of range"); }
        e = &lut[st];
        dst[pos] = e->symbol;
        state[si] = lbr_read_bits(lane, e->bits_x) + e->w;
        if (lane->overrun) { free(lut); return kfail(c, "kraken: tANS stream overrun"); }
    }

    {
        uint64_t f_bytes = (rf.consumed + 7u) >> 3;
        uint64_t b_bytes = (rb.consumed + 7u) >> 3;
        int i;
        if (f_bytes + b_bytes != (uint64_t)(body_end - body)) {
            free(lut);
            return kfail(c, "kraken: tANS lanes do not meet");
        }
        for (i = 0; i < 5; i++) {
            if (state[i] & ~0xFFu) {
                free(lut);
                return kfail(c, "kraken: tANS terminal state invalid");
            }
            dst[dst_size - 5 + (size_t)i] = (uint8_t)state[i];
        }
    }
    free(lut);
    return 0;
}

/* type 5 substream: header byte bit7 selects the interleaved
 * multi-array form; otherwise nfold concatenated substreams. The
 * header byte is shared: for the multi form its low bits (& 0x3F)
 * are the in-file array count, and the reference decoder passes a
 * single output array. The reference also requires the low 7 bits
 * to be >= 2 for both forms (its multi entry is unreachable with
 * fewer), mirrored here. */
static int decode_recursive(kctx_t *c, const uint8_t *src, size_t src_size,
                            uint8_t *dst, size_t dst_size)
{
    int nfold, i;
    uint8_t *cur = dst;
    size_t left = dst_size;
    const uint8_t *p = src, *end = src + src_size;
    if (src_size < 1) return kfail(c, "kraken: truncated recursive stream");
    nfold = src[0] & 0x7F;
    if (nfold < 2) return kfail(c, "kraken: bad recursive stream");
    if (src[0] & 0x80) {
        uint8_t *parts[32];
        int part_lens[32];
        int used = decode_multiarray(c, src, end, dst, dst + dst_size,
                                     parts, part_lens, 1);
        if (used < 0) return -1;
        if (used != (int)src_size)
            return kfail(c, "kraken: recursive stream size mismatch");
        return 0;
    }
    if (src_size < 6) return kfail(c, "kraken: truncated recursive stream");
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
    if (p - src != (ptrdiff_t)src_size)
        return kfail(c, "kraken: recursive stream size mismatch");
    return 0;
}

/* generic substream: header + typed payload.
 * Returns bytes consumed from src, or -1. The wrapper caps nesting
 * depth: RLE command-prefix and recursive streams can otherwise nest
 * one level per header byte on crafted input and exhaust the stack
 * (the reference bounds this via scratch exhaustion). Legitimate
 * nesting (chunk -> LZ table / recursive -> interior) is <= 4. */
static int decode_substream_inner(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                                  uint8_t *dst, size_t dst_cap, size_t *decoded_out);

static int decode_substream(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
                            uint8_t *dst, size_t dst_cap, size_t *decoded_out)
{
    int n;
    if (++c->depth > 16) {
        c->depth--;
        return kfail(c, "kraken: substream nesting too deep");
    }
    n = decode_substream_inner(c, src, src_end, dst, dst_cap, decoded_out);
    c->depth--;
    return n;
}

static int decode_substream_inner(kctx_t *c, const uint8_t *src, const uint8_t *src_end,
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
        if (decode_tans(c, payload, src_size, dst, dst_size) < 0)
            return -1;
        break;
    case 3:
        if (decode_rle(c, payload, src_size, dst, dst_size) < 0)
            return -1;
        break;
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
    if (*p & 0x80) {
        /* The reference decoder validates the reserved bits and then
         * rejects excess framing outright; mirror both stages. */
        uint8_t flag = *p++;
        if ((flag & 0xC0u) != 0x80u)
            return kfail(c, "kraken: bad excess flag");
        return kfail(c, "kraken: excess framing not supported");
    }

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
                /* Checksum semantics (Update 10 model, R5-refined):
                 * IEEE CRC32 (params match both ref helpers — mod-b
                 * 0x73dd0 and main-ELF 0x258840: init/xorout 0xFFFFFFFF,
                 * reflected 0xEDB88320) over the compressed payload,
                 * low 24 bits vs the BE24 want field. The ref encoder
                 * never emits checksums (all corpus blocks have
                 * b1 bit7=0), so no real sample exists; mod-b's CRC
                 * sites are AMPR hole-CRC validators, a different
                 * convention. Pinned by synthetic unit tests.
                 * (R12+R22: the ELF slicing impl at 0x258840 has no
                 * static callers — indirect entry; its sole E9 stub
                 * 0x258f52 likewise has zero E8/E9/qword refs, and
                 * wrapper 0x258810 is a size helper, not CRC.
                 * Compare site unpinned, no contradictory evidence;
                 * static hunt exhausted.) */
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
            /* special quantum: size field all-ones; v>>18 selects the
             * form (reference handler jump table @0x2e7398 in the ELF:
             * 1 = memset, 2 = stored raw copy, 0/3 = error paths).
             * No checksum bytes follow either special header, even
             * when use_checksums is set. */
            uint32_t form = (v >> 18) & 3u;
            if (form == 1) {
                if (end - p < 4) { kfail(&ctx, "kraken: truncated quantum"); goto fail; }
                memset(out + offset, p[3], dst_left);
                p += 4;
                offset += dst_left;
            } else if (form == 2) {
                if ((size_t)(end - p) < 3 + dst_left) {
                    kfail(&ctx, "kraken: truncated stored quantum");
                    goto fail;
                }
                memcpy(out + offset, p + 3, dst_left);
                p += 3 + dst_left;
                offset += dst_left;
            } else {
                kfail(&ctx, "kraken: unsupported special quantum");
                goto fail;
            }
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

/* =====================================================================
 * Onix Kraken framing validators (embedded mod-b, PR #16 / Z.ai).
 * Disassembly-verified against the reference's own codec inside the
 * embedded ampr-emu-ng module; exact reference diagnostics. The
 * entropy layer (builder + split) is reconstructed — Update 16.
 * ===================================================================== */
int eng_kraken_onix_classify(size_t dst_len, size_t chunk_span, size_t half_span,
                             size_t flags, size_t *half_len, char *err, size_t errcap)
{
    if (dst_len == 0 || dst_len > 0x40000) {
        set_err(err, errcap, "a block of this length is not a Kraken block");
        return 0;
    }
    if (chunk_span == 0) {
        if (half_span != 0 || flags != 0) {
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
 *   [hdr_len, span_len - excess)   the entropy arrays (see array reader)
 *   [span_len - excess, span_len)  the trailing "excess" stream (the
 *                                  offset/length varbits — bounded out of
 *                                  the array walk, ref 0x760e6..0x76123)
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
 *                                           (ref 0x77d41, string 0xa05d0, len 0x17)
 *   type not in {0, 2}                   -> "kraken: unsupported array type"
 *                                           (ref 0x77e78, string 0xa0632, len 0x1e)
 *
 *   TYPE 0 — raw byte array (stored verbatim):
 *     bit7 set:   2-byte form, size = ((b0 & 0xF) << 8) | b1, consumed 2
 *     b0 < 4:     3-byte form, size = (b0 << 16) | (b1 << 8) | b2, consumed 3
 *     otherwise (b0 in 4..0xF, bit7 clear)
 *                                        -> "kraken: bad array size"
 *                                           (ref 0x77f60, string 0xa05ba, len 0x16)
 *     size > half_len, or raw bytes overrun the span
 *                                        -> "kraken: array overruns its chunk"
 *                                           (ref 0x77f41, string at 0x9cd00)
 *     (status 0 in the reference: a raw array, no entropy coding)
 *
 *   TYPE 2 — entropy-coded array (Huffman). Two header forms, pinned at
 *   ref 0x77d88..0x77eef (bit7 of b0 selects):
 *     bit7 clear (5-byte): W = BE32(span[pos+1..pos+4]);
 *       v_lo = W & 0x3FFFF (table body length),
 *       v_hi = ((b0<<14) | (W>>18)) & 0x3FFFF.
 *     bit7 set (compact 3-byte, b0 in [0xA0,0xAF]):
 *       q = ((b1&3)<<8) | b2;  pv = q + (((b0&0xF)<<6) | (b1>>2)).
 *   Checks, in reference order: header truncated -> "kraken: truncated
 *   array"; span-value ordering / >= half_len / table overrun ->
 *   "kraken: bad Huffman array size". (Standalone API note, R4: this
 *   validator passes half_len for BOTH ref bounds r9 and stack SA2;
 *   the fused onix_half_array used by the real decoder keeps them
 *   separate and exact.) The table body is then run
 *   through the full builder (ref 0x79090, reconstructed — Update 16)
 *   in validate-only mode; success carries consumed = hdr + v_lo and
 *   size_out = out_len (v_hi+1 / pv+1, the reference's f8 field).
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
        } else {
            /* ref order (0x77e24..0x77e4a): the 3-byte-form truncated
             * test fires BEFORE the b0>=4 bad-size band test. */
            if (avail < 3) {
                set_err(err, errcap, "kraken: truncated array");
                return 0;
            }
            if (b0 >= 4) {
                set_err(err, errcap, "kraken: bad array size");
                return 0;
            }
            size = ((size_t)b0 << 16) | ((size_t)p[1] << 8) | p[2];
            hdr = 3;
        }
        if (size > half_len || size > avail - hdr) {
            set_err(err, errcap, "kraken: array overruns its chunk");
            return 0;
        }
        if (consumed) *consumed = hdr + size;
        if (size_out) *size_out = size;
        if (is_entropy) *is_entropy = 0;
        return 1;
    }
    /* type 2: entropy array (see the pinned layout above). */
    if (b0 & 0x80u) {
        uint32_t q, pv;
        if (avail < 3) {
            set_err(err, errcap, "kraken: truncated array");
            return 0;
        }
        q = ((uint32_t)(p[1] & 3u) << 8) | (uint32_t)p[2];
        pv = q + (((uint32_t)(b0 & 0xFu) << 6) | (uint32_t)(p[1] >> 2));
        if (q > pv || (size_t)pv >= half_len || (size_t)q > avail - 3) {
            set_err(err, errcap, "kraken: bad Huffman array size");
            return 0;
        }
        if (!eng_kraken_onix_huffbuild(p + 3, q, (size_t)pv + 1, NULL,
                                       err, errcap))
            return 0;
        if (consumed) *consumed = 3 + (size_t)q;
        if (size_out) *size_out = (size_t)pv + 1;
        if (is_entropy) *is_entropy = 1;
        return 1;
    }
    if (avail < 5) {
        set_err(err, errcap, "kraken: truncated array");
        return 0;
    }
    {
        uint32_t w = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) |
                     ((uint32_t)p[3] << 8) | (uint32_t)p[4];
        uint32_t v_lo = w & 0x3FFFFu;
        uint32_t v_hi = (((uint32_t)b0 << 14) | (w >> 18)) & 0x3FFFFu;
        if (v_lo > v_hi || (size_t)v_hi >= half_len || (size_t)v_lo > avail - 5) {
            set_err(err, errcap, "kraken: bad Huffman array size");
            return 0;
        }
        if (!eng_kraken_onix_huffbuild(p + 5, v_lo, (size_t)v_hi + 1, NULL,
                                       err, errcap))
            return 0;
        if (consumed) *consumed = 5 + (size_t)v_lo;
        if (size_out) *size_out = (size_t)v_hi + 1;
        if (is_entropy) *is_entropy = 1;
        return 1;
    }
}

/* ---- Onix Huffman builder internals (refs 0x79090 / 0x7aa80) ---- */

/* MSB-first bit reader over the table bytes. Reads past the end
 * set `overrun` (R13): the reference traps on table overrun (cold
 * blocks 0x7a64c..0x7a6dc); port zero-fills the bits but rejects
 * the table with "kraken: Huffman table overruns" after the parse,
 * instead of silently completing a truncated table. */
typedef struct { const uint8_t *src; size_t len; size_t bitpos; int overrun; } onix_mr_t;

static unsigned onix_mr_bit(const onix_mr_t *r, size_t pos)
{
    size_t byte = pos >> 3;
    if (byte >= r->len) return 0;
    return (unsigned)(r->src[byte] >> (7 - (pos & 7))) & 1u;
}

static uint32_t onix_mr_read(onix_mr_t *r, unsigned n)
{
    uint32_t v = 0;
    unsigned i;
    for (i = 0; i < n; i++) {
        if (r->bitpos >= r->len * 8) r->overrun = 1;
        v = (v << 1) | onix_mr_bit(r, r->bitpos++);
    }
    return v;
}

static unsigned onix_mr_z(const onix_mr_t *r)
{
    unsigned z = 0;
    while (z < 64 && onix_mr_bit(r, r->bitpos + z) == 0) z++;
    return z;
}

/* Exp-Golomb read of the run helper (ref 0x7a700) — its return value
 * V is >= 1: codeword [z zeros][1][info : z+1 bits] with
 * V = (1<<(z+1))-1+info, consuming 2z+2 bits. The helper errors
 * "kraken: bad Huffman table run" iff the top window byte after
 * refill is zero, i.e. iff z >= 8. */
static int onix_eg0(onix_mr_t *r, uint32_t *out)
{
    unsigned z = onix_mr_z(r);
    if (z >= 8) return 0;
    r->bitpos += z + 1;
    *out = (1u << (z + 1)) - 1u + onix_mr_read(r, z + 1);
    return 1;
}

/* Canonical decode tables built from a (sym,len) list. */
typedef struct {
    uint8_t sorted[256];
    uint32_t first[12];
    unsigned count[12];
    unsigned off[12];
    unsigned maxlen;
} onix_dec_t;

/* Stable counting sort by length (ref 0x7a240) + Kraft checks in
 * maxlen scale (ref 0x7a447..0x7a583): cumulative sum over the
 * limit -> "oversubscribed"; final sum != limit -> "incomplete". */
static int onix_dec_build(const uint8_t *psym, const uint8_t *plen,
                          unsigned npairs, onix_dec_t *dec,
                          char *err, size_t errcap)
{
    unsigned i, L, maxlen = 0;
    uint32_t cum = 0, limit;
    for (i = 0; i < npairs; i++)
        if (plen[i] > maxlen) maxlen = plen[i];
    dec->maxlen = maxlen;
    memset(dec->count, 0, sizeof dec->count);
    memset(dec->off, 0, sizeof dec->off);
    memset(dec->first, 0, sizeof dec->first);
    if (maxlen == 0 || maxlen > 11) { /* unreachable by construction */
        set_err(err, errcap, "kraken: incomplete Huffman code");
        return 0;
    }
    for (i = 0; i < npairs; i++) dec->count[plen[i]]++;
    dec->off[1] = 0;
    for (L = 2; L <= 11; L++) dec->off[L] = dec->off[L - 1] + dec->count[L - 1];
    for (L = 1; L <= 11; L++) {
        unsigned n = 0;
        for (i = 0; i < npairs; i++)
            if (plen[i] == L) dec->sorted[dec->off[L] + n++] = psym[i];
    }
    limit = 1u << maxlen;
    /* walk in sorted order for the Kraft accumulation */
    cum = 0;
    for (L = 1; L <= 11; L++) {
        unsigned k;
        for (k = 0; k < dec->count[L]; k++) {
            cum += 1u << (maxlen - L);
            if (cum > limit) {
                set_err(err, errcap, "kraken: oversubscribed Huffman code");
                return 0;
            }
        }
    }
    if (cum != limit) {
        set_err(err, errcap, "kraken: incomplete Huffman code");
        return 0;
    }
    dec->first[1] = 0;
    for (L = 2; L <= 11; L++)
        dec->first[L] = (dec->first[L - 1] + dec->count[L - 1]) << 1;
    return 1;
}

/* Stream-split decode (ref 0x7aa80). Layout after the table bytes:
 * u16LE nA, stream A (forward), stream B (decoded from both ends).
 * Output position i is decoded by reader i%3: 0 = A forward,
 * 1 = B backward, 2 = B forward; bits are LSB-first per byte within
 * each reader (codeword bits arrive MSB-first). Consumption must
 * meet exactly: ceil(A_bits/8) == nA and
 * ceil(Bback_bits/8) + ceil(Bfwd_bits/8) == B region length. */
static int onix_huff_split(const uint8_t *src, size_t len, size_t split_off,
                           size_t out_len, uint8_t *dst,
                           const onix_dec_t *dec, char *err, size_t errcap)
{
    size_t nA, bstart, blen, i;
    size_t abits = 0, bbbits = 0, bfbits = 0;

    if (split_off + 3 > len) {
        set_err(err, errcap, "kraken: truncated Huffman array");
        return 0;
    }
    nA = (size_t)src[split_off] | ((size_t)src[split_off + 1] << 8);
    bstart = split_off + 2 + nA;
    if (bstart > len) {
        set_err(err, errcap, "kraken: bad Huffman split");
        return 0;
    }
    blen = len - bstart;
    for (i = 0; i < out_len; i++) {
        unsigned rd = (unsigned)(i % 3);
        uint32_t code = 0;
        unsigned clen;
        int found = 0;
        uint8_t sym = 0;
        for (clen = 1; clen <= 11; clen++) {
            unsigned bit;
            if (rd == 0) {
                if (abits >= nA * 8) goto starve;
                bit = (unsigned)(src[split_off + 2 + (abits >> 3)] >>
                                 (abits & 7)) & 1u;
                abits++;
            } else if (rd == 1) {
                if (bbbits >= blen * 8) goto starve;
                bit = (unsigned)(src[len - 1 - (bbbits >> 3)] >>
                                 (bbbits & 7)) & 1u;
                bbbits++;
            } else {
                if (bfbits >= blen * 8) goto starve;
                bit = (unsigned)(src[bstart + (bfbits >> 3)] >>
                                 (bfbits & 7)) & 1u;
                bfbits++;
            }
            code = (code << 1) | bit;
            if (clen <= dec->maxlen && dec->count[clen] &&
                code >= dec->first[clen] &&
                code - dec->first[clen] < dec->count[clen]) {
                sym = dec->sorted[dec->off[clen] + (code - dec->first[clen])];
                found = 1;
                break;
            }
        }
        if (!found) goto starve;
        if (dst) dst[i] = sym;
    }
    if ((abits + 7) / 8 != nA ||
        (bbbits + 7) / 8 + (bfbits + 7) / 8 != blen) {
        set_err(err, errcap, "kraken: Huffman streams do not meet");
        return 0;
    }
    return 1;
starve:
    set_err(err, errcap, "kraken: Huffman streams do not meet");
    return 0;
}

/* Huffman table builder + stream split (ref VA 0x79090 / 0x7aa80).
 *
 * Full grammar reconstructed from disassembly (Updates 15–16). The
 * builder opens an MSB-first bit window over the table bytes:
 *   s0 (byte0 bit7) set      -> "kraken: unsupported Huffman table form"
 *   s1 (byte0 bit6) clear    -> PAIRS form:
 *       count8 = next 8 bits; 0 -> "kraken: empty Huffman table";
 *       1 -> single-symbol: next 8 bits are the symbol; the table
 *            must be exactly 3 bytes (18 grammar bits) else
 *            "kraken: single-symbol Huffman table has the wrong
 *            size"; dst is memset to the symbol for out_len bytes.
 *       >1 -> count8 records [sym:8][code:f3], f3 = next 3 bits
 *            (<=4 else "kraken: bad Huffman table"); len = code+1,
 *            code>10 -> "kraken: bad Huffman code length".
 *   s1 set                   -> RUNS form:
 *       class = next 2 bits, flag = next 1 bit. Symbols are implicit
 *       (0,1,2,...); the stream is (skip,run) groups of Exp-Golomb
 *       values from the helper at 0x7a700 (V>=1; z>=8 -> "kraken:
 *       bad Huffman table run"; skip past 256 -> "kraken: bad
 *       Huffman table"; run past 256 -> "kraken: Huffman table
 *       overruns"). Each filled symbol's length is delta-coded:
 *       [z zeros][1][info:class bits], z <= 0x14>>class,
 *       u=(z<<class)|info, delta = zigzag(u), len = pred+delta in
 *       [1,11] (else "kraken: bad Huffman code length"), pred from
 *       the adaptive state (init 0x20; pred=(state+2)>>2;
 *       state=((3*state+2)>>2)+len). The flag suppresses only the
 *       first skip. Filling stops at symbol 256; fewer than 2
 *       pairs -> "kraken: bad Huffman table".
 * Both forms then run the canonical Kraft checks and the split
 * decode (see onix_huff_split).
 *
 * Divergences (clean error instead of reference panic/abort):
 *  - len==0 (the reference byte-tail path reads out of bounds);
 *  - bit exhaustion mid-grammar (reference asserts via 0x7b738 /
 *    0x7b746): bits read as zero, failures surface through the
 *    grammar's own diagnostics above.
 * dst==NULL validates without writing (the split decode still runs
 * in full); arrayhdr uses that mode. With dst set, out_len decoded
 * bytes are written (single-symbol: memset).
 */
int eng_kraken_onix_huffbuild(const uint8_t *src, size_t len, size_t out_len,
                              uint8_t *dst, char *err, size_t errcap)
{
    onix_mr_t r;
    uint8_t psym[256];
    uint8_t plen[256];
    unsigned npairs = 0;
    onix_dec_t dec;
    size_t split_off;

    if (!src || len == 0) {
        set_err(err, errcap, "kraken: empty Huffman table");
        return 0;
    }
    r.src = src; r.len = len; r.bitpos = 0; r.overrun = 0;
    if (onix_mr_read(&r, 1)) {
        set_err(err, errcap, "kraken: unsupported Huffman table form");
        return 0;
    }
    if (!onix_mr_read(&r, 1)) {
        /* PAIRS form */
        unsigned n = onix_mr_read(&r, 8);
        if (n == 0) {
            set_err(err, errcap, "kraken: empty Huffman table");
            return 0;
        }
        if (n == 1) {
            unsigned sym = onix_mr_read(&r, 8);
            if (len != 3) {
                set_err(err, errcap,
                        "kraken: single-symbol Huffman table has the wrong size");
                return 0;
            }
            if (dst && out_len) memset(dst, (int)sym, out_len);
            return 1;
        }
        {
            unsigned f3 = onix_mr_read(&r, 3);
            unsigned i;
            if (f3 > 4) {
                set_err(err, errcap, "kraken: bad Huffman table");
                return 0;
            }
            for (i = 0; i < n; i++) {
                unsigned sym = onix_mr_read(&r, 8);
                unsigned code = onix_mr_read(&r, f3);
                if (code > 10) {
                    set_err(err, errcap, "kraken: bad Huffman code length");
                    return 0;
                }
                psym[npairs] = (uint8_t)sym;
                plen[npairs] = (uint8_t)(code + 1);
                npairs++;
            }
        }
    } else {
        /* RUNS form */
        unsigned cls = onix_mr_read(&r, 2);
        unsigned flag = onix_mr_read(&r, 1);
        unsigned zlim = 0x14u >> cls;
        int32_t state = 0x20;
        unsigned sym = 0;
        int first = 1;
        for (;;) {
            uint32_t v, k;
            if (!(first && flag)) {
                if (!onix_eg0(&r, &v)) {
                    set_err(err, errcap, "kraken: bad Huffman table run");
                    return 0;
                }
                sym += v;
                if (sym > 0x100) {
                    set_err(err, errcap, "kraken: bad Huffman table");
                    return 0;
                }
                if (sym == 0x100) break;
            }
            first = 0;
            if (!onix_eg0(&r, &v)) {
                set_err(err, errcap, "kraken: bad Huffman table run");
                return 0;
            }
            if (sym + v > 0x100) {
                set_err(err, errcap, "kraken: Huffman table overruns");
                return 0;
            }
            for (k = 0; k < v; k++) {
                unsigned z = onix_mr_z(&r);
                uint32_t u;
                int32_t delta, pred, L;
                if (z > zlim) {
                    set_err(err, errcap, "kraken: bad Huffman code length");
                    return 0;
                }
                r.bitpos += z + 1;
                u = ((uint32_t)z << cls) | onix_mr_read(&r, cls);
                delta = (int32_t)(u >> 1) ^ -(int32_t)(u & 1u);
                pred = (int32_t)((state + 2) >> 2);
                L = pred + delta;
                if ((uint32_t)(L - 1) > 10u) {
                    set_err(err, errcap, "kraken: bad Huffman code length");
                    return 0;
                }
                state = (int32_t)(((3 * state + 2) >> 2)) + L;
                psym[npairs] = (uint8_t)sym;
                plen[npairs] = (uint8_t)L;
                npairs++;
                sym++;
            }
            if (sym == 0x100) break;
        }
        if (npairs < 2) {
            set_err(err, errcap, "kraken: bad Huffman table");
            return 0;
        }
    }
    if (r.overrun) {
        set_err(err, errcap, "kraken: Huffman table overruns");
        return 0;
    }
    if (!onix_dec_build(psym, plen, npairs, &dec, err, errcap)) return 0;
    split_off = (r.bitpos + 7) / 8;
    return onix_huff_split(src, len, split_off, out_len, dst, &dec,
                           err, errcap);
}

/* ---- Onix half-decoder streams (refs 0x780b0 / 0x78620) ---- */

/* One bit from a stream reader at absolute offset k from its
 * current position (zero-fill past the ends — the reference
 * asserts via 0x7b746 there; see Update 17 divergences). */
static unsigned onix_br_peek(const eng_kraken_onix_br *br, size_t k)
{
    size_t bits = br->bits + k;
    if (!br->dir) {
        size_t byte = br->start + (bits >> 3);
        if (byte >= br->len) return 0;
        return (unsigned)(br->src[byte] >> (7 - (bits & 7))) & 1u;
    }
    if ((bits >> 3) >= br->start) return 0;
    return (unsigned)(br->src[br->start - 1 - (bits >> 3)] >>
                      (7 - (bits & 7))) & 1u;
}

static uint32_t onix_br_read(eng_kraken_onix_br *br, unsigned n)
{
    uint32_t v = 0;
    unsigned i;
    for (i = 0; i < n; i++) v = (v << 1) | onix_br_peek(br, i);
    br->bits += n;
    return v;
}

static unsigned onix_br_z(const eng_kraken_onix_br *br)
{
    unsigned z = 0;
    while (z < 64 && onix_br_peek(br, z) == 0) z++;
    return z;
}

/* Length stream (ref 0x780b0): one length per call. See the
 * declaration comment in engine.h for the grammar. The escape
 * reader alternates by the OLD escape counter value (the counter
 * is incremented only on 0xFF bytes, after selection): counter
 * even -> rd[0] (forward), odd -> rd[1] (backward). (Ref returns
 * 0 on success / 1 on error with status mirrored in out+0; the
 * port convention here is the inverse — 1 on success.) */
int eng_kraken_onix_lenstream(eng_kraken_onix_lenctx *ctx, size_t pos, size_t base,
                              size_t *out_len, size_t *out_pos, char *err, size_t errcap)
{
    unsigned b, z;
    eng_kraken_onix_br *rd;
    uint32_t info;

    if (!ctx || !ctx->src) {
        set_err(err, errcap, "kraken: length missing");
        return 0;
    }
    ctx->pos = pos;
    if (pos >= ctx->len) {
        set_err(err, errcap, "kraken: length missing");
        return 0;
    }
    b = ctx->src[pos];
    ctx->pos = pos + 1;
    if (b != 0xFFu) {
        if (out_len) *out_len = (size_t)b + 3 + base;
        if (out_pos) *out_pos = pos + 1;
        return 1;
    }
    rd = &ctx->rd[ctx->escapes & 1];
    ctx->escapes++;
    z = onix_br_z(rd);
    if (z >= 13) {
        set_err(err, errcap, "kraken: bad length code");
        return 0;
    }
    rd->bits += z + 1;
    info = onix_br_read(rd, z + 6);
    if (out_len)
        *out_len = (size_t)(((1u << (z + 6)) | info) + 0xC2u + base);
    if (out_pos) *out_pos = pos + 1;
    return 1;
}

/* Offset stream (ref 0x78620): up to 64 offsets per call into the
 * ctx ring, readers alternating by entry index within the call
 * (the reference's batches start at even global indices, so this
 * equals global parity in every reachable flow). Exit state
 * (R14, disasm-verified): success stores done += batch then the
 * common tail (scratch=0, last_batch=batch); the exhausted path
 * (0x78fde) writes ring[0]=0xFFFFFFFF, finished=1, last_batch=1;
 * error exits (0x79009 dir0 / 0x78ffb dir1) jump straight to the
 * epilogue — done not advanced, scratch/last_batch/finished
 * untouched, ring entries before the failing one stay written. */
int eng_kraken_onix_offstream(eng_kraken_onix_offctx *ctx, char *err, size_t errcap)
{
    size_t rem, batch, i;

    if (!ctx || !ctx->codebuf) {
        set_err(err, errcap, "kraken: bad offset code");
        return 0;
    }
    rem = ctx->total > ctx->done ? ctx->total - ctx->done : 0;
    batch = rem < 64 ? rem : 64;
    if (batch == 0) {
        ctx->offsets[0] = 0xFFFFFFFFu;
        ctx->finished = 1;
        ctx->scratch = 0;
        ctx->last_batch = 1;
        return 1;
    }
    for (i = 0; i < batch; i++) {
        unsigned b = ctx->codebuf[ctx->done + i];
        eng_kraken_onix_br *rd = &ctx->rd[i & 1];
        uint32_t info, v;
        if (!ctx->dir) {
            unsigned n;
            if (b > 0xEFu) {
                set_err(err, errcap, "kraken: offset beyond a block");
                return 0;
            }
            n = (b >> 4) + 4;
            info = onix_br_read(rd, n);
            v = (uint32_t)(b & 15u) + ((((1u << n) | info) << 4)) - 0xF8u;
        } else {
            unsigned n;
            if (b > 0xD7u) {
                set_err(err, errcap, "kraken: bad offset code");
                return 0;
            }
            n = b >> 3;
            info = onix_br_read(rd, n);
            v = ((((uint32_t)(b & 7u) + 8u) << n) | info) - 8u;
        }
        ctx->offsets[i] = v;
    }
    ctx->done += batch;
    ctx->scratch = 0;
    ctx->last_batch = batch;
    return 1;
}

/* ---- Onix half decoder (ref 0x75ed0) ---- */

typedef struct {
    const uint8_t *ptr;
    size_t len;
    size_t consumed;
    int is_entropy;
} onix_arr_t;

/* One array of the excess-mode framing, mirroring refs 0x77d30
 * (parse) + 0x78050 (resolve) observable behavior: type0 raw ->
 * ptr into src; type2 -> Huffman-decoded into dst by the builder
 * (dst_cap bounds the decoded size). cap is ref arg6 (r9), which
 * bounds both raw size and decoded size.
 *
 * Ref arg mapping, precision-verified (R4) at all 5 call sites
 * (0x75fa1 excess0, 0x76123/0x761d8/0x76291/0x76348 slots 0-3):
 *   r8  = limit (span_len - excess; excess0: span_len)
 *   rdx = span_len (half_span) — assert-bound for the trap746
 *         checks; dead-equivalent here because the truncated-vs-
 *         limit tests run first and limit <= span_len.
 *   r9  = cap (half_len / arr1_len / half_len>>2 per slot)
 *   SA2 (stack arg8) = dst_cap ('array larger' bound; the >= r9
 *         check fires first, so 'larger' needs dst_cap < cap or
 *         the 3-byte pv form where the two bounds diverge)
 *   SA1 = builder scratch-end arg (scratch+0x38000), SA3 = dst.
 * Per-slot caps/dst_caps in eng_kraken_onix_halfdecode match the
 * ref pushes exactly (0x20000 / 0x18000 remaining-window bounds). */
static int onix_half_array(const uint8_t *src, size_t pos, size_t limit,
                           size_t cap, uint8_t *dst, size_t dst_cap,
                           onix_arr_t *out, char *err, size_t errcap)
{
    unsigned b0, type;
    size_t avail;

    if (pos > limit || limit - pos < 2) {
        set_err(err, errcap, "kraken: truncated array");
        return 0;
    }
    avail = limit - pos;
    b0 = src[pos];
    type = (b0 >> 4) & 7;
    if (type == 0) {
        size_t size, hdr;
        if (b0 & 0x80) {
            size = ((b0 & 0xF) << 8) | src[pos + 1];
            hdr = 2;
        } else {
            if (avail < 3) {
                set_err(err, errcap, "kraken: truncated array");
                return 0;
            }
            if (b0 >= 4) {
                set_err(err, errcap, "kraken: bad array size");
                return 0;
            }
            size = ((size_t)b0 << 16) | ((size_t)src[pos + 1] << 8) |
                   src[pos + 2];
            hdr = 3;
        }
        if (size > cap || size > avail - hdr) {
            set_err(err, errcap, "kraken: array overruns its chunk");
            return 0;
        }
        out->ptr = src + pos + hdr;
        out->len = size;
        out->consumed = hdr + size;
        out->is_entropy = 0;
        return 1;
    }
    if (type != 2) {
        set_err(err, errcap, "kraken: unsupported array type");
        return 0;
    }
    {
        size_t table_len, decoded, hdr, v_hi;
        if (!(b0 & 0x80)) {
            uint32_t w;
            if (avail < 5) {
                set_err(err, errcap, "kraken: truncated array");
                return 0;
            }
            w = ((uint32_t)src[pos + 1] << 24) | ((uint32_t)src[pos + 2] << 16) |
                ((uint32_t)src[pos + 3] << 8) | (uint32_t)src[pos + 4];
            table_len = w & 0x3FFFFu;
            v_hi = (((size_t)b0 << 14) | (w >> 18)) & 0x3FFFFu;
            hdr = 5;
        } else {
            size_t q, pv;
            if (avail < 3) {
                set_err(err, errcap, "kraken: truncated array");
                return 0;
            }
            q = (((size_t)src[pos + 1] & 3) << 8) | src[pos + 2];
            pv = q + (((size_t)(b0 & 0xF) << 6) | (src[pos + 1] >> 2));
            table_len = q;
            v_hi = pv;
            hdr = 3;
        }
        decoded = v_hi + 1;
        if (table_len > v_hi || v_hi >= cap || table_len > avail - hdr) {
            set_err(err, errcap, "kraken: bad Huffman array size");
            return 0;
        }
        if (v_hi >= dst_cap) {
            set_err(err, errcap, "kraken: array larger than a valid half allows");
            return 0;
        }
        if (!eng_kraken_onix_huffbuild(src + pos + hdr, table_len, decoded,
                                       dst, err, errcap))
            return 0;
        out->ptr = dst;
        out->len = decoded;
        out->consumed = hdr + table_len;
        out->is_entropy = 1;
        return 1;
    }
}

static uint8_t onix_delta_byte(const uint8_t *dst, size_t dst_off,
                               size_t pos, size_t back)
{
    long idx = (long)dst_off + (long)pos - (long)back;
    return idx >= 0 ? dst[idx] : 0;
}

int eng_kraken_onix_halfdecode(const uint8_t *src, size_t span_len,
                               uint8_t *dst, size_t dst_end, size_t dst_off,
                               size_t half_len, int excess_mode, int flagB,
                               uint8_t *scratch, size_t scratch_cap,
                               char *err, size_t errcap)
{
    size_t pos = 0, limit = span_len, excess = 0;
    onix_arr_t arr[4];
    size_t used01 = 0, used23 = 0, hdr_end;
    eng_kraken_onix_lenctx lc;
    eng_kraken_onix_offctx oc;
    size_t litpos = 0, cmdpos = 0, lenpos = 0, dstpos = 0;
    size_t ringctr = 0, threshold = 0;
    size_t offA = 8, offC = 8, last_off = 8;
    int off_variant = 0;
    size_t i;

    /* Null checks are port-only guards (the reference would fault).
     * Dst-bounds check, precision-mapped (R2): excess!=0 ref returns
     * the error "kraken: half overruns the block" (string 0xa0567,
     * len 0x1f, ref 0x75ef9..0x75f0e) BEFORE the seed/framing reads —
     * port string/order exact. excess==0 ref TRAPS instead (cold
     * block 0x7794c -> 0x7b738 ud2 trap thunk; helpers 0x7b738/
     * 0x7b746/0x7b850 are all unconditional __builtin_trap stubs):
     * port returns the same error (library-safe divergence), with
     * the same precedence (bounds before copy/array parse). */
    if (!src || !dst) {
        set_err(err, errcap, "kraken: chunk too short");
        return 0;
    }
    if (dst_off > dst_end || half_len > dst_end - dst_off) {
        set_err(err, errcap, "kraken: half overruns the block");
        return 0;
    }

    if (!excess_mode) {
        /* ref 0x75f13 / 0x75f66: raw copy, or a single array whose
         * consumed length must equal span_len (0x75fdf cmp desc+0x18
         * vs rbp=span_len) and whose decoded/raw size must equal
         * half_len (r14; 0x75ff6 type1 / 0x760ab type0). R17: the
         * consumed bound was half_len here — a raw span>half half
         * was wrongly rejected and a trailing-byte entropy half
         * wrongly accepted. */
        onix_arr_t a;
        if (span_len == half_len) {
            memcpy(dst + dst_off, src, half_len);
            return 1;
        }
        if (!onix_half_array(src, 0, span_len, half_len,
                             dst + dst_off, half_len, &a, err, errcap))
            return 0;
        if (a.consumed != span_len || a.len != half_len) {
            set_err(err, errcap,
                    "kraken: entropy half has the wrong length or trailing bytes");
            return 0;
        }
        if (!a.is_entropy)
            memcpy(dst + dst_off, a.ptr, half_len);
        return 1;
    }

    /* excess framing (ref 0x75f3d / 0x76004 / 0x76046) */
    if (dst_off == 0) {
        if (span_len < 8 || half_len < 8) {
            set_err(err, errcap, "kraken: truncated seed");
            return 0;
        }
        memcpy(dst, src, 8);
        dstpos = 8;
        pos = 8;
    }
    if (span_len < pos + 13) {
        set_err(err, errcap, "kraken: chunk too short");
        return 0;
    }
    {
        unsigned h0 = src[pos];
        if (h0 >= 0xC0) {
            set_err(err, errcap, "kraken: expected the excess framing");
            return 0;
        }
        excess = h0 & 0x3F;
        pos++;
        if (excess > 0x1F) {
            excess += (size_t)src[pos] << 5;
            pos++;
        }
    }
    if (excess > span_len - pos) {
        set_err(err, errcap, "kraken: excess overruns the chunk");
        return 0;
    }
    limit = span_len - excess;
    /* Ref traps on insufficient scratch windows (cold blocks
     * 0x77ce9/0x77cf8 -> trap thunks; R4: those fire only on
     * window-size invariants the SA2 checks already enforce, and
     * scratch_cap itself is unchecked in ref — callers pass
     * 0x38000); port errors instead (documented divergence). */
    if (!scratch || scratch_cap < 0x38000) {
        set_err(err, errcap, "kraken: chunk too short");
        return 0;
    }

    /* slot 0: literals */
    if (!onix_half_array(src, pos, limit, half_len,
                         scratch, 0x20000, &arr[0], err, errcap))
        return 0;
    pos += arr[0].consumed;
    used01 = arr[0].is_entropy ? arr[0].len : 0;
    /* slot 1: commands */
    if (!onix_half_array(src, pos, limit, half_len,
                         scratch + used01, 0x20000 - used01, &arr[1],
                         err, errcap))
        return 0;
    pos += arr[1].consumed;
    if (pos >= limit) {
        set_err(err, errcap, "kraken: truncated offsets");
        return 0;
    }
    /* toggle byte: 0x80 selects offstream variant B and is skipped */
    if (src[pos] == 0x80) {
        off_variant = 1;
        pos++;
    }
    /* slot 2: offset codes (cap = command count) */
    if (!onix_half_array(src, pos, limit, arr[1].len,
                         scratch + 0x20000, 0x18000, &arr[2], err, errcap))
        return 0;
    pos += arr[2].consumed;
    used23 = arr[2].is_entropy ? arr[2].len : 0;
    /* slot 3: lengths (cap = half_len/4) */
    if (!onix_half_array(src, pos, limit, half_len >> 2,
                         scratch + 0x20000 + used23, 0x18000 - used23,
                         &arr[3], err, errcap))
        return 0;
    pos += arr[3].consumed;
    hdr_end = pos;

    /* ctx init (R15, disasm-verified vs ref 0x76463..0x7660f):
     * lenctx/offctx zeroed (pos/escapes/done/finished/bits=0);
     * readers: lc rd0 fwd@limit, rd1 back@span_len; oc rd0
     * fwd@hdr_end, rd1 back@limit; dirs 0/1. Toggle byte (ref
     * 0x76243 `cmp dil,0x80`/`sete` + 0x76488 `neg`/`seto` idiom
     * for ctx+0x1b8): exact equality to 0x80 selects variant B
     * and is skipped — port-identical. Ref bounds each reader to
     * its region (gap/trailer) and traps on overrun; port bounds
     * readers by span_len (may read across the gap edge on
     * malformed halves) — same documented trap-divergence class
     * as R2/R13, unreachable on encoder-produced streams. */
    memset(&lc, 0, sizeof lc);
    lc.src = arr[3].ptr;
    lc.len = arr[3].len;
    lc.rd[0].src = src; lc.rd[0].len = span_len;
    lc.rd[0].start = limit; lc.rd[0].dir = 0;
    lc.rd[1].src = src; lc.rd[1].len = span_len;
    lc.rd[1].start = span_len; lc.rd[1].dir = 1;

    memset(&oc, 0, sizeof oc);
    oc.codebuf = arr[2].ptr;
    oc.total = arr[2].len;
    oc.dir = (uint8_t)off_variant;
    oc.rd[0].src = src; oc.rd[0].len = span_len;
    oc.rd[0].start = hdr_end; oc.rd[0].dir = 0;
    oc.rd[1].src = src; oc.rd[1].len = span_len;
    oc.rd[1].start = limit; oc.rd[1].dir = 1;

    if (arr[1].len > 0) {
        for (;;) {
            unsigned cmd, mode;
            size_t litlen, mlen, off, offB;

            offB = offA;
            if (lenpos < arr[3].len)
                litlen = (size_t)arr[3].ptr[lenpos] + 3;
            else
                litlen = 0x102;
            cmd = arr[1].ptr[cmdpos];
            if ((cmd & 3) == 3) {
                lenpos++;
                if (litlen == 0x102) {
                    size_t v;
                    lenpos--;
                    if (!eng_kraken_onix_lenstream(&lc, lenpos, 0, &v,
                                                   &lenpos, err, errcap))
                        return 0;
                    litlen = v;
                }
            } else {
                litlen = cmd & 3;
            }
            if (litlen > arr[0].len - litpos ||
                litlen > half_len - dstpos) {
                set_err(err, errcap, "kraken: literal run overruns");
                return 0;
            }
            for (i = 0; i < litlen; i++) {
                uint8_t v = arr[0].ptr[litpos + i];
                if (flagB)
                    v = (uint8_t)(v + onix_delta_byte(dst, dst_off,
                                                      dstpos + i, last_off));
                dst[dst_off + dstpos + i] = v;
            }
            litpos += litlen;
            dstpos += litlen;

            if (ringctr == threshold) {
                if (!eng_kraken_onix_offstream(&oc, err, errcap))
                    return 0;
                threshold = oc.done;
            }
            mode = cmd >> 6;
            /* offset select (ref 0x76872 block): modes 0/1 use the
             * saved A/B offsets (8 in every reachable flow), modes
             * 2/3 use the ring; only mode 3 advances the counter. */
            if (mode == 0) {
                off = offA;
                offA = offB;
            } else if (mode == 1) {
                off = offB;
            } else {
                off = oc.offsets[ringctr & 63];
                offC = offB;
            }
            (void)offC;

            /* matchlen escape resolves before the offset bounds
             * decision (ref copy1: 0x7690a je 0x770c7 escape block
             * precedes 0x76917 cmp r13,8) — R16 precedence pin. */
            mlen = (cmd >> 2) & 0xF;
            if (mlen == 0xF) {
                size_t peek;
                if (lenpos < arr[3].len)
                    peek = (size_t)arr[3].ptr[lenpos] + 0x11;
                else
                    peek = 0x110;
                lenpos++;
                if (peek == 0x110) {
                    size_t v;
                    lenpos--;
                    if (!eng_kraken_onix_lenstream(&lc, lenpos, 14, &v,
                                                   &lenpos, err, errcap))
                        return 0;
                    mlen = v;
                } else {
                    mlen = peek;
                }
            } else {
                mlen += 2;
            }
            if (off < 8 || off > dstpos || mlen > half_len - dstpos) {
                /* Ref decision (0x77919..0x77947), precision-verified
                 * R3: cl = (mode==3) AND byte [rsp+0x329]; that byte is
                 * offctx.finished (ctx at rsp+0x170, finished at
                 * +0x1b9). cl!=0 -> "kraken: offset missing" (len 22),
                 * else "kraken: match out of bounds" (len 27). */
                if (mode == 3 && oc.finished)
                    set_err(err, errcap, "kraken: offset missing");
                else
                    set_err(err, errcap, "kraken: match out of bounds");
                return 0;
            }
            last_off = off;
            for (i = 0; i < mlen; i++)
                dst[dst_off + dstpos + i] = dst[dst_off + dstpos + i - off];
            dstpos += mlen;

            cmdpos++;
            if (mode == 3)
                ringctr++;
            if (cmdpos == arr[1].len)
                break;
        }
    }

    /* trailing literals must exactly fill the half */
    if (arr[0].len - litpos != half_len - dstpos) {
        set_err(err, errcap, "kraken: trailing literals do not fill the half");
        return 0;
    }
    for (i = 0; i < arr[0].len - litpos; i++) {
        uint8_t v = arr[0].ptr[litpos + i];
        if (flagB)
            v = (uint8_t)(v + onix_delta_byte(dst, dst_off,
                                              dstpos + i, last_off));
        dst[dst_off + dstpos + i] = v;
    }
    dstpos += arr[0].len - litpos;

    if (oc.finished) {
        if (lenpos != arr[3].len) {
            set_err(err, errcap, "kraken: unused offsets or lengths");
            return 0;
        }
    } else {
        if (ringctr != arr[2].len || lenpos != arr[3].len) {
            set_err(err, errcap, "kraken: unused offsets or lengths");
            return 0;
        }
    }
    if (hdr_end + (oc.rd[0].bits + 7) / 8 !=
        limit - (oc.rd[1].bits + 7) / 8) {
        set_err(err, errcap, "kraken: offset streams do not meet");
        return 0;
    }
    if (limit + (lc.rd[0].bits + 7) / 8 !=
        span_len - (lc.rd[1].bits + 7) / 8) {
        set_err(err, errcap, "kraken: excess streams do not meet");
        return 0;
    }
    return 1;
}

/* Block decoder (ref 0x75d00): validation order and half calls
 * mirror the classifier exactly, but decode instead of stopping
 * at the half_len computation. */
int eng_kraken_onix_blockdecode(const uint8_t *src, size_t chunk_span,
                                size_t half_span, size_t flags,
                                uint8_t *dst, size_t dst_len,
                                uint8_t *scratch, size_t scratch_cap,
                                char *err, size_t errcap)
{
    size_t half_len;

    if (!dst) {
        set_err(err, errcap, "kraken: chunk too short");
        return 0;
    }
    if (dst_len == 0 || dst_len > 0x40000) {
        set_err(err, errcap, "a block of this length is not a Kraken block");
        return 0;
    }
    if (chunk_span == 0) {
        if (half_span != 0 || flags != 0) {
            set_err(err, errcap,
                    "a block stored in no bytes is not a sparse block");
            return 0;
        }
        memset(dst, 0, dst_len);
        return 1;
    }
    if (chunk_span > 0x80000 || chunk_span < half_span) {
        set_err(err, errcap, "a block's stored span is not a Kraken block");
        return 0;
    }
    half_len = dst_len < 0x20000 ? dst_len : 0x20000;
    if (!eng_kraken_onix_halfdecode(src, half_span, dst, dst_len, 0,
                                    half_len, (int)((flags & 2) >> 1),
                                    (int)(flags & 1),
                                    scratch, scratch_cap, err, errcap))
        return 0;
    if (dst_len > 0x20000) {
        return eng_kraken_onix_halfdecode(src + half_span,
                                          chunk_span - half_span,
                                          dst, dst_len, 0x20000,
                                          dst_len - 0x20000,
                                          flags >= 0x10,
                                          (int)((flags >> 3) & 1),
                                          scratch, scratch_cap, err, errcap);
    }
    if (chunk_span != half_span) {
        set_err(err, errcap, "kraken: unexpected odd half");
        return 0;
    }
    return 1;
}

/* Chunkword entry (R6/R7): mirrors the mod-b orchestrator's
 * pre-classifier derivation (0x535cb..0x53604): bextr bits [19..23]
 * of the chunkword dword -> flags, low 19 bits -> half_span.
 * chunk_span arrives as the descriptor dword at +0x08; dst_len is
 * the caller's (ref: 0x40000 if descriptor byte+0x13 bit4 set,
 * else descriptor dword +0x0c). Forwards to the block decoder.
 *
 * Origin (R11): the orchestrator (entry 0x52150, arg0=request ptr)
 * has NO static caller in mod-b (no E8/E9/qword refs — engine-core
 * callback). R23-25 filler trace: onix-hub.elf contains no
 * descriptor writer either — MAIN->mod-b E8/E9 census is empty
 * (one byte-level false positive), no qword/lea refs to the
 * orchestrator/classifier VAs, and the engine strings exist
 * only inside embedded mod-b. The hub merely extracts the blob
 * (lea sites 0x13f4d2/0x140c4b -> getter 0x13f4c0 -> extraction
 * call 0x142080); mod-b runs in the game process (kernel AIO
 * imports) and the descriptor arrives from Sony libSceAmpr
 * volume streaming — outside every binary available here. The
 * caller-retained boundary below is therefore the real one.
 * callback). Its chunkword cycles through ctx+0xbc: init -1
 * (0x53010), set from the volume layer during the chunk loop
 * (0x52689), read into the stack slot at 0x52d1c. The per-iteration
 * descriptor snapshot lives at frame rsp+0xe8 ({u64,u32 chunk_span,
 * u32 dst_len, u16, u8, u8 full-flag, u32 chunkword}); who fills it
 * from PKG metadata is main-ELF AMPR volume code (future lane). */
int eng_kraken_onix_chunkword_decode(const uint8_t *src, size_t chunk_span,
                                     uint32_t chunkword, size_t dst_len,
                                     uint8_t *dst,
                                     uint8_t *scratch, size_t scratch_cap,
                                     char *err, size_t errcap)
{
    size_t half_span = chunkword & 0x7FFFFu;
    size_t flags = (chunkword >> 19) & 0x1Fu;
    return eng_kraken_onix_blockdecode(src, chunk_span, half_span, flags,
                                       dst, dst_len, scratch, scratch_cap,
                                       err, errcap);
}

/* Product-level Onix block unpack (R26-28 wiring): the entry the
 * rest of the program calls. Mirrors the reference engine
 * boundary — the caller supplies the descriptor fields
 * (chunk_span == src_len, chunkword, dst_len) exactly as
 * game-side libSceAmpr volume code hands them to the embedded
 * engine (R23-25: no descriptor writer exists in onix-hub.elf).
 * Scratch window 0x38000 matches the ref half-decoder layout.
 * PKG/volume metadata parsing stays the caller's job — this
 * entry does not invent a container format. Wrapper-level
 * errors (small dst_cap, null src, OOM) carry this layer's own
 * strings; format errors pass through unchanged. */
int eng_kraken_onix_unpack(const uint8_t *src, size_t src_len,
                           uint32_t chunkword, size_t dst_len,
                           uint8_t *dst, size_t dst_cap,
                           char *err, size_t errcap)
{
    uint8_t *scratch;
    int ok;
    if (!dst || dst_cap < dst_len) {
        if (err && errcap)
            snprintf(err, errcap, "kraken: output buffer too small");
        return 0;
    }
    if (!src && src_len) {
        if (err && errcap)
            snprintf(err, errcap, "kraken: null source");
        return 0;
    }
    scratch = (uint8_t *)malloc(0x38000);
    if (!scratch) {
        if (err && errcap) snprintf(err, errcap, "out of memory");
        return 0;
    }
    ok = eng_kraken_onix_chunkword_decode(src, src_len, chunkword, dst_len,
                                          dst, scratch, 0x38000,
                                          err, errcap);
    free(scratch);
    return ok;
}
