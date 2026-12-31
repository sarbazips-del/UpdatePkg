/*
 * engine.h — موتورهای واقعی ONIX HUB (نسخه‌ی بازسازی‌شده)
 *
 * همه‌ی این ماژول‌ها واقعاً پیاده‌سازی و آزموده شده‌اند:
 *   zip.c   — فهرست/استخراج/ساخت ZIP (miniz — MIT)
 *   rar.c   — فهرست/استخراج RAR با dmc_unrar (GPLv2) — RAR 2.9/3.x/5.x
 *   exfat.c — ساخت ایمیج exFAT از پوشه + خواندن/استخراج از ایمیج exFAT
 *   pack.c  — بسته‌بندی LZ4 (ONIXLZP1) و ZSTD (ONIXZSP1) — فشرده‌سازی واقعی
 *   pkg.c   — بازرسی/استخراج/ساخت PKG دیباگ PS5 (فرمت FIH/CNT/PFS — clean-room
 *              بر اساس سند PS5-PKG-FORMAT-SPEC.md، با SHA3-256 و AES-XTS و Merkle)
 *   sha3.c  — SHA3-256 (Keccak) برای EKPFS و digestهای PKG
 *   kraken.c — دیکامپرسر Oodle Kraken (فاز ۱: پیاده‌سازی‌شده، Update 6)
 */
#ifndef ONIX_ENGINE_H
#define ONIX_ENGINE_H

#include <stdint.h>
#include <stddef.h>

/* Progress callback: return 1 to continue, 0 to abort the operation
 * (the engine then stops promptly and fails with err="cancelled"). */
typedef int (*eng_progress_cb)(uint64_t done, uint64_t total, const char *stage, void *u);

/* ---------- sha3.c ---------- */
void sha3_256(const void *data, size_t len, uint8_t out[32]);
void sha256_hash(const void *data, size_t len, uint8_t out[32]);   /* SHA-256 (FIPS 180-4) */
typedef struct { uint64_t st[25]; uint32_t pos; } sha3_ctx;
void sha3_init(sha3_ctx *c);
void sha3_update(sha3_ctx *c, const void *data, size_t len);
void sha3_final(sha3_ctx *c, uint8_t out[32]);

/* ---------- zip.c ---------- */
int eng_zip_list_json(const char *path, char *buf, size_t cap);
int eng_zip_extract(const char *zip_path, const char *dst_dir, char *err, size_t errcap);
int eng_zip_extract_cb(const char *zip_path, const char *dst_dir, eng_progress_cb cb, void *u,
                       char *err, size_t errcap);
int eng_zip_create(const char *src_dir, const char *zip_path, char *err, size_t errcap);
int eng_zip_create_lvl(const char *src_dir, const char *zip_path, int level,
                       char *err, size_t errcap);   /* level: MZ_DEFAULT یا 0..9 */
int eng_zip_create_lvl_cb(const char *src_dir, const char *zip_path, int level,
                          eng_progress_cb cb, void *u, char *err, size_t errcap);
int eng_zip_verify(const char *zip_path, char *err, size_t errcap);  /* CRC بازخوانی */
int eng_zip_create_list(const char *base_dir, const char *names_nl,
                        const char *zip_path, char *err, size_t errcap);
int eng_zip_create_list_cb(const char *base_dir, const char *names_nl,
                           const char *zip_path, eng_progress_cb cb, void *u,
                           char *err, size_t errcap);

/* ---------- rar.c ---------- */
int eng_rar_list_json(const char *path, char *buf, size_t cap);
int eng_rar_extract(const char *rar_path, const char *dst_dir, char *err, size_t errcap);
int eng_rar_extract_cb(const char *rar_path, const char *dst_dir, eng_progress_cb cb, void *u,
                       char *err, size_t errcap);
int eng_rar_create_store(const char *src_dir, const char *rar_path,
                         char *err, size_t errcap);  /* RAR5 store-only create */

/* ---------- exfat.c ---------- */
int eng_exfat_build(const char *src_dir, const char *img_path, const char *label,
                    eng_progress_cb cb, void *u, char *err, size_t errcap);
