/* rar.c — موتور RAR واقعی با dmc_unrar (GPLv2): فهرست و استخراج RAR 2.9/3.x/5.x */
#include "engine.h"
#include "../onix.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>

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
    o += (size_t)snprintf(buf + o, cap - o, "{\"ok\":true,\"entries\":[");
    dmc_unrar_size_t n = dmc_unrar_get_file_count(&a);
    for (dmc_unrar_size_t i = 0; i < n && o + 600 < cap; i++) {
        const dmc_unrar_file *f = dmc_unrar_get_file_stat(&a, i);
        if (!f) continue;
        char name[512] = "";
        dmc_unrar_get_filename(&a, i, name, sizeof(name));
        char ne[600];
        onix_json_escape(name, ne, sizeof(ne));
        o += (size_t)snprintf(buf + o, cap - o,
            "%s{\"n\":\"%s\",\"s\":%llu,\"dir\":%s}",
            i ? "," : "", ne, (unsigned long long)f->uncompressed_size,
            dmc_unrar_file_is_directory(&a, i) ? "true" : "false");
    }
    dmc_unrar_archive_close(&a);
    snprintf(buf + o, cap - o, "]}");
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
    int ok = 1, aborted = 0;
    for (dmc_unrar_size_t i = 0; i < n; i++) {
        const dmc_unrar_file *f = dmc_unrar_get_file_stat(&a, i);
        if (!f) { ok = 0; continue; }
        char name[512] = "";
        dmc_unrar_get_filename(&a, i, name, sizeof(name));
        if (!rar_is_safe(name)) continue;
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
    return 1;
}

int eng_rar_extract(const char *rar_path, const char *dst_dir, char *err, size_t errcap)
{
    return eng_rar_extract_cb(rar_path, dst_dir, NULL, NULL, err, errcap);
}
