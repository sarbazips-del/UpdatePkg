/*
 * kraken_enc.c — Oodle Kraken (decoder_type 6) compressor.
 *
 * Emits a bare Kraken stream (blocks/quanta, NO u32 wrapper) exactly
 * as eng_kraken_decompress consumes; the /api layer adds the wrapper
 * for .kraken files, mirroring unpack.
 *
 * Strategy (format-valid, not ratio-optimal):
 *   - 256 KiB blocks (the format grid), one quantum per block holding
 *     <= 2 chunks of <= 128 KiB.
 *   - per chunk pick the smallest of: LZ chunk (greedy hash parse,
 *     plain literals, always-fresh offsets, Huffman literal stream),
 *     entropy-only chunk (Huffman), stored chunk.
 *   - a block that does not shrink is emitted as a stored block
 *     (block-header flag), sidestepping the quantum size field.
 * Distances < 8 are unrepresentable in the plain offset coding
 * (ReadDistance minimum), so the parser only accepts dist >= 8.
 * Level -4..9 (the reference range) maps to search window sizes.
 */
#include "engine.h"
#include <stdlib.h>
#include <string.h>

static void kset_err(char *err, size_t errcap, const char *msg)
{
    if (err && errcap) {
        strncpy(err, msg, errcap - 1);
        err[errcap - 1] = '\0';
    }
}

/* ------------------------------------------------------------------ */
/* growable byte buffer                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *p;
    size_t len, cap;
} buf_t;

static int buf_reserve(buf_t *b, size_t extra)
{
    if (b->len + extra <= b->cap) return 1;
    {
        size_t nc = b->cap ? b->cap : 4096;
        uint8_t *np;
        while (nc < b->len + extra) nc *= 2;
        np = (uint8_t *)realloc(b->p, nc);
        if (!np) return 0;
        b->p = np;
        b->cap = nc;
        return 1;
    }
}
static int buf_put(buf_t *b, uint8_t v)
{
    if (!buf_reserve(b, 1)) return 0;
    b->p[b->len++] = v;
    return 1;
}
static int buf_putn(buf_t *b, const uint8_t *p, size_t n)
{
    if (!buf_reserve(b, n)) return 0;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return 1;
}
static void buf_free(buf_t *b)
{
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

/* ------------------------------------------------------------------ */
/* bit writers                                                         */
/* ------------------------------------------------------------------ */

/* MSB-first bit writer (Huffman tables): first bit -> bit7. */
typedef struct {
    buf_t b;
    uint32_t cur;
    int nbits;
} msbw_t;

static int msbw_put(msbw_t *w, uint32_t val, int n)
{
    int i;
    for (i = n - 1; i >= 0; i--) {
        w->cur = (w->cur << 1) | ((val >> i) & 1u);
        if (++w->nbits == 8) {
            if (!buf_put(&w->b, (uint8_t)w->cur)) return 0;
            w->cur = 0;
            w->nbits = 0;
        }
    }
    return 1;
}
static int msbw_flush(msbw_t *w)
{
    if (w->nbits) {
        if (!buf_put(&w->b, (uint8_t)(w->cur << (8 - w->nbits)))) return 0;
        w->cur = 0;
        w->nbits = 0;
    }
    return 1;
}

/* LSB-first bit lane (Huffman literal lanes): first bit -> bit0. */
typedef struct {
    buf_t b;
    int bitpos;
} lane_t;

static int lane_put(lane_t *l, int bit)
{
    if ((l->bitpos & 7) == 0) {
        if (!buf_put(&l->b, 0)) return 0;
    }
    if (bit) l->b.p[l->b.len - 1] |= (uint8_t)(1u << (l->bitpos & 7));
    l->bitpos++;
    return 1;
}
static int lane_put_code(lane_t *l, uint32_t code, int len)
{
    int i;
    for (i = len - 1; i >= 0; i--)
        if (!lane_put(l, (int)((code >> i) & 1u))) return 0;
    return 1;
}

/* MSB-first bit list for the two-ended varbits section. */
typedef struct {
    buf_t b;
    int bitpos;
} vbits_t;

static int vbits_put(vbits_t *v, uint32_t val, int n)
{
    int i;
    for (i = n - 1; i >= 0; i--) {
        int bit = (int)((val >> i) & 1u);
        if ((v->bitpos & 7) == 0) {
            if (!buf_put(&v->b, 0)) return 0;
        }
        if (bit) v->b.p[v->b.len - 1] |= (uint8_t)(1u << (7 - (v->bitpos & 7)));
        v->bitpos++;
    }
    return 1;
}
static int vbits_put_bit(vbits_t *v, int bit)
{
    return vbits_put(v, (uint32_t)bit, 1);
}