int eng_exfat_list_json(const char *img_path, const char *inner_dir, char *buf, size_t cap);
int eng_exfat_extract(const char *img_path, const char *inner, const char *dst_path,
                      char *err, size_t errcap);
int eng_exfat_probe(const char *img_path);
int eng_exfat_extract_tree(const char *img_path, const char *dst_dir,
                           eng_progress_cb cb, void *u, char *err, size_t errcap);

/* ---------- pack.c (LZ4/ZSTD) ---------- */
typedef enum { ENG_PACK_LZ4, ENG_PACK_ZSTD } eng_pack_kind;
int eng_pack_dir(const char *src_dir, const char *dst_dir, eng_pack_kind kind, int level,
                 eng_progress_cb cb, void *u, char *err, size_t errcap);
int eng_unpack_dir(const char *src_dir, const char *dst_dir,
                   eng_progress_cb cb, void *u, char *err, size_t errcap);
int eng_pack_detect(const char *dir);   /* 0=none 1=LZ4 2=ZSTD */
int eng_pack_verify(const char *dir, char *err, size_t errcap);
int eng_pack_stats(const char *dir, uint64_t *files, uint64_t *frames,
                     uint64_t *observed, uint64_t *bytes);  /* رمزگشایی همه‌ی frameها */

/* ---------- pkg.c ---------- */
typedef struct {
    int  valid;
    int  encrypted;
    uint64_t pfs_off, pfs_size, cnt_off, cnt_size;
    char content_id[48];
    char title_id[16];
    char title_name[128];
    char content_version[16];
    char default_lang[16];   /* localizedParameters.defaultLanguage از param.json */
    int  entry_count;
} eng_pkg_info;
int eng_pkg_inspect(const char *pkg_path, eng_pkg_info *out, char *err, size_t errcap);
int eng_pkg_list_json(const char *pkg_path, char *buf, size_t cap);
int eng_pkg_extract(const char *pkg_path, const char *dst_dir, const char *passcode,
                    eng_progress_cb cb, void *u, char *err, size_t errcap);
int eng_pkg_build(const char *src_dir, const char *out_path, const char *content_id,
                  const char *passcode, eng_progress_cb cb, void *u,
                  char *err, size_t errcap);
/* آمار آخرین build (برای پیام‌های مرحله‌ای CLI: file mappings / excluded) */
uint64_t eng_pkg_last_maps(void);   /* تعداد فایل‌های نگاشت‌شده */
uint64_t eng_pkg_last_dirs(void);   /* تعداد پوشه‌ها */
int      eng_pkg_last_excl(void);   /* استثناها — scan_dir استثنایی ندارد → 0 */

/* ---------- aes_xts.c ---------- */
void aes_xts_encrypt(const uint8_t key1[16], const uint8_t key2[16], uint64_t sector,
                     uint8_t *data, size_t len);
void aes_xts_decrypt(const uint8_t key1[16], const uint8_t key2[16], uint64_t sector,
                     uint8_t *data, size_t len);

/* ---------- kraken.c (decoder; see docs/KRAKEN_FORMAT_NOTES.md Updates 6-7) ---------- */
int eng_kraken_decompress(const uint8_t *src, size_t src_len,
                          uint8_t *dst, size_t dst_cap, size_t dst_len,
                          char *err, size_t errcap);

/* ---------- kraken_enc.c (encoder, bare stream: no u32 wrapper) ---------- */
int eng_kraken_compress(const uint8_t *src, size_t src_len,
                        uint8_t *dst, size_t dst_cap, size_t *dst_len,
                        int level, char *err, size_t errcap);

/* ---------- Onix Kraken (reference's own codec, embedded mod-b) ----------
 * The reference engine embeds two SCE modules in its .rodata
 * (docs/EMBEDDED_MODULES.md, tools/extract_embedded.py); mod-b
 * ("ampr-emu-ng 0.4.0") contains the reference author's own Kraken
 * codec. Its framing layers were disassembly-verified in the parallel
 * Z.ai session (PR #16) and are implemented below with the reference's
 * exact diagnostics. The entropy layer (Huffman split + bit reader +
 * offset/length streams) is mapped to mod-b functions but not yet
 * reconstructed — the type-2 validator stops honestly there. The
 * official Oodle codec above is a separate, complete implementation.
 */

