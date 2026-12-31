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
 *   kraken.c — دیکامپرسر Oodle Kraken (فاز ۱: اسکلت صادقانه؛ فرمت در docs/KRAKEN_FORMAT_NOTES.md)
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

/* ---------- kraken.c ----------
 * دو کدک Kraken در مرجع وجود دارد (تحلیل اول‌شخص 2026-12-31،
 * docs/EMBEDDED_MODULES.md):
 *   1) Oodle Kraken رسمی (کدک PKG/PFS ریتیل) — هنوز بازتولید نشده؛
 *      eng_kraken_decompress صادقانه شکست می‌خورد.
 *   2) «Onix Kraken» — کدک اختصاصی خود مرجع (PKGB_SDK_META=kraken)،
 *      پیاده‌شده در ماژول جاسازی‌شده‌ی ampr-emu-ng داخل .rodata‌ی
 *      موتور مرجع. لایه‌های framing آن با دیس‌اسمبلی تأیید و در
 *      kraken.c به‌صورت اعتبارسنج با همین پیام‌های خطای مرجع
 *      پیاده شده‌اند؛ لایه‌ی entropy هنوز بازتولید نشده است.
 */
int eng_kraken_decompress(const uint8_t *src, size_t src_len,
                          uint8_t *dst, size_t dst_cap, size_t dst_len,
                          char *err, size_t errcap);

/* Onix Kraken — طبقه‌بند بلوک (ref VA 0x75d00): dst_len باید در
 * [1,0x40000] باشد؛ chunk_span در [half_span,0x80000]؛ سپان صفر فقط
 * برای نیمه‌ی all-zero (sparse) مجاز است؛ نیمه‌ها 0x20000. */
int eng_kraken_onix_classify(size_t dst_len, size_t chunk_span, size_t half_span,
                             size_t *half_len, char *err, size_t errcap);

/* Onix Kraken — هدر نیمه‌بلوک (ref VA 0x75ed0): seed هشت‌بایتی،
 * بایت H0 (excess = H0&0x3F یا +b1<<5)، و گارد سرریز excess. */
typedef struct {
    uint8_t  seed[8];    /* ۸ بایت اول خروجی (وقتی has_seed) */
    unsigned excess_len; /* طول استریم excess */
    size_t   hdr_len;    /* بایت مصرفی هدر (۸+۱ یا ۸+۲ با seed؛ ۱/۲ بدون آن) */
} eng_kraken_onix_hdr;
int eng_kraken_onix_blockhdr(const uint8_t *span, size_t span_len, int has_seed,
                             eng_kraken_onix_hdr *out, char *err, size_t errcap);

/* Onix Kraken — هدر آرایه (ref VA 0x77d30): نوع 0 خام (۲ فرم) و
 * نوع ۲ entropy (جفت ۱۸بیتی + جدول Huffman). برای نوع ۲ هنوز
 * صادقانه شکست می‌خورد (جدول بازتولید نشده). */
int eng_kraken_onix_arrayhdr(const uint8_t *span, size_t span_len, size_t pos,
                             size_t half_len, size_t *consumed, size_t *size_out,
                             int *is_entropy, char *err, size_t errcap);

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

#endif