/* ------------------------------------------------------------------ */
/* length-limited Huffman (package-merge)                              */
/* ------------------------------------------------------------------ */

#define KH_MAXLEN 11
#define PM_NODE_CAP 8192

typedef struct {
    uint64_t w;
    int sym; /* >=0 leaf symbol index; -1 package */
    int l, r;
} pm_node_t;

static int pm_cmp(const pm_node_t *nodes, int a, int b)
{
    if (nodes[a].w != nodes[b].w) return nodes[a].w < nodes[b].w ? -1 : 1;
    return (a > b) - (a < b);
}

static int huff_lengths(const uint32_t freq[256], int maxlen, uint8_t out_len[256])
{
    int syms[256], n = 0, i, lvl;
    pm_node_t *nodes = NULL;
    int *cur = NULL, *leaf_list = NULL;
    int nnodes = 0, cur_n;

    memset(out_len, 0, 256 * sizeof(uint8_t));
    for (i = 0; i < 256; i++)
        if (freq[i]) syms[n++] = i;
    if (n < 0 || n > 256) return 0;
    if (n == 0) return 0;
    if (n == 1) {
        out_len[syms[0]] = 1;
        return 1;
    }
    nodes = (pm_node_t *)calloc(PM_NODE_CAP, sizeof(pm_node_t));
    cur = (int *)malloc(sizeof(int) * 1024);
    leaf_list = (int *)malloc(sizeof(int) * 1024);
    if (!nodes || !cur || !leaf_list) goto fail;

    for (i = 0; i < n; i++) {
        nodes[nnodes].w = freq[syms[i]];
        nodes[nnodes].sym = i;
        nodes[nnodes].l = nodes[nnodes].r = -1;
        leaf_list[nnodes] = nnodes;
        nnodes++;
    }
    {
        int a, b;
        for (a = 0; a < n; a++)
            for (b = a + 1; b < n; b++)
                if (pm_cmp(nodes, leaf_list[b], leaf_list[a]) < 0) {
                    int t = leaf_list[a]; leaf_list[a] = leaf_list[b]; leaf_list[b] = t;
                }
    }
    memcpy(cur, leaf_list, sizeof(int) * (size_t)n);
    cur_n = n;

    for (lvl = 0; lvl < maxlen - 1; lvl++) {
        int npkg = cur_n / 2, ci = 0, li = 0, out_n = 0, j;
        int pkg_ids[512];
        int merged[1024];
        if (nnodes + npkg > PM_NODE_CAP || cur_n > 1000) goto fail;
        for (j = 0; j < npkg; j++) {
            int a = cur[2 * j], b = cur[2 * j + 1];
            nodes[nnodes].w = nodes[a].w + nodes[b].w;
            nodes[nnodes].sym = -1;
            nodes[nnodes].l = a;
            nodes[nnodes].r = b;
            pkg_ids[j] = nnodes++;
        }
        while (ci < npkg && li < n) {
            if (pm_cmp(nodes, pkg_ids[ci], leaf_list[li]) <= 0)
                merged[out_n++] = pkg_ids[ci++];
            else
                merged[out_n++] = leaf_list[li++];
        }
        while (ci < npkg) merged[out_n++] = pkg_ids[ci++];
        while (li < n) merged[out_n++] = leaf_list[li++];
        memcpy(cur, merged, sizeof(int) * (size_t)out_n);
        cur_n = out_n;
    }
    {
        int take = 2 * n - 2;
        int stack[8192];
        if (take > cur_n) take = cur_n;
        for (i = 0; i < take; i++) {
            int sp = 0;
            stack[sp++] = cur[i];
            while (sp) {
                int nd = stack[--sp];
                if (nodes[nd].sym >= 0) {
                    out_len[syms[nodes[nd].sym]]++;
                } else {
                    if (sp + 2 > 8192) goto fail;
                    stack[sp++] = nodes[nd].l;
                    stack[sp++] = nodes[nd].r;
                }
            }
        }
    }
    free(nodes); free(cur); free(leaf_list);
    return 1;
fail:
    free(nodes); free(cur); free(leaf_list);
    return 0;
}

