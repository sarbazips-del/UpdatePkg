/*
 * pack.c — بسته‌بندی واقعی LZ4 و ZSTD برای پوشه‌های بازی
 *
 * فرمت ظرف (مستند و رفت‌وبرگشت‌پذیر):
 *   پوشه‌ی خروجی شامل ampr_assets.index (فهرست) + فایل‌های .pak است.
 *   index: جادوی "ONIXLZP1" (LZ4) یا "ONIXZSP1" (ZSTD)؛ سپس تعداد فایل‌ها؛
 *   برای هر فایل: مسیر (u16 len + bytes) + اندازه‌ی اصلی (u64) + آفست در pak (u64).
 *   pak: قاب‌های فشرده‌ی پیاپی (LZ4 frame / ZSTD frame) — هر فایل یک frame.
 *   هر دو کتابخانه، رسمی و متن‌بازند: lz4 (BSD-2) و zstd (BSD/GPLv2).
 *   (قالب AMPR اختصاصیِ اصلی به‌دلیل نبود سورس، عیناً بازتولید نشده — این فرمت
 *    جایگزینِ مستند و کامل است و با unpack خودمان صددرصد رفت‌وبرگشت می‌شود.)
 */
#include "engine.h"
#include "../onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include "lz4/lz4.h"
#include "lz4/lz4hc.h"
#include "zstd/zstd.h"

#define IDX_LZ4  "ONIXLZP1"
#define IDX_ZSTD "ONIXZSP1"
#define PAK_NAME "ampr_assets-vol00.pak"
#define IDX_NAME "ampr_assets.index"

typedef struct {
    char rel[1024];
    uint64_t size;
} pfile;

static pfile *g_files = NULL;
static int g_nfiles = 0, g_cap = 0;
static uint64_t g_total = 0;

static void collect(const char *base, const char *rel)
{
    char full[2048];
    if (rel[0]) snprintf(full, sizeof(full), "%s/%s", base, rel);
    else snprintf(full, sizeof(full), "%s", base);
    DIR *d = opendir(full);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char rel2[2048];
        if (rel[0]) snprintf(rel2, sizeof(rel2), "%s/%s", rel, de->d_name);
        else snprintf(rel2, sizeof(rel2), "%s", de->d_name);
        char full2[2048];
        snprintf(full2, sizeof(full2), "%s/%s", base, rel2);
        struct stat st;
        if (stat(full2, &st) != 0) continue;
        if (!rel[0] && !strcmp(de->d_name, "sce_sys")) continue;  /* sce_sys خام می‌ماند */
        if (S_ISDIR(st.st_mode)) {
            collect(base, rel2);
        } else {
            if (g_nfiles == g_cap) {
                g_cap = g_cap ? g_cap * 2 : 256;
                g_files = (pfile *)realloc(g_files, (size_t)g_cap * sizeof(pfile));
            }
            snprintf(g_files[g_nfiles].rel, sizeof(g_files[g_nfiles].rel), "%s", rel2);
            g_files[g_nfiles].size = (uint64_t)st.st_size;
            g_total += (uint64_t)st.st_size;
            g_nfiles++;
        }
    }
    closedir(d);
}

static void w16f(FILE *f, uint16_t v) { fputc(v & 0xff, f); fputc(v >> 8, f); }
static void w64f(FILE *f, uint64_t v) { for (int i = 0; i < 8; i++) fputc((int)(v >> (8*i)) & 0xff, f); }
static uint16_t r16f(FILE *f) { int a = fgetc(f), b = fgetc(f); return (uint16_t)(a | (b << 8)); }
static uint64_t r64f(FILE *f) { uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)fgetc(f) << (8*i); return v; }

static void copy_tree(const char *src, const char *dst);  /* forward */