/* Onix Kraken — block classifier (mod-b ref VA 0x75d00): dst_len in
 * [1,0x40000]; sparse (chunk_span==0) only with half_span==0 && flags==0;
 * chunk_span in [half_span,0x80000]; odd-half rule for single-half dst. */
int eng_kraken_onix_classify(size_t dst_len, size_t chunk_span, size_t half_span,
                             size_t flags, size_t *half_len, char *err, size_t errcap);

/* Onix Kraken — half-payload header (mod-b ref VA 0x75ed0):
 * 8-byte seed, H0 excess header (1/2-byte forms), overrun guards. */
typedef struct {
    uint8_t  seed[8];    /* first 8 output bytes (when has_seed) */
    unsigned excess_len; /* excess stream length in bytes */
    size_t   hdr_len;    /* header bytes consumed */
} eng_kraken_onix_hdr;
int eng_kraken_onix_blockhdr(const uint8_t *span, size_t span_len, int has_seed,
                             eng_kraken_onix_hdr *out, char *err, size_t errcap);

/* Onix Kraken — array header (mod-b ref VA 0x77d30): type 0 raw
 * (2/3-byte forms), type 2 entropy (full builder validation). */
int eng_kraken_onix_arrayhdr(const uint8_t *span, size_t span_len, size_t pos,
                             size_t half_len, size_t *consumed, size_t *size_out,
                             int *is_entropy, char *err, size_t errcap);

/* Onix Kraken — Huffman table builder + stream split (mod-b refs
 * 0x79090 / 0x7aa80), fully reconstructed (Update 16). Bit7 of the
 * first byte -> "unsupported Huffman table form"; bit6 selects the
 * PAIRS form (count8: 0 empty, 1 single-symbol with an exactly
 * 3-byte table that memsets dst, >1 (sym,len-code) records, len =
 * code+1 <= 11) or the RUNS form (2-bit class + flag, Exp-Golomb
 * skip/run groups, implicit symbols 0..255, delta-coded lengths
 * under an adaptive predictor). Canonical Kraft checks
 * ("incomplete"/"oversubscribed Huffman code") precede the split
 * decode (u16LE A-length; readers A-forward / B-backward /
 * B-forward round-robin; "Huffman streams do not meet"). dst==NULL
 * validates without writing. */
int eng_kraken_onix_huffbuild(const uint8_t *src, size_t len, size_t out_len,
                              uint8_t *dst, char *err, size_t errcap);

/* Onix Kraken — bit reader state shared by the half-decoder streams
 * (mod-b refs 0x780b0 / 0x78620): MSB-first bit order; dir=0 reads
 * bytes forward from `start`, dir=1 backward from `start` (first
 * bit = MSB of src[start-1]). `bits` counts consumed bits. */
typedef struct {
    const uint8_t *src;
    size_t len;
    size_t start;
    size_t bits;
    uint8_t dir;
} eng_kraken_onix_br;

/* Onix Kraken — length stream (mod-b ref 0x780b0), one length per
 * call: byte b<0xFF -> b+3+base; b==0xFF escapes to an
 * Exp-Golomb-style read on alternating embedded readers (selected
 * by the old escape-counter parity: even -> rd[0], odd -> rd[1]):
 * z leading zeros (z>=13 -> "kraken: bad
 * length code"), value = (1<<(z+6))+info(z+6 bits)+0xC2+base.
 * pos past the array -> "kraken: length missing". Callers pass
 * base 0 (literal lengths) or 14 (match lengths). */
typedef struct {
    const uint8_t *src;
    size_t len;
    size_t pos;
    size_t escapes;
    eng_kraken_onix_br rd[2];
} eng_kraken_onix_lenctx;
int eng_kraken_onix_lenstream(eng_kraken_onix_lenctx *ctx, size_t pos, size_t base,
                              size_t *out_len, size_t *out_pos, char *err, size_t errcap);