static void huff_canonical(const uint8_t lengths[256], uint32_t codes[256])
{
    int len, s;
    uint32_t code = 0;
    memset(codes, 0, 256 * sizeof(uint32_t));
    for (len = 1; len <= KH_MAXLEN; len++) {
        for (s = 0; s < 256; s++)
            if (lengths[s] == len) codes[s] = code++;
        code <<= 1;
    }
}

/* ------------------------------------------------------------------ */
/* substream encoders                                                  */
/* ------------------------------------------------------------------ */

static void put_be24(buf_t *b, uint32_t v)
{
    buf_put(b, (uint8_t)(v >> 16));
    buf_put(b, (uint8_t)(v >> 8));
    buf_put(b, (uint8_t)v);
}
static void put_le16(buf_t *b, uint16_t v)
{
    buf_put(b, (uint8_t)v);
    buf_put(b, (uint8_t)(v >> 8));
}

/* long-form substream header: byte0 = type<<4 | (dst-1)>>14, then
 * BE32(((dst-1)&0x3FFF)<<18 | payload_len). Requires dst_len in
 * [2, 0x40000] and payload_len < dst_len (decoder rejects otherwise). */
static int put_substream_header(buf_t *b, int chunk_type, size_t payload_len, size_t dst_len)
{
    uint32_t bits = (uint32_t)((((uint64_t)(dst_len - 1) & 0x3FFFu) << 18) |
                               (uint64_t)payload_len);
    if (!buf_put(b, (uint8_t)((chunk_type << 4) | (int)((dst_len - 1) >> 14)))) return 0;
    buf_put(b, (uint8_t)(bits >> 24));
    buf_put(b, (uint8_t)(bits >> 16));
    buf_put(b, (uint8_t)(bits >> 8));
    buf_put(b, (uint8_t)bits);
    return 1;
}

/* type-0 raw substream. len must be >= 1 and <= 0x3FFFF. */
static int raw_substream(buf_t *out, const uint8_t *data, size_t len)
{
    if (len == 0 || len > 0x3FFFFu) return 0;
    put_be24(out, (uint32_t)len);
    return buf_putn(out, data, len);
}

/* Huffman (Type12-type1) substream; old-sparse table. Fails (returns
 * 0) when the result would not be smaller than the input. */
static int huff_substream(buf_t *out, const uint8_t *data, size_t data_len)
{
    uint32_t freq[256];
    uint8_t lengths[256];
    uint32_t codes[256];
    int distinct = 0, maxlen = 0, i, s;
    msbw_t tw;
    lane_t la, lm, le;
    buf_t payload;
    int ok = 0;

    memset(freq, 0, sizeof(freq));
    memset(&tw, 0, sizeof(tw));
    memset(&la, 0, sizeof(la));
    memset(&lm, 0, sizeof(lm));
    memset(&le, 0, sizeof(le));
    memset(&payload, 0, sizeof(payload));

    for (i = 0; (size_t)i < data_len; i++) freq[data[i]]++;
    for (s = 0; s < 256; s++)
        if (freq[s]) distinct++;

    /* sparse num_symbols is an 8-bit nonzero field (256 unrepresentable);
     * single-symbol tables are avoided: powzix ooz rejects them outright
     * (its Type12 returns src-src_end, never == src_size), and the
     * reference corpus contains none. Callers fall back to raw/stored. */
    if (distinct == 256 || distinct == 1) goto done;

    if (!huff_lengths(freq, KH_MAXLEN, lengths)) goto done;
    for (s = 0; s < 256; s++)
        if (lengths[s] > maxlen) maxlen = lengths[s];
    huff_canonical(lengths, codes);

    {
        int clbits = 0;
        while ((1 << clbits) < maxlen) clbits++;
        if (clbits > 4) goto done;
        if (!msbw_put(&tw, 0, 1) || !msbw_put(&tw, 0, 1)) goto done;
        if (!msbw_put(&tw, (uint32_t)distinct, 8)) goto done;
        if (!msbw_put(&tw, (uint32_t)clbits, 3)) goto done;
        for (s = 0; s < 256; s++) {
            if (!lengths[s]) continue;
            if (!msbw_put(&tw, (uint32_t)s, 8)) goto done;
            if (!msbw_put(&tw, (uint32_t)(lengths[s] - 1), clbits)) goto done;
        }
        if (!msbw_flush(&tw)) goto done;
        if (!buf_putn(&payload, tw.b.p, tw.b.len)) goto done;
    }

    for (i = 0; (size_t)i < data_len; i++) {
        uint8_t sym = data[i];
        lane_t *lane = (i % 3 == 0) ? &la : (i % 3 == 1) ? &le : &lm;
        if (!lane_put_code(lane, codes[sym], lengths[sym])) goto done;
    }
    put_le16(&payload, (uint16_t)la.b.len);
    if (!buf_putn(&payload, la.b.p, la.b.len)) goto done;
    if (!buf_putn(&payload, lm.b.p, lm.b.len)) goto done;
    {
        size_t j;
        for (j = le.b.len; j > 0; j--)
            if (!buf_put(&payload, le.b.p[j - 1])) goto done;
    }
    if (payload.len + 5 >= data_len + 3) goto done; /* raw would win */
    if (!put_substream_header(out, 2, payload.len, data_len)) goto done;
    ok = buf_putn(out, payload.p, payload.len);

done:
    buf_free(&tw.b); buf_free(&la.b); buf_free(&lm.b); buf_free(&le.b);
    buf_free(&payload);
    return ok;
}