int eng_pack_dir(const char *src_dir, const char *dst_dir, eng_pack_kind kind, int level,
                 eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    g_files = NULL; g_nfiles = 0; g_cap = 0; g_total = 0;
    collect(src_dir, "");
    if (!g_nfiles) { free(g_files); snprintf(err, errcap, "source folder is empty or unreadable"); return 0; }
    onix_mkdirs(dst_dir);
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }

    char idx_path[2048], pak_path[2048];
    snprintf(idx_path, sizeof(idx_path), "%s/%s", dst_dir, IDX_NAME);
    snprintf(pak_path, sizeof(pak_path), "%s/%s", dst_dir, PAK_NAME);
    FILE *pak = fopen(pak_path, "wb");
    if (!pak) { free(g_files); snprintf(err, errcap, "cannot create pak file"); return 0; }

    uint64_t *offs = (uint64_t *)calloc((size_t)g_nfiles, 8);
    uint64_t done = 0;
    uint64_t pak_off = 0;
    int ok = 1;
    int aborted = 0;
    for (int i = 0; i < g_nfiles && ok; i++) {
        char full[2048];
        snprintf(full, sizeof(full), "%s/%s", src_dir, g_files[i].rel);
        FILE *src = fopen(full, "rb");
        if (!src) { ok = 0; break; }
        size_t sz = (size_t)g_files[i].size;
        uint8_t *in = (uint8_t *)malloc(sz ? sz : 1);
        if (sz && fread(in, 1, sz, src) != sz) { fclose(src); free(in); ok = 0; break; }
        fclose(src);
        offs[i] = pak_off;
        if (kind == ENG_PACK_LZ4) {
            int bound = LZ4_compressBound((int)sz);
            uint8_t *out = (uint8_t *)malloc((size_t)bound + 16);
            int cs;
            if (level > 0)
                cs = LZ4_compress_HC((const char *)in, (char *)out + 8, (int)sz, bound, level > 12 ? 12 : level);
            else
                cs = LZ4_compress_default((const char *)in, (char *)out + 8, (int)sz, bound);
            if (cs <= 0 && sz > 0) { free(in); free(out); ok = 0; break; }
            /* سرصفحه: اندازه‌ی اصلی u32 + اندازه‌ی فشرده u32 + داده */
            out[0]=(uint8_t)sz; out[1]=(uint8_t)(sz>>8); out[2]=(uint8_t)(sz>>16); out[3]=(uint8_t)(sz>>24);
            out[4]=(uint8_t)cs; out[5]=(uint8_t)(cs>>8); out[6]=(uint8_t)(cs>>16); out[7]=(uint8_t)(cs>>24);
            fwrite(out, 1, (size_t)cs + 8, pak);
            pak_off += (uint64_t)cs + 8;
            free(out);
        } else {
            size_t bound = ZSTD_compressBound(sz);
            uint8_t *out = (uint8_t *)malloc(bound + 4);
            size_t cs = ZSTD_compress(out + 4, bound, in, sz, level > 0 ? level : 3);
            if (ZSTD_isError(cs)) { free(in); free(out); ok = 0; break; }
            out[0]=(uint8_t)cs; out[1]=(uint8_t)(cs>>8); out[2]=(uint8_t)(cs>>16); out[3]=(uint8_t)(cs>>24);
            fwrite(out, 1, cs + 4, pak);
            pak_off += cs + 4;
            free(out);
        }
        free(in);
        done += sz;
        if (cb && !cb(done, g_total, kind == ENG_PACK_LZ4 ? "LZ4 packing" : "ZSTD packing", u)) {
            aborted = 1; ok = 0; break;
        }
    }
    fclose(pak);
    if (!ok) {
        free(offs); free(g_files); remove(pak_path);
        snprintf(err, errcap, aborted ? "cancelled" : "packing failed (read/write error)");
        return 0;
    }

    FILE *idx = fopen(idx_path, "wb");
    if (!idx) { free(offs); free(g_files); snprintf(err, errcap, "cannot write index"); return 0; }
    fwrite(kind == ENG_PACK_LZ4 ? IDX_LZ4 : IDX_ZSTD, 1, 8, idx);
    w64f(idx, (uint64_t)g_nfiles);
    for (int i = 0; i < g_nfiles; i++) {
        uint16_t pl = (uint16_t)strlen(g_files[i].rel);
        w16f(idx, pl);
        fwrite(g_files[i].rel, 1, pl, idx);
        w64f(idx, g_files[i].size);
        w64f(idx, offs[i]);
    }
    fclose(idx);
    free(offs); free(g_files);
    /* sce_sys خامِ ورودی → خروجی (خواندن param.json/icon0 بعد از پک — رفتار مرجع) */
    {
        char s[2048], d[2048];
        snprintf(s, sizeof(s), "%s/sce_sys", src_dir);
        snprintf(d, sizeof(d), "%s/sce_sys", dst_dir);
        if (strcmp(src_dir, dst_dir) != 0) copy_tree(s, d);
    }
    return 1;
}

