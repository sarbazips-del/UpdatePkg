/*
 * kraken.c — Oodle Kraken decompressor (Phase 1 scaffold)
 *
 * STATUS: NOT YET IMPLEMENTED. This file currently validates its inputs
 * and fails honestly; it never reports success for a stream it did not
 * fully decode. The format reconstruction is documented in
 * docs/KRAKEN_FORMAT_NOTES.md (proven facts: block/half structure,
 * 8-byte literal "seed" per block, entropy-coded literal/length/offset
 * arrays, corpus + oracle hashes). The block-body decoder lands here
 * once the bit-exact format is pinned against the oracle corpus.
 *
 * API contract (matches the engine conventions in engine.h):
 *   eng_kraken_decompress(src, src_len, dst, dst_cap, dst_len, err, errcap)
 *     src      : raw Kraken stream (SDK-style, NO testdata u32 size prefix;
 *                the caller supplies the expected decompressed size)
 *     dst_cap  : size of dst buffer; decoding must fill exactly dst_len
 *     returns  : 1 = fully decoded, dst_len bytes valid in dst
 *                0 = failure, err[] describes why (never partial-success)
 *
 * Framing (proven): a stream is a sequence of independent blocks; each
 * block decompresses to at most BLOCK_MAX bytes and starts (for full
 * compressed blocks) with an 8-byte header region followed by 8 raw
 * seed literals. Blocks must be consumed exactly: trailing garbage or
 * a short final block is an error, mirroring the reference decoder's
 * diagnostics ("chunk too short", "trailing literals do not fill the
 * half", ...).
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
    /* TODO(phase-1): block loop — decode header, seed, entropy arrays
     * (literals / lengths / offsets / excess), LZ-copy with window
     * checks. Until the bit-exact format is verified against the
     * oracle corpus in docs/KRAKEN_FORMAT_NOTES.md, fail honestly. */
    (void)dst;
    set_err(err, errcap,
            "kraken: decoder not yet implemented (see docs/KRAKEN_FORMAT_NOTES.md)");
    return 0;
}
