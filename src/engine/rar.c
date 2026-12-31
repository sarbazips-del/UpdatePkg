/* rar.c — موتور RAR واقعی با dmc_unrar (GPLv2): فهرست و استخراج RAR 2.9/3.x/5.x */
#include "engine.h"
#include "../onix.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <dirent.h>

#define DMC_UNRAR_DISABLE_ZIP 1
#include "dmc_unrar/dmc_unrar.c"

static int rar_is_safe(const char *n)
{
    if (!n || !*n) return 0;
    if (n[0] == '/') return 0;
    if (strstr(n, "../") || !strcmp(n, "..")) return 0;
    return 1;
}

static int rar_open(dmc_unrar_archive *a, const char *path)
{
    /* اصلاح ممیزی: dmc_unrar_archive_open_file در مسیر خطا خودش archive_close/fclose
     * می‌کند — fclose دستی قبلی double-free بود (کشف‌شده با ASAN). open_path مدیریت
     * فایل را کاملاً به کتابخانه می‌سپارد. */
    if (dmc_unrar_archive_init(a) != DMC_UNRAR_OK) return 0;
    if (dmc_unrar_archive_open_path(a, path) != DMC_UNRAR_OK) return 0;
    return 1;
}

int eng_rar_list_json(const char *path, char *buf, size_t cap)
{
    dmc_unrar_archive a;
    if (!rar_open(&a, path)) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"not a RAR archive\"}");
        return 0;
    }
    size_t o = 0;
    o = onix_snfmt(buf, cap, o, "{\"ok\":true,\"entries\":[");
    dmc_unrar_size_t n = dmc_unrar_get_file_count(&a);
    dmc_unrar_size_t i;
    for (i = 0; i < n && o + 600 < cap; i++) {
        const dmc_unrar_file *f = dmc_unrar_get_file_stat(&a, i);
        if (!f) continue;
        char name[512] = "";
        dmc_unrar_get_filename(&a, i, name, sizeof(name));
        char ne[600];
        onix_json_escape(name, ne, sizeof(ne));
        o = onix_snfmt(buf, cap, o,
            "%s{\"n\":\"%s\",\"s\":%llu,\"dir\":%s}",
            i ? "," : "", ne, (unsigned long long)f->uncompressed_size,
            dmc_unrar_file_is_directory(&a, i) ? "true" : "false");
    }
    dmc_unrar_archive_close(&a);
    if (i < n) snprintf(buf + o, cap - o, "],\"truncated\":true}");
    else snprintf(buf + o, cap - o, "]}");
    return 1;
}

static void mkdirs_for(const char *filepath)
{
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    }
}

int eng_rar_extract_cb(const char *rar_path, const char *dst_dir, eng_progress_cb cb, void *u,
                       char *err, size_t errcap)
{
    dmc_unrar_archive a;
    if (!rar_open(&a, rar_path)) {
        snprintf(err, errcap, "cannot open RAR archive");
        return 0;
    }
    onix_mkdirs(dst_dir);
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            dmc_unrar_archive_close(&a);   /* audit ایمنی: نشت آرشیو+fd در مسیر خطا */
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }
    dmc_unrar_size_t n = dmc_unrar_get_file_count(&a);
    uint64_t total = 0;
    for (dmc_unrar_size_t i = 0; i < n; i++) {
        const dmc_unrar_file *f = dmc_unrar_get_file_stat(&a, i);
        if (f && !dmc_unrar_file_is_directory(&a, i)) total += f->uncompressed_size;
    }
    uint64_t done = 0;
    int ok = 1, aborted = 0, nskipped = 0;   /* audit دور۹ */
    for (dmc_unrar_size_t i = 0; i < n; i++) {
        const dmc_unrar_file *f = dmc_unrar_get_file_stat(&a, i);
        if (!f) { ok = 0; continue; }
        char name[512] = "";
        dmc_unrar_get_filename(&a, i, name, sizeof(name));
        if (!rar_is_safe(name)) { nskipped++; continue; }   /* audit دور۹ */
        char out[2048];
        snprintf(out, sizeof(out), "%s/%s", dst_dir, name);
        if (dmc_unrar_file_is_directory(&a, i)) { onix_mkdirs(out); continue; }
        mkdirs_for(out);
        if (dmc_unrar_extract_file_to_path(&a, i, out, NULL, true) != DMC_UNRAR_OK) {
            ok = 0;
            continue;
        }
        done += f->uncompressed_size;
        if (cb && !cb(done, total, "RAR extracting", u)) { aborted = 1; break; }
    }
    dmc_unrar_archive_close(&a);
    if (aborted) { snprintf(err, errcap, "cancelled"); return 0; }
    if (!ok) { snprintf(err, errcap, "rar: some entries failed (encrypted or unsupported)"); return 0; }
    if (nskipped > 0) snprintf(err, errcap, "rar: %d unsafe entries skipped (path traversal)", nskipped);
    return 1;
}