/* کپی بازگشتی درخت (برای sce_sys خام) */
static void copy_tree(const char *src, const char *dst)
{
    struct stat st;
    if (stat(src, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        onix_mkdirs((char *)dst);
        DIR *d = opendir(src);
        if (!d) return;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char s2[2048], d2[2048];
            snprintf(s2, sizeof(s2), "%s/%s", src, de->d_name);
            snprintf(d2, sizeof(d2), "%s/%s", dst, de->d_name);
            copy_tree(s2, d2);
        }
        closedir(d);
    } else {
        FILE *in = fopen(src, "rb");
        if (!in) return;
        FILE *out = fopen(dst, "wb");
        if (!out) { fclose(in); return; }
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        fclose(in);
        fclose(out);
    }
}

int eng_pack_detect(const char *dir)
{
    char p[2048];
    snprintf(p, sizeof(p), "%s/%s", dir, IDX_NAME);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    char m[8];
    if (fread(m, 1, 8, f) != 8) { fclose(f); return 0; }
    fclose(f);
    if (!memcmp(m, IDX_LZ4, 8)) return 1;
    if (!memcmp(m, IDX_ZSTD, 8)) return 2;
    return 0;
}

int eng_unpack_dir(const char *src_dir, const char *dst_dir,
                   eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    char idx_path[2048], pak_path[2048];
    snprintf(idx_path, sizeof(idx_path), "%s/%s", src_dir, IDX_NAME);
    FILE *idx = fopen(idx_path, "rb");
    if (!idx) { snprintf(err, errcap, "no pack index found (ampr_assets.index)"); return 0; }
    char magic[8];
    if (fread(magic, 1, 8, idx) != 8) { fclose(idx); snprintf(err, errcap, "index truncated"); return 0; }
    int kind;
    if (!memcmp(magic, IDX_LZ4, 8)) kind = 1;
    else if (!memcmp(magic, IDX_ZSTD, 8)) kind = 2;
    else { fclose(idx); snprintf(err, errcap, "not a ONIX pack index (ONIXLZP1/ONIXZSP1)"); return 0; }
    snprintf(pak_path, sizeof(pak_path), "%s/%s", src_dir, PAK_NAME);
    FILE *pak = fopen(pak_path, "rb");
    if (!pak) { fclose(idx); snprintf(err, errcap, "pak volume missing"); return 0; }

    uint64_t n = r64f(idx);
    if (n > 2000000) { fclose(idx); fclose(pak); snprintf(err, errcap, "index corrupt"); return 0; }
    /* پیش‌اسکن برای مجموع اندازه‌ها (گزارش درصد واقعی در کالبک پیشرفت) */
    uint64_t total = 0;
    {
        long data_at = ftell(idx);
        for (uint64_t i = 0; i < n; i++) {
            uint16_t pl = r16f(idx);
            if (pl == 0 || pl > 1023) break;
            if (fseek(idx, (long)pl, SEEK_CUR) != 0) break;
            uint64_t sz = r64f(idx);
            (void)r64f(idx);
            total += sz;
        }
        fseek(idx, data_at, SEEK_SET);
    }
    onix_mkdirs(dst_dir);
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }
    uint64_t done = 0;
    int ok = 1;
    int aborted = 0;
    for (uint64_t i = 0; i < n && ok; i++) {
        uint16_t pl = r16f(idx);
        if (pl == 0 || pl > 1023) { ok = 0; break; }
        char rel[1024];
        if (fread(rel, 1, pl, idx) != pl) { ok = 0; break; }
        rel[pl] = 0;
        uint64_t size = r64f(idx);
        uint64_t off = r64f(idx);
        if (rel[0] == '/' || strstr(rel, "../")) { ok = 0; break; }  /* path traversal */
        char out[2048];
        snprintf(out, sizeof(out), "%s/%s", dst_dir, rel);
        /* ساخت پوشه‌ی والد */
        for (char *q = out + strlen(dst_dir) + 1; *q; q++)
            if (*q == '/') { *q = 0; mkdir(out, 0777); *q = '/'; }
        fseeko(pak, (off_t)off, SEEK_SET);
        if (kind == 1) {
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, pak) != 8) { ok = 0; break; }
            uint32_t osz = (uint32_t)hdr[0] | ((uint32_t)hdr[1]<<8) | ((uint32_t)hdr[2]<<16) | ((uint32_t)hdr[3]<<24);
            uint32_t csz = (uint32_t)hdr[4] | ((uint32_t)hdr[5]<<8) | ((uint32_t)hdr[6]<<16) | ((uint32_t)hdr[7]<<24);
            uint8_t *cbuf = (uint8_t *)malloc(csz ? csz : 1);
            if (csz && fread(cbuf, 1, csz, pak) != csz) { free(cbuf); ok = 0; break; }
            uint8_t *dbuf = (uint8_t *)malloc(osz ? osz : 1);
            int ds = LZ4_decompress_safe((const char *)cbuf, (char *)dbuf, (int)csz, (int)osz);
            free(cbuf);
            if (ds < 0 || (uint32_t)ds != osz) { free(dbuf); ok = 0; break; }
            FILE *of = fopen(out, "wb");
            if (!of) { free(dbuf); ok = 0; break; }
            if (osz) fwrite(dbuf, 1, osz, of);
            fclose(of);
            free(dbuf);
            done += osz;
        } else {
            uint8_t hdr[4];
            if (fread(hdr, 1, 4, pak) != 4) { ok = 0; break; }
            uint32_t csz = (uint32_t)hdr[0] | ((uint32_t)hdr[1]<<8) | ((uint32_t)hdr[2]<<16) | ((uint32_t)hdr[3]<<24);
            uint8_t *cbuf = (uint8_t *)malloc(csz ? csz : 1);
            if (csz && fread(cbuf, 1, csz, pak) != csz) { free(cbuf); ok = 0; break; }
            uint8_t *dbuf = (uint8_t *)malloc(size ? (size_t)size : 1);
            size_t ds = ZSTD_decompress(dbuf, (size_t)size, cbuf, csz);
            free(cbuf);
            if (ZSTD_isError(ds) || ds != size) { free(dbuf); ok = 0; break; }
            FILE *of = fopen(out, "wb");
            if (!of) { free(dbuf); ok = 0; break; }
            if (size) fwrite(dbuf, 1, (size_t)size, of);
            fclose(of);
            free(dbuf);
            done += size;
        }
        if (cb && !cb(done, total, "unpacking", u)) { aborted = 1; ok = 0; break; }
    }
    fclose(idx); fclose(pak);
    if (!ok) { snprintf(err, errcap, aborted ? "cancelled" : "unpack failed (corrupt pack or write error)"); return 0; }
    /* فایل‌های خامِ غير از index/pak (مثلاً sce_sys) هم کپی شوند → round-trip کامل */
    {
        DIR *d = opendir(src_dir);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                if (!strcmp(de->d_name, IDX_NAME) || !strcmp(de->d_name, PAK_NAME)) continue;
                char s2[2048], d2[2048];
                snprintf(s2, sizeof(s2), "%s/%s", src_dir, de->d_name);
                snprintf(d2, sizeof(d2), "%s/%s", dst_dir, de->d_name);
                copy_tree(s2, d2);
            }
            closedir(d);
        }
    }
    return 1;
}