/* smallest substream for a byte string (len >= 1). */
static int best_substream(buf_t *out, const uint8_t *data, size_t len)
{
    size_t mark;
    if (len == 0) return 0;
    mark = out->len;
    if (huff_substream(out, data, len)) return 1;
    out->len = mark;
    return raw_substream(out, data, len);
}

/* ------------------------------------------------------------------ */
/* distance / length varbits encoders (inverses of the decoder reads)  */
/* ------------------------------------------------------------------ */

/* small-form ReadDistance only (window capped below large form). */
static int enc_distance(uint32_t d, uint32_t *v_out, uint32_t *bits_out, int *nbits_out)
{
    uint32_t x = d + 248u;
    uint32_t hi = x >> 4;
    int n = 0;
    if (hi < 16) return 0;
    while ((1u << (n + 1)) <= hi) n++;
    if (n < 4 || n > 18) return 0;
    *v_out = (uint32_t)(((n - 4) << 4) | (int)(x & 15u));
    *bits_out = hi - (1u << n);
    *nbits_out = n;
    return 1;
}

static int enc_readlength(vbits_t *v, uint32_t value)
{
    uint32_t w = value + 64u;
    int lz = 0, i;
    while ((1u << (lz + 7)) <= w) lz++;
    if (lz > 12) return 0;
    for (i = 0; i < lz; i++)
        if (!vbits_put_bit(v, 0)) return 0;
    if (!vbits_put_bit(v, 1)) return 0;
    return vbits_put(v, w - (1u << (lz + 6)), lz + 6);
}

static int enc_count_gamma(vbits_t *v, uint32_t count)
{
    uint32_t w = count + 1u;
    int lz = 0, i;
    while ((1u << (lz + 1)) <= w) lz++;
    for (i = 0; i < lz; i++)
        if (!vbits_put_bit(v, 0)) return 0;
    if (!vbits_put_bit(v, 1)) return 0;
    if (lz) return vbits_put(v, w - (1u << lz), lz);
    return 1;
}

/* ------------------------------------------------------------------ */
/* LZ chunk                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t litlen;
    uint32_t mlen;
    uint32_t dist;
} lzcmd_t;

typedef struct {
    const uint8_t *src;
    size_t src_len;
    int32_t *head;
    size_t window;
} lzctx_t;

static uint32_t hash4(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (v * 2654435761u) >> 16;
}

static void lz_insert(lzctx_t *lz, size_t pos)
{
    uint32_t h;
    int32_t cur;
    if (pos + 4 > lz->src_len) return;
    h = hash4(lz->src + pos) & 0xFFFFu;
    cur = lz->head[h];
    /* keep candidates at distance >= 8 (smaller distances are
     * unrepresentable in the plain offset coding); sparse insertion
     * also makes constant runs matchable at distance 8 */
    if (cur < 0 || pos - (size_t)cur >= 8)
        lz->head[h] = (int32_t)pos;
}

#define KENC_MAXMATCH 1024u

