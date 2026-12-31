/* zip.c — موتور ZIP واقعی با miniz (MIT): فهرست، استخراج، ساخت */
#include "engine.h"
#include "../onix.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <dirent.h>
#include "miniz/miniz.h"

static int is_safe_name(const char *n)
{
    if (!n || !*n) return 0;
    if (n[0] == '/') return 0;
    if (strstr(n, "../") || !strcmp(n, "..")) return 0;
    if (strchr(n, '\\')) return 0;
    return 1;
}

int eng_zip_list_json(const char *path, char *buf, size_t cap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_file(&z, path, 0)) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"not a zip archive\"}");
        return 0;
    }
    size_t o = 0;
    o = onix_snfmt(buf, cap, o, "{\"ok\":true,\"entries\":[");
    mz_uint n = mz_zip_reader_get_num_files(&z);
    mz_uint i;
    for (i = 0; i < n && o + 600 < cap; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) continue;
        char ne[600];
        onix_json_escape(st.m_filename, ne, sizeof(ne));
        o = onix_snfmt(buf, cap, o,
            "%s{\"n\":\"%s\",\"s\":%llu,\"c\":%llu,\"dir\":%s}",
            i ? "," : "", ne,
            (unsigned long long)st.m_uncomp_size,
            (unsigned long long)st.m_comp_size,
            mz_zip_reader_is_file_a_directory(&z, i) ? "true" : "false");
    }
    mz_zip_reader_end(&z);
    /* audit دور۱۰: فهرست ناقص با نشان truncated مشخص شود (قبلاً ساکت کم می‌شد) */
    if (i < n) snprintf(buf + o, cap - o, "],\"truncated\":true}");
    else snprintf(buf + o, cap - o, "]}");
    return 1;
}

static int mkdirs_for(const char *filepath)
{
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    return 0;
}

int eng_zip_extract_cb(const char *zip_path, const char *dst_dir, eng_progress_cb cb, void *u,
                       char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot open zip archive");
        return 0;
    }
    onix_mkdirs(dst_dir);
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            mz_zip_reader_end(&z);   /* audit ایمنی: نشت state+fd در مسیر خطا (ASan) */
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }
    mz_uint n = mz_zip_reader_get_num_files(&z);
    uint64_t total = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_file_stat(&z, i, &st) && !mz_zip_reader_is_file_a_directory(&z, i))
            total += st.m_uncomp_size;
    }
    uint64_t done = 0;
    int ok = 1, aborted = 0, nskipped = 0;   /* audit دور۹ */
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) { ok = 0; continue; }
        if (!is_safe_name(st.m_filename)) { nskipped++; continue; }   /* path traversal */
        char out[2048];
        snprintf(out, sizeof(out), "%s/%s", dst_dir, st.m_filename);
        if (mz_zip_reader_is_file_a_directory(&z, i)) { onix_mkdirs(out); continue; }
        mkdirs_for(out);
        if (!mz_zip_reader_extract_to_file(&z, i, out, 0)) { ok = 0; continue; }
        done += st.m_uncomp_size;
        if (cb && !cb(done, total, "ZIP extracting", u)) { aborted = 1; break; }
    }
    mz_zip_reader_end(&z);
    if (aborted) { snprintf(err, errcap, "cancelled"); return 0; }
    if (!ok) { snprintf(err, errcap, "zip: some entries failed to extract"); return 0; }
    if (nskipped > 0) snprintf(err, errcap, "zip: %d unsafe entries skipped (path traversal)", nskipped);
    return 1;
}

int eng_zip_extract(const char *zip_path, const char *dst_dir, char *err, size_t errcap)
{
    return eng_zip_extract_cb(zip_path, dst_dir, NULL, NULL, err, errcap);
}

typedef struct {
    eng_progress_cb cb; void *u;
    uint64_t done, total;
    int aborted;
    int skipped;   /* audit دور۹: ورودی‌های جاافتاده حین اسکن (محو/ناخوانا) */
} zw_ctx;