/* راستی‌آزمایی پک: بازخوانی index + رمزگشایی همه‌ی frameها و مقایسه‌ی اندازه‌ها */
int eng_pack_verify(const char *dir, char *err, size_t errcap)
{
    char idx_path[2048], pak_path[2048];
    snprintf(idx_path, sizeof(idx_path), "%s/%s", dir, IDX_NAME);
    snprintf(pak_path, sizeof(pak_path), "%s/%s", dir, PAK_NAME);
    FILE *idx = fopen(idx_path, "rb");
    if (!idx) { snprintf(err, errcap, "verify: no pack index"); return 0; }
    char magic[8];
    if (fread(magic, 1, 8, idx) != 8) { fclose(idx); snprintf(err, errcap, "verify: index truncated"); return 0; }
    int kind;
    if (!memcmp(magic, IDX_LZ4, 8)) kind = 1;
    else if (!memcmp(magic, IDX_ZSTD, 8)) kind = 2;
    else { fclose(idx); snprintf(err, errcap, "verify: bad magic"); return 0; }
    FILE *pak = fopen(pak_path, "rb");
    if (!pak) { fclose(idx); snprintf(err, errcap, "verify: pak missing"); return 0; }
    uint64_t n = r64f(idx);
    if (n > 2000000) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: index corrupt"); return 0; }
    for (uint64_t i = 0; i < n; i++) {
        uint16_t pl = r16f(idx);
        if (pl == 0 || pl > 1023) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: bad entry"); return 0; }
        char rel[1024];
        if (fread(rel, 1, pl, idx) != pl) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: index read"); return 0; }
        uint64_t size = r64f(idx), off = r64f(idx);
        fseeko(pak, (off_t)off, SEEK_SET);
        if (kind == 1) {
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, pak) != 8) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: frame hdr (%s)", rel); return 0; }
            uint32_t osz = (uint32_t)hdr[0] | ((uint32_t)hdr[1]<<8) | ((uint32_t)hdr[2]<<16) | ((uint32_t)hdr[3]<<24);
            uint32_t csz = (uint32_t)hdr[4] | ((uint32_t)hdr[5]<<8) | ((uint32_t)hdr[6]<<16) | ((uint32_t)hdr[7]<<24);
            if ((uint64_t)osz != size) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: size mismatch (%s)", rel); return 0; }
            uint8_t *cbuf = (uint8_t *)malloc(csz ? csz : 1);
            if (csz && fread(cbuf, 1, csz, pak) != csz) { free(cbuf); fclose(idx); fclose(pak); snprintf(err, errcap, "verify: frame read (%s)", rel); return 0; }
            uint8_t *dbuf = (uint8_t *)malloc(osz ? osz : 1);
            int ds = LZ4_decompress_safe((const char *)cbuf, (char *)dbuf, (int)csz, (int)osz);
            free(cbuf); free(dbuf);
            if (ds < 0 || (uint32_t)ds != osz) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: decompress failed (%s)", rel); return 0; }
        } else {
            uint8_t hdr[4];
            if (fread(hdr, 1, 4, pak) != 4) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: frame hdr (%s)", rel); return 0; }
            uint32_t csz = (uint32_t)hdr[0] | ((uint32_t)hdr[1]<<8) | ((uint32_t)hdr[2]<<16) | ((uint32_t)hdr[3]<<24);
            uint8_t *cbuf = (uint8_t *)malloc(csz ? csz : 1);
            if (csz && fread(cbuf, 1, csz, pak) != csz) { free(cbuf); fclose(idx); fclose(pak); snprintf(err, errcap, "verify: frame read (%s)", rel); return 0; }
            uint8_t *dbuf = (uint8_t *)malloc(size ? (size_t)size : 1);
            size_t ds = ZSTD_decompress(dbuf, size ? (size_t)size : 1, cbuf, csz);
            free(cbuf); free(dbuf);
            if (ZSTD_isError(ds) || ds != size) { fclose(idx); fclose(pak); snprintf(err, errcap, "verify: decompress failed (%s)", rel); return 0; }
        }
    }
    fclose(idx); fclose(pak);
    return 1;
}