static int lz_chunk(lzctx_t *lz, size_t cs, size_t ce, const uint8_t *seed8, buf_t *out)
{
    buf_t lits, cmdsb, poffsb, plenb, region;
    lzcmd_t *cmds = NULL;
    size_t ncmd = 0, cmd_cap = 0;
    size_t pos = cs + (seed8 ? 8 : 0);
    size_t lit_start = pos;
    uint32_t *u32vals = NULL, *offbits = NULL;
    int *offnb = NULL;
    size_t nu32 = 0, u32_cap = 0;
    int force_idx = -1, force_is_lit = 0, ok = 0;
    size_t i;

    memset(&lits, 0, sizeof(lits));
    memset(&cmdsb, 0, sizeof(cmdsb));
    memset(&poffsb, 0, sizeof(poffsb));
    memset(&plenb, 0, sizeof(plenb));
    memset(&region, 0, sizeof(region));

    while (pos < ce) {
        size_t best_len = 0, best_dist = 0;
        /* first position of the chunk is always a literal: guarantees a
         * non-empty literal stream (a zero-length lit substream is not
         * reliably representable) */
        if (pos > cs + (seed8 ? 8 : 0) && pos + 4 <= lz->src_len) {
            int32_t cand = lz->head[hash4(lz->src + pos) & 0xFFFFu];
            if (cand >= 0 && (size_t)cand < pos) {
                size_t dist = pos - (size_t)cand;
                if (dist >= 8 && dist <= lz->window) {
                    size_t mlen = 0, maxlen = ce - pos;
                    if (maxlen > KENC_MAXMATCH) maxlen = KENC_MAXMATCH;
                    while (mlen < maxlen &&
                           lz->src[(size_t)cand + mlen] == lz->src[pos + mlen])
                        mlen++;
                    if (mlen >= 3) {
                        best_len = mlen;
                        best_dist = dist;
                    }
                }
            }
        }
        lz_insert(lz, pos);
        if (best_len >= 3) {
            size_t litlen = pos - lit_start;
            size_t q;
            if (!buf_putn(&lits, lz->src + lit_start, litlen)) goto done;
            if (ncmd == cmd_cap) {
                size_t nc = cmd_cap ? cmd_cap * 2 : 1024;
                lzcmd_t *np = (lzcmd_t *)realloc(cmds, nc * sizeof(lzcmd_t));
                if (!np) goto done;
                cmds = np;
                cmd_cap = nc;
            }
            cmds[ncmd].litlen = (uint32_t)litlen;
            cmds[ncmd].mlen = (uint32_t)best_len;
            cmds[ncmd].dist = (uint32_t)best_dist;
            ncmd++;
            for (q = pos + 1; q < pos + best_len; q++) lz_insert(lz, q);
            pos += best_len;
            lit_start = pos;
        } else {
            pos++;
        }
    }
    if (!buf_putn(&lits, lz->src + lit_start, ce - lit_start)) goto done;
    if (ncmd == 0 || lits.len == 0) goto done;

    for (i = 0; i < ncmd; i++) {
        if (cmds[i].litlen >= 3) { force_idx = (int)i; force_is_lit = 1; break; }
    }
    if (force_idx < 0) {
        for (i = 0; i < ncmd; i++) {
            if (cmds[i].mlen >= 17) { force_idx = (int)i; force_is_lit = 0; break; }
        }
    }
    if (force_idx < 0) goto done;

    offbits = (uint32_t *)malloc(ncmd * sizeof(uint32_t));
    offnb = (int *)malloc(ncmd * sizeof(int));
    if (!offbits || !offnb) goto done;

    /* pass 1: command/offset/length byte streams + u32 escape values */
    for (i = 0; i < ncmd; i++) {
        uint32_t litcode, matchcode, v, bits;
        int nb;
        if (cmds[i].litlen <= 2 && !(force_is_lit && (int)i == force_idx)) {
            litcode = cmds[i].litlen;
        } else {
            uint32_t packed = cmds[i].litlen - 3;
            litcode = 3;
            if (packed <= 254) {
                if (!buf_put(&plenb, (uint8_t)packed)) goto done;
            } else {
                if (!buf_put(&plenb, 255)) goto done;
                if (nu32 == u32_cap) {
                    size_t nc = u32_cap ? u32_cap * 2 : 64;
                    uint32_t *np = (uint32_t *)realloc(u32vals, nc * sizeof(uint32_t));
                    if (!np) goto done;
                    u32vals = np;
                    u32_cap = nc;
                }
                u32vals[nu32++] = packed - 255;
            }
        }
        if (cmds[i].mlen - 2 <= 14 && !(!force_is_lit && (int)i == force_idx)) {
            matchcode = cmds[i].mlen - 2;
        } else {
            uint32_t packed = cmds[i].mlen - 17;
            matchcode = 15;
            if (packed <= 254) {
                if (!buf_put(&plenb, (uint8_t)packed)) goto done;
            } else {
                if (!buf_put(&plenb, 255)) goto done;
                if (nu32 == u32_cap) {
                    size_t nc = u32_cap ? u32_cap * 2 : 64;
                    uint32_t *np = (uint32_t *)realloc(u32vals, nc * sizeof(uint32_t));
                    if (!np) goto done;
                    u32vals = np;
                    u32_cap = nc;
                }
                u32vals[nu32++] = packed - 255;
            }
        }
        if (!buf_put(&cmdsb, (uint8_t)(litcode | (matchcode << 2) | (3u << 6)))) goto done;
        if (!enc_distance(cmds[i].dist, &v, &bits, &nb)) goto done;
        if (!buf_put(&poffsb, (uint8_t)v)) goto done;
        offbits[i] = bits;
        offnb[i] = nb;
    }
    if (plenb.len == 0) goto done;
    if (nu32 > 512) goto done; /* decoder caps the u32 escape table at 512 */

    /* pass 2: two-ended varbits (gamma first on the backward lane) */
    {
        vbits_t vf, vb;
        size_t j;
        memset(&vf, 0, sizeof(vf));
        memset(&vb, 0, sizeof(vb));
        ok = 1;
        if (!enc_count_gamma(&vb, (uint32_t)nu32)) ok = 0;
        for (i = 0; ok && i < ncmd; i++) {
            if ((i & 1u) == 0) {
                if (!vbits_put(&vf, offbits[i], offnb[i])) ok = 0;
            } else {
                if (!vbits_put(&vb, offbits[i], offnb[i])) ok = 0;
            }
        }
        for (i = 0; ok && i < nu32; i++) {
            if (!enc_readlength((i & 1u) ? &vb : &vf, u32vals[i])) ok = 0;
        }
        if (ok) {
            if (seed8 && !buf_putn(&region, lz->src + cs, 8)) ok = 0;
            if (ok && !best_substream(&region, lits.p, lits.len)) ok = 0;
            if (ok && !raw_substream(&region, cmdsb.p, cmdsb.len)) ok = 0;
            if (ok && !raw_substream(&region, poffsb.p, poffsb.len)) ok = 0;
            if (ok && !raw_substream(&region, plenb.p, plenb.len)) ok = 0;
            if (ok && !buf_putn(&region, vf.b.p, vf.b.len)) ok = 0;
            for (j = vb.b.len; ok && j > 0; j--) {
                if (!buf_put(&region, vb.b.p[j - 1])) ok = 0;
            }
        }
        buf_free(&vf.b);
        buf_free(&vb.b);
        if (!ok) goto done;
    }

    if (region.len >= ce - cs) { ok = 0; goto done; } /* decoder demands src_used < dst */
    put_be24(out, (1u << 23) | (1u << 19) | (uint32_t)region.len);
    ok = buf_putn(out, region.p, region.len);

done:
    free(cmds);
    free(u32vals);
    free(offbits);
    free(offnb);
    buf_free(&lits); buf_free(&cmdsb); buf_free(&poffsb); buf_free(&plenb);
    buf_free(&region);
    return ok;
}