static uint64_t zip_tree_size(const char *base, const char *rel)
{
    char full[2048];
    if (rel[0]) snprintf(full, sizeof(full), "%s/%s", base, rel);
    else snprintf(full, sizeof(full), "%s", base);
    struct stat st;
    if (stat(full, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
    uint64_t total = 0;
    DIR *d = opendir(full);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char rel2[2048];
        if (rel[0]) snprintf(rel2, sizeof(rel2), "%s/%s", rel, de->d_name);
        else snprintf(rel2, sizeof(rel2), "%s", de->d_name);
        total += zip_tree_size(base, rel2);
    }
    closedir(d);
    return total;
}

static int zip_add_dir_ctx(mz_zip_archive *z, const char *base, const char *rel, int level, zw_ctx *wc);

static int add_dir_to_zip(mz_zip_archive *z, const char *base, const char *rel, int level)
{
    zw_ctx dummy = { NULL, NULL, 0, 0, 0 };
    return zip_add_dir_ctx(z, base, rel, level, &dummy);
}

static int zip_add_dir_ctx(mz_zip_archive *z, const char *base, const char *rel, int level, zw_ctx *wc)
{
    char full[2048];
    if (rel[0]) snprintf(full, sizeof(full), "%s/%s", base, rel);
    else snprintf(full, sizeof(full), "%s", base);
    DIR *d = opendir(full);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (wc->aborted) { closedir(d); return -2; }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char rel2[2048];
        if (rel[0]) snprintf(rel2, sizeof(rel2), "%s/%s", rel, de->d_name);
        else snprintf(rel2, sizeof(rel2), "%s", de->d_name);
        char full2[2048];
        snprintf(full2, sizeof(full2), "%s/%s", base, rel2);
        struct stat st;
        if (stat(full2, &st) != 0) { wc->skipped++; continue; }   /* audit دور۹: جاافتادگی بی‌رد نماند */
        if (S_ISDIR(st.st_mode)) {
            if (zip_add_dir_ctx(z, base, rel2, level, wc) == -2) { closedir(d); return -2; }
        } else {
            if (!mz_zip_writer_add_file(z, rel2, full2, NULL, 0, level)) {
                closedir(d);
                return -1;
            }
            wc->done += (uint64_t)st.st_size;
            if (wc->cb && !wc->cb(wc->done, wc->total, "ZIP writing", wc->u)) {
                wc->aborted = 1;
                closedir(d);
                return -2;
            }
        }
    }
    closedir(d);
    return 0;
}

int eng_zip_create_lvl_cb(const char *src_dir, const char *zip_path, int level,
                          eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    remove(zip_path);
    if (!mz_zip_writer_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot create zip file");
        return 0;
    }
    zw_ctx wc = { cb, u, 0, zip_tree_size(src_dir, ""), 0 };
    int rc = zip_add_dir_ctx(&z, src_dir, "", level, &wc);
    if (rc != 0 || !mz_zip_writer_finalize_archive(&z)) {
        mz_zip_writer_end(&z);
        remove(zip_path);
        snprintf(err, errcap, rc == -2 ? "cancelled" : "zip: adding files failed");
        return 0;
    }
    mz_zip_writer_end(&z);
    if (wc.skipped > 0)
        snprintf(err, errcap, "%d entries skipped (vanished/unreadable during scan)", wc.skipped);
    return 1;
}

int eng_zip_create_lvl(const char *src_dir, const char *zip_path, int level,
                       char *err, size_t errcap)
{
    return eng_zip_create_lvl_cb(src_dir, zip_path, level, NULL, NULL, err, errcap);
}

int eng_zip_create(const char *src_dir, const char *zip_path, char *err, size_t errcap)
{
    return eng_zip_create_lvl(src_dir, zip_path, MZ_DEFAULT_COMPRESSION, err, errcap);
}

/* راستی‌آزمایی خروجی: بازخوانی همه‌ی entryها — miniz هنگام extract_to_mem
 * CRC هر فایل را چک می‌کند (فایل‌های >64MiB فقط با هدر چک می‌شوند). */