/* Onix Kraken — offset stream (mod-b ref 0x78620): decodes up to 64
 * offsets per call into the ctx ring; each entry's code byte picks
 * a bit count read from alternating readers (entry parity).
 * dir==0: n=(b>>4)+4, off=(b&15)+(((1<<n)|info)<<4)-0xF8,
 * b>0xEF -> "kraken: offset beyond a block".
 * dir!=0: n=b>>3, off=(((b&7)+8)<<n|info)-8,
 * b>0xD7 -> "kraken: bad offset code".
 * When none remain: ring[0]=0xFFFFFFFF, finished=1 (done state). */
typedef struct {
    uint32_t offsets[64];
    const uint8_t *codebuf;
    size_t total;      /* offsets to decode in all */
    size_t done;       /* decoded so far */
    size_t scratch;    /* ctx+0x118 mirror (zeroed on exit) */
    size_t last_batch; /* ctx+0x120 */
    eng_kraken_onix_br rd[2];
    uint8_t dir;       /* ctx+0x1b8 variant selector */
    uint8_t finished;  /* ctx+0x1b9 */
} eng_kraken_onix_offctx;
int eng_kraken_onix_offstream(eng_kraken_onix_offctx *ctx, char *err, size_t errcap);

/* Onix Kraken — half decoder (mod-b ref 0x75ed0): decodes one half
 * (<=128KiB) of a block into dst[dst_off .. dst_off+half_len).
 * dst_end is the absolute end offset (bounds checks compare
 * against it). excess_mode!=0: 8-byte seed on the first half
 * (dst_off==0), 1/2-byte excess header, then four arrays —
 * literals, commands, offset codes, lengths — bounded by
 * span_len-excess (the excess bitstream trailer is consumed from
 * both ends by the length-stream escape readers; offset-stream
 * readers partition the gap after the last array header). flagB
 * selects delta literals (each byte added to the output byte
 * prev_offset back; prev_offset starts at 8 and tracks the last
 * match offset). excess_mode==0: span==half_len is a raw copy;
 * otherwise a single array (entropy decodes straight into dst;
 * consumed must equal span_len and decoded size half_len — R17).
 * Status (R19 audit): engine-level only; no caller in the
 * unpack/install path yet. scratch layout (excess mode):
 * [0,0x20000) literals+commands, [0x20000,0x38000) offset codes +
 * lengths; the Huffman builder's work buffers are internal.
 * Divergences: the reference asserts (0x7b738/0x7b746) on dst
 * overrun / resolve bounds in the excess_mode==0 path; the port
 * returns "kraken: half overruns the block" instead. Delta reads
 * before the half start yield 0 (the reference reads the previous
 * half's tail when dst_off>0 — matched via the signed index when
 * the caller's buffer covers it, 0 only below byte 0). */
int eng_kraken_onix_halfdecode(const uint8_t *src, size_t span_len,
                               uint8_t *dst, size_t dst_end, size_t dst_off,
                               size_t half_len, int excess_mode, int flagB,
                               uint8_t *scratch, size_t scratch_cap,
                               char *err, size_t errcap);

/* Onix Kraken — block decoder (mod-b ref 0x75d00 with real decode):
 * dst_len in [1,0x40000] else "a block of this length is not a
 * Kraken block"; sparse (chunk_span==0) requires half_span==0 &&
 * flags==0 else "a block stored in no bytes is not a sparse
 * block", and zero-fills dst; chunk_span in [half_span,0x80000]
 * else "a block's stored span is not a Kraken block". Decodes
 * half#1 (excess=(flags&2)>>1, flagB=flags&1), then half#2 at
 * dst_off=0x20000 when dst_len>0x20000 (excess=(flags>=0x10),
 * flagB=(flags>>3)&1); for single-half blocks chunk_span must
 * equal half_span, checked after half#1 ("kraken: unexpected odd
 * half"). scratch is forwarded to the half decoder.
 * Status (R19 audit): engine-level only — grep-verified zero
 * callers outside kraken.c/tests; wiring needs the PKG
 * descriptor filler (main-ELF AMPR volume code, untraced) to
 * supply chunk_span/half_span/flags/dst_len per block. */