/* ------------------------------------------------------------------ */
/* chunk chooser + block assembly                                      */
/* ------------------------------------------------------------------ */

/* Entropy-only chunk: Huffman substream only. A raw (type-0) substream
 * must NOT be used at chunk level: reference-reader zero-copy aliases
 * it into the source buffer instead of copying to dst (powzix ooz
 * quirk; the corpus has no chunk-level raw substreams). Incompressible
 * data therefore takes the stored-chunk form in append_chunk. */
static int entropy_chunk(buf_t *out, const uint8_t *data, size_t len)
{
    if (len == 0 || len > 0x3FFFFu) return 0;
    return huff_substream(out, data, len);
}

static int stored_chunk(buf_t *out, const uint8_t *data, size_t len)
{
    put_be24(out, (1u << 23) | (uint32_t)len); /* mode 0 */
    return buf_putn(out, data, len);
}

static int append_chunk(buf_t *blk, lzctx_t *lz, size_t cs, size_t ce,
                        const uint8_t *seed8)
{
    buf_t cand_lz, cand_ent;
    size_t clen = ce - cs;
    buf_t *best = NULL;
    int ok;

    memset(&cand_lz, 0, sizeof(cand_lz));
    memset(&cand_ent, 0, sizeof(cand_ent));

    if (lz_chunk(lz, cs, ce, seed8, &cand_lz) && cand_lz.len > 0) best = &cand_lz;
    if (entropy_chunk(&cand_ent, lz->src + cs, clen) && cand_ent.len > 0 &&
        (!best || cand_ent.len < best->len))
        best = &cand_ent;

    if (best && best->len <= clen + 3) {
        ok = buf_putn(blk, best->p, best->len);
    } else {
        ok = stored_chunk(blk, lz->src + cs, clen);
    }
    buf_free(&cand_lz);
    buf_free(&cand_ent);
    return ok;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

int eng_kraken_compress(const uint8_t *src, size_t src_len,
                        uint8_t *dst, size_t dst_cap, size_t *dst_len,
                        int level, char *err, size_t errcap)
{
    lzctx_t lz;
    buf_t blk;
    size_t off = 0;
    int global_first = 1;

    if (!src && src_len) {
        kset_err(err, errcap, "kraken: null source");
        return 0;
    }
    if (!dst || dst_cap < 2) {
        kset_err(err, errcap, "kraken: output buffer too small");
        return 0;
    }
    if (src_len > 0x7FFFFFFFu) {
        kset_err(err, errcap, "kraken: input too large");
        return 0;
    }
    /* level clamp (R18 audit): silent clamp to the reference
     * range -4..9; level affects ONLY the LZ search window
     * (tiers below). Max window 0x400000 stays inside the
     * small-form distance range enc_distance emits (n<=18,
     * matching the decoder's small-form n<=18); the large-form
     * (v>=0xF0) distance space is never produced. */
    if (level < -4) level = -4;
    if (level > 9) level = 9;

    lz.src = src;
    lz.src_len = src_len;
    lz.head = (int32_t *)malloc(65536 * sizeof(int32_t));
    if (!lz.head) {
        kset_err(err, errcap, "kraken: out of memory");
        return 0;
    }
    {
        int i;
        for (i = 0; i < 65536; i++) lz.head[i] = -1;
    }
    lz.window = level < 0 ? 0x10000u
              : level < 3 ? 0x40000u
              : level < 6 ? 0x100000u
                          : 0x400000u;

    memset(&blk, 0, sizeof(blk));
    {
        size_t total = 0;
        while (off < src_len) {
            size_t blk_size = src_len - off;
            size_t need;
            int cok = 0;

            if (blk_size > 0x40000u) blk_size = 0x40000u;
            blk.len = 0;

            if (blk_size >= 64) {
                size_t coff = off, cend = off + blk_size;
                cok = 1;
                while (coff < cend) {
                    size_t cchunk_end = coff + 0x20000u;
                    const uint8_t *seed8 = NULL;
                    if (cchunk_end > cend) cchunk_end = cend;
                    if (global_first && coff == 0) seed8 = src + coff;
                    if (coff == 0) global_first = 0;
                    if (!append_chunk(&blk, &lz, coff, cchunk_end, seed8)) cok = 0;
                    coff = cchunk_end;
                    if (!cok) break;
                }
            }

            if (cok && blk.len < blk_size) {
                /* compressible block: block header + quantum header */
                need = 2 + 3 + blk.len;
                if (need > dst_cap - total) {
                    free(lz.head);
                    buf_free(&blk);
                    kset_err(err, errcap, "kraken: output buffer too small");
                    return 0;
                }
                dst[total++] = 0x0C;
                dst[total++] = 0x06;
                dst[total++] = (uint8_t)((blk.len - 1) >> 16);
                dst[total++] = (uint8_t)((blk.len - 1) >> 8);
                dst[total++] = (uint8_t)(blk.len - 1);
                memcpy(dst + total, blk.p, blk.len);
                total += blk.len;
            } else {
                /* stored block: raw bytes, no quantum header */
                need = 2 + blk_size;
                if (need > dst_cap - total) {
                    free(lz.head);
                    buf_free(&blk);
                    kset_err(err, errcap, "kraken: output buffer too small");
                    return 0;
                }
                dst[total++] = 0x4C;
                dst[total++] = 0x06;
                memcpy(dst + total, src + off, blk_size);
                total += blk_size;
            }
            off += blk_size;
        }
        if (dst_len) *dst_len = total;
    }

    free(lz.head);
    buf_free(&blk);
    return 1;
}