int eng_rar_extract(const char *rar_path, const char *dst_dir, char *err, size_t errcap)
{
    return eng_rar_extract_cb(rar_path, dst_dir, NULL, NULL, err, errcap);
}

/* ---------- RAR5 store writer (create) ----------
 * Writes RAR5 archives using the store method only (method 0):
 * spec-layout headers mirror the dmc_unrar reader above, file
 * data is stored verbatim and each file header carries a CRC32
 * (HASCRC) so extractors verify integrity. Compressed RAR
 * creation (LZSS/PPMd) is NOT implemented — this entry never
 * pretends otherwise. Symlinks and special files are skipped. */
static uint32_t rar5_crc32_begin(void) { return 0xFFFFFFFFu; }
static uint32_t rar5_crc32_step(uint32_t crc, const uint8_t *p, size_t n)
{
    size_t i;
    int k;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc;
}
static uint32_t rar5_crc32_end(uint32_t crc) { return crc ^ 0xFFFFFFFFu; }

static int rar5_vint(uint8_t *buf, size_t cap, size_t *pos, uint64_t v)
{
    do {
        uint8_t b = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v) b |= 0x80u;
        if (*pos >= cap) return 0;
        buf[(*pos)++] = b;
    } while (v);
    return 1;
}

static int rar5_write_block(FILE *f, const uint8_t *body, size_t body_len)
{
    uint8_t szbuf[10];
    size_t sp = 0;
    uint32_t crc;
    if (!rar5_vint(szbuf, sizeof szbuf, &sp, body_len)) return 0;
    crc = rar5_crc32_step(rar5_crc32_begin(), szbuf, sp);
    crc = rar5_crc32_end(rar5_crc32_step(crc, body, body_len));
    if (fwrite(&crc, 4, 1, f) != 1) return 0;   /* LE on x86-64 hosts/PS5 */
    if (fwrite(szbuf, 1, sp, f) != sp) return 0;
    if (fwrite(body, 1, body_len, f) != body_len) return 0;
    return 1;
}

static int rar5_file_crc(const char *path, uint32_t *crc_out, uint64_t *size_out)
{
    FILE *f = fopen(path, "rb");
    uint8_t buf[65536];
    uint32_t crc = rar5_crc32_begin();
    uint64_t total = 0;
    size_t r;
    if (!f) return 0;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) {
        crc = rar5_crc32_step(crc, buf, r);
        total += r;
    }
    if (ferror(f)) { fclose(f); return 0; }
    fclose(f);
    *crc_out = rar5_crc32_end(crc);
    *size_out = total;
    return 1;
}