/* آمار ایندکس پک برای /api/lz4trace: تعداد فایل‌ها، frameها و frameهای
 * قابل مشاهده (هدرشان در pak خوانا است). observed یعنی فریمی که در
 * آفست ثبت‌شده‌اش هدر معتبر (اندازه‌ی فشرده‌ی سازگار با آفست بعدی/
 * انتهای pak) دارد — بدون دیکمپرس کامل. */
int eng_pack_stats(const char *dir, uint64_t *files, uint64_t *frames,
                   uint64_t *observed, uint64_t *bytes)
{
    char idx_path[2048], pak_path[2048];
    snprintf(idx_path, sizeof(idx_path), "%s/%s", dir, IDX_NAME);
    snprintf(pak_path, sizeof(pak_path), "%s/%s", dir, PAK_NAME);
    FILE *idx = fopen(idx_path, "rb");
    if (!idx) return 0;
    FILE *pak = fopen(pak_path, "rb");
    if (!pak) { fclose(idx); return 0; }
    char magic[8];
    if (fread(magic, 1, 8, idx) != 8) { fclose(idx); fclose(pak); return 0; }
    int kind;
    if (!memcmp(magic, IDX_LZ4, 8)) kind = 1;
    else if (!memcmp(magic, IDX_ZSTD, 8)) kind = 2;
    else { fclose(idx); fclose(pak); return 0; }
    fseek(pak, 0, SEEK_END);
    long pak_size = ftell(pak);
    uint64_t n = r64f(idx);
    if (n > 2000000) { fclose(idx); fclose(pak); return 0; }
    uint64_t nf = 0, nobs = 0, nbytes = 0;
    uint64_t *offs = (uint64_t *)calloc(n ? (size_t)n : 1, sizeof(uint64_t));
    if (!offs) { fclose(idx); fclose(pak); return 0; }
    for (uint64_t i = 0; i < n; i++) {
        uint16_t pl = r16f(idx);
        if (pl == 0 || pl > 1023 || fseek(idx, pl, SEEK_CUR) != 0) break;
        uint64_t sz = r64f(idx);
        uint64_t off = r64f(idx);
        offs[i] = off;
        nbytes += sz;
        nf++;
    }
    for (uint64_t i = 0; i < nf; i++) {
        uint64_t off = offs[i];
        uint64_t next = (i + 1 < nf) ? offs[i + 1] : (uint64_t)(pak_size > 0 ? pak_size : 0);
        if (fseeko(pak, (off_t)off, SEEK_SET) != 0) continue;
        if (kind == 1) {
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, pak) != 8) continue;
            uint32_t csz = (uint32_t)hdr[4] | ((uint32_t)hdr[5]<<8) | ((uint32_t)hdr[6]<<16) | ((uint32_t)hdr[7]<<24);
            if (off + 8 + csz == next) nobs++;
        } else {
            uint8_t hdr[4];
            if (fread(hdr, 1, 4, pak) != 4) continue;
            uint32_t csz = (uint32_t)hdr[0] | ((uint32_t)hdr[1]<<8) | ((uint32_t)hdr[2]<<16) | ((uint32_t)hdr[3]<<24);
            if (off + 4 + csz == next) nobs++;
        }
    }
    free(offs);
    fclose(idx);
    fclose(pak);
    if (files) *files = nf;
    if (frames) *frames = nf;   /* هر فایل دقیقاً یک frame در این فرمت */
    if (observed) *observed = nobs;
    if (bytes) *bytes = nbytes;
    return 1;
}