int eng_kraken_onix_blockdecode(const uint8_t *src, size_t chunk_span,
                                size_t half_span, size_t flags,
                                uint8_t *dst, size_t dst_len,
                                uint8_t *scratch, size_t scratch_cap,
                                char *err, size_t errcap);


/* ---------- ampr.c ----------
 * اعتبارسنج‌های خانواده‌ی فرمت AMPR (تحلیل اول‌شخص 2026-12-31،
 * docs/AMPR_FORMATS.md) — پنج جادو، همه با دیس‌اسمبلی هم‌زمانِ
 * writer و reader در باینری‌های مرجع تأیید شده‌اند:
 *   AMPRCMD1 حلقه‌ی لاگ فرمان (mod-a)، AMPRPAK4 هدر بسته‌ی pack،
 *   AMPRDAT3 هدر فایل داده، AMPRZDT1 هدر حجم zstd («D» نه «S» —
 *   پیش‌تر اشتباه خوانده شده بود)، AMPRIDX3 ایندکس مسیر با دو
 *   گویش (موتور بیرونی: درج خطی؛ mod-a: زنجیره‌ای).
 * قرارداد:‏ ۱=موفق، ۰=خطا؛ پیام خطا در err (تا errcap بایت).
 */
int eng_ampr_cmd1_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap);
int eng_ampr_pak4_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap);
int eng_ampr_dat3_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap);
int eng_ampr_zdt1_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap);
int eng_ampr_idx3_validate(const uint8_t *buf, size_t len,
                           char *err, size_t errcap);

/* هش مسیرِ ایندکس — FNV-1a-64 با تاش حروف (seed 0x14650FB0739D0383،
 * prime 0x100000001B3)؛ fold_backslash برای گویش mod-a که «\» را هم
 * به «/» تاش می‌کند (موتور بیرونی تاش نمی‌کند). */
uint64_t eng_ampr_path_hash(const char *path, int fold_backslash);

/* Onix Kraken — chunkword entry (mod-b orchestrator 0x52150 ->
 * classifier 0x75d00 call setup, R6/R7): the reference derives
 * half_span = chunkword & 0x7FFFF and flags = (chunkword >> 19)
 * & 0x1F immediately before calling the classifier, with
 * chunk_span and dst_len carried in the chunk descriptor (dst_len
 * is 0x40000 when descriptor byte+0x13 bit4 is set, else the
 * descriptor dword at +0x0c — that selection stays the caller's;
 * R23-25: the filler is game-side libSceAmpr volume code (the hub
 * only extracts the embedded module; no descriptor writer exists
 * in onix-hub.elf — see kraken.c chunkword entry).).
 * This entry mirrors the derivation exactly and forwards to
 * eng_kraken_onix_blockdecode. Status: engine-level entry;
 * product wiring via eng_kraken_onix_unpack (kraken.c, R26). */
int eng_kraken_onix_chunkword_decode(const uint8_t *src, size_t chunk_span,
                                     uint32_t chunkword, size_t dst_len,
                                     uint8_t *dst,
                                     uint8_t *scratch, size_t scratch_cap,
                                     char *err, size_t errcap);

/* Onix Kraken — product-level block unpack (R26-28 wiring,
 * implemented in kraken.c next to the engine entry): mirrors the reference engine
 * boundary — the caller supplies the descriptor fields
 * (chunk_span == src_len, chunkword, dst_len) exactly as
 * game-side libSceAmpr volume code hands them to the embedded
 * engine (R23-25). Scratch (0x38000) is allocated internally.
 * This does NOT parse PKG/volume metadata itself: extracting
 * chunkword/chunk_span/dst_len from a PKG remains the caller's
 * job, as in the real system. Returns 1 on success. */
int eng_kraken_onix_unpack(const uint8_t *src, size_t src_len,
                           uint32_t chunkword, size_t dst_len,
                           uint8_t *dst, size_t dst_cap,
                           char *err, size_t errcap);

#endif