int eng_zip_verify(const char *zip_path, char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "verify: cannot reopen zip");
        return 0;
    }
    mz_uint n = mz_zip_reader_get_num_files(&z);
    int checked = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) {
            mz_zip_reader_end(&z);
            snprintf(err, errcap, "verify: stat failed at entry %u", i);
            return 0;
        }
        if (mz_zip_reader_is_file_a_directory(&z, i)) continue;
        if (st.m_uncomp_size > (mz_uint64)64 << 20) continue;   /* فقط هدر */
        void *buf = malloc((size_t)st.m_uncomp_size ? (size_t)st.m_uncomp_size : 1);
        if (!buf) { mz_zip_reader_end(&z); snprintf(err, errcap, "verify: oom"); return 0; }
        if (!mz_zip_reader_extract_to_mem(&z, i, buf, (size_t)st.m_uncomp_size, 0)) {
            free(buf);
            snprintf(err, errcap, "verify: crc/extraction failed at entry %u (%s)", i, st.m_filename);
            mz_zip_reader_end(&z);
            return 0;
        }
        free(buf);
        checked++;
    }
    mz_zip_reader_end(&z);
    (void)checked;
    return 1;
}

/* ساخت zip از فهرست نام‌ها داخل base_dir (قرارداد GUI: op=zip با dir+names) */
int eng_zip_create_list_cb(const char *base_dir, const char *names_nl,
                           const char *zip_path, eng_progress_cb cb, void *u,
                           char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    remove(zip_path);
    if (!mz_zip_writer_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot create zip file");
        return 0;
    }
    /* مجموع اندازه‌ها برای درصد پیشرفت */
    zw_ctx wc = { cb, u, 0, 0, 0 };
    {
        char tmp[4096]; char *sv = NULL, *tk;
        snprintf(tmp, sizeof(tmp), "%s", names_nl ? names_nl : "");
        for (tk = strtok_r(tmp, "\n", &sv); tk; tk = strtok_r(NULL, "\n", &sv)) {
            while (*tk == '\r' || *tk == ' ') tk++;
            if (*tk) wc.total += zip_tree_size(base_dir, tk);
        }
    }
    char names[4096];
    snprintf(names, sizeof(names), "%s", names_nl ? names_nl : "");
    char *save = NULL, *tok;
    int any = 0, bad = 0;
    for (tok = strtok_r(names, "\n", &save); tok; tok = strtok_r(NULL, "\n", &save)) {
        while (*tok == '\r' || *tok == ' ') tok++;
        if (!*tok) continue;
        if (!is_safe_name(tok)) { bad = 1; break; }
        char full[2048];
        snprintf(full, sizeof(full), "%s/%s", base_dir, tok);
        struct stat st;
        if (stat(full, &st) != 0) { bad = 1; break; }
        int added;
        if (S_ISDIR(st.st_mode)) {
            int rc = zip_add_dir_ctx(&z, base_dir, tok, MZ_DEFAULT_COMPRESSION, &wc);
            if (rc == -2) { bad = 2; break; }
            added = (rc == 0);
        } else {
            added = mz_zip_writer_add_file(&z, tok, full, NULL, 0, MZ_DEFAULT_COMPRESSION);
            if (added) {
                wc.done += (uint64_t)st.st_size;
                if (cb && !cb(wc.done, wc.total, "ZIP writing", u)) { wc.aborted = 1; bad = 2; break; }
            }
        }
        if (!added) { bad = 1; break; }
        any = 1;
    }
    if (bad || !any || !mz_zip_writer_finalize_archive(&z)) {
        mz_zip_writer_end(&z);
        remove(zip_path);
        snprintf(err, errcap, bad == 2 ? "cancelled" :
                 bad ? "zip: an entry could not be added" : "zip: nothing to add");
        return 0;
    }
    mz_zip_writer_end(&z);
    return 1;
}

int eng_zip_create_list(const char *base_dir, const char *names_nl,
                        const char *zip_path, char *err, size_t errcap)
{
    return eng_zip_create_list_cb(base_dir, names_nl, zip_path, NULL, NULL, err, errcap);
}