static int rar5_add_entry(FILE *f, const char *full, const char *rel,
                          const struct stat *st, int is_dir)
{
    uint8_t body[8192];
    size_t bp = 0;
    uint32_t fflags = 0x06u; /* HASTIME|HASCRC (files) */
    uint32_t crc = 0;
    uint64_t usize = 0;
    size_t nl = strlen(rel);
    if (nl == 0 || nl > 4000) return 0;
    if (!is_dir) {
        if (!rar5_file_crc(full, &crc, &usize)) return 0;
    }
    if (is_dir) fflags = 0x03u; /* ISDIRECTORY|HASTIME */
    if (!rar5_vint(body, sizeof body, &bp, 2)) return 0;                    /* type=file */
    if (!rar5_vint(body, sizeof body, &bp, is_dir ? 0 : 2)) return 0;       /* block flags: DATA */
    if (!is_dir && !rar5_vint(body, sizeof body, &bp, usize)) return 0;     /* data size */
    if (!rar5_vint(body, sizeof body, &bp, fflags)) return 0;               /* file flags */
    if (!rar5_vint(body, sizeof body, &bp, usize)) return 0;                /* unpacked size */
    if (!rar5_vint(body, sizeof body, &bp, (uint64_t)st->st_mode)) return 0;/* attrs (POSIX) */
    {
        uint32_t mt = (uint32_t)st->st_mtime;
        if (bp + 4 > sizeof body) return 0;
        memcpy(body + bp, &mt, 4); bp += 4;                                  /* mtime u32 LE */
    }
    if (!is_dir) {
        if (bp + 4 > sizeof body) return 0;
        memcpy(body + bp, &crc, 4); bp += 4;                                 /* data CRC32 */
    }
    if (!rar5_vint(body, sizeof body, &bp, 0)) return 0;                    /* comp info: store */
    if (!rar5_vint(body, sizeof body, &bp, 1)) return 0;                    /* host OS: UNIX */
    if (!rar5_vint(body, sizeof body, &bp, nl)) return 0;                   /* name size */
    if (bp + nl > sizeof body) return 0;
    memcpy(body + bp, rel, nl); bp += nl;
    if (!rar5_write_block(f, body, bp)) return 0;
    if (!is_dir) {
        FILE *in = fopen(full, "rb");
        uint8_t buf[65536];
        size_t r;
        uint64_t left = usize;
        if (!in) return 0;
        while (left > 0) {
            size_t want = left > sizeof buf ? sizeof buf : (size_t)left;
            r = fread(buf, 1, want, in);
            if (r == 0 || fwrite(buf, 1, r, f) != r) { fclose(in); return 0; }
            left -= r;
        }
        fclose(in);
    }
    return 1;
}

static int rar5_walk(FILE *f, const char *base, const char *rel)
{
    char full[4096];
    DIR *d;
    struct dirent *de;
    int ok = 1;
    if (rel[0])
        snprintf(full, sizeof full, "%s/%s", base, rel);
    else
        snprintf(full, sizeof full, "%s", base);
    d = opendir(full);
    if (!d) return 0;
    while (ok && (de = readdir(d)) != NULL) {
        char child_rel[2048], child_full[4096];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (rel[0])
            snprintf(child_rel, sizeof child_rel, "%s/%s", rel, de->d_name);
        else
            snprintf(child_rel, sizeof child_rel, "%s", de->d_name);
        snprintf(child_full, sizeof child_full, "%s/%s", base, child_rel);
        if (lstat(child_full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!rar5_add_entry(f, child_full, child_rel, &st, 1)) ok = 0;
            else if (!rar5_walk(f, base, child_rel)) ok = 0;
        } else if (S_ISREG(st.st_mode)) {
            if (!rar5_add_entry(f, child_full, child_rel, &st, 0)) ok = 0;
        }
        /* symlinks/specials skipped silently (store-only writer) */
    }
    closedir(d);
    return ok;
}

int eng_rar_create_store(const char *src_dir, const char *rar_path,
                         char *err, size_t errcap)
{
    static const uint8_t sig[8] = { 0x52,0x61,0x72,0x21,0x1A,0x07,0x01,0x00 };
    uint8_t body[16];
    size_t bp = 0;
    FILE *f;
    struct stat st;
    if (!src_dir || stat(src_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errcap, "rar: source is not a directory: %s", src_dir ? src_dir : "");
        return 0;
    }
    if (!rar_path) { snprintf(err, errcap, "rar: null destination"); return 0; }
    f = fopen(rar_path, "wb");
    if (!f) { snprintf(err, errcap, "rar: cannot create archive: %s", rar_path); return 0; }
    if (fwrite(sig, 1, 8, f) != 8) goto fail;
    bp = 0;
    rar5_vint(body, sizeof body, &bp, 1);   /* main archive header */
    rar5_vint(body, sizeof body, &bp, 0);
    if (!rar5_write_block(f, body, bp)) goto fail;
    if (!rar5_walk(f, src_dir, "")) goto fail;
    bp = 0;
    rar5_vint(body, sizeof body, &bp, 5);   /* end of archive */
    rar5_vint(body, sizeof body, &bp, 0);
    if (!rar5_write_block(f, body, bp)) goto fail;
    if (fclose(f) != 0) { snprintf(err, errcap, "rar: write failed: %s", rar_path); return 0; }
    return 1;
fail:
    fclose(f);
    remove(rar_path);
    snprintf(err, errcap, "rar: write failed: %s", rar_path);
    return 0;
}
