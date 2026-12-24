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
    o += (size_t)snprintf(buf + o, cap - o, "{\"ok\":true,\"entries\":[");
    mz_uint n = mz_zip_reader_get_num_files(&z);
    for (mz_uint i = 0; i < n && o + 600 < cap; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) continue;
        char ne[600];
        onix_json_escape(st.m_filename, ne, sizeof(ne));
        o += (size_t)snprintf(buf + o, cap - o,
            "%s{\"n\":\"%s\",\"s\":%llu,\"c\":%llu,\"dir\":%s}",
            i ? "," : "", ne,
            (unsigned long long)st.m_uncomp_size,
            (unsigned long long)st.m_comp_size,
            mz_zip_reader_is_file_a_directory(&z, i) ? "true" : "false");
    }
    mz_zip_reader_end(&z);
    snprintf(buf + o, cap - o, "]}");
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

int eng_zip_extract(const char *zip_path, const char *dst_dir, char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot open zip archive");
        return 0;
    }
    onix_mkdirs(dst_dir);
    mz_uint n = mz_zip_reader_get_num_files(&z);
    int ok = 1;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) { ok = 0; continue; }
        if (!is_safe_name(st.m_filename)) continue;   /* path traversal */
        char out[2048];
        snprintf(out, sizeof(out), "%s/%s", dst_dir, st.m_filename);
        if (mz_zip_reader_is_file_a_directory(&z, i)) { onix_mkdirs(out); continue; }
        mkdirs_for(out);
        if (!mz_zip_reader_extract_to_file(&z, i, out, 0)) { ok = 0; continue; }
    }
    mz_zip_reader_end(&z);
    if (!ok) { snprintf(err, errcap, "zip: some entries failed to extract"); return 0; }
    return 1;
}

static int add_dir_to_zip(mz_zip_archive *z, const char *base, const char *rel, int level)
{
    char full[2048];
    if (rel[0]) snprintf(full, sizeof(full), "%s/%s", base, rel);
    else snprintf(full, sizeof(full), "%s", base);
    DIR *d = opendir(full);
    if (!d) return -1;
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
        if (S_ISDIR(st.st_mode)) {
            add_dir_to_zip(z, base, rel2, level);
        } else {
            if (!mz_zip_writer_add_file(z, rel2, full2, NULL, 0, level)) {
                closedir(d);
                return -1;
            }
        }
    }
    closedir(d);
    return 0;
}

int eng_zip_create_lvl(const char *src_dir, const char *zip_path, int level,
                       char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    remove(zip_path);
    if (!mz_zip_writer_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot create zip file");
        return 0;
    }
    if (add_dir_to_zip(&z, src_dir, "", level) != 0 || !mz_zip_writer_finalize_archive(&z)) {
        mz_zip_writer_end(&z);
        remove(zip_path);
        snprintf(err, errcap, "zip: adding files failed");
        return 0;
    }
    mz_zip_writer_end(&z);
    return 1;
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
int eng_zip_create_list(const char *base_dir, const char *names_nl,
                        const char *zip_path, char *err, size_t errcap)
{
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    remove(zip_path);
    if (!mz_zip_writer_init_file(&z, zip_path, 0)) {
        snprintf(err, errcap, "cannot create zip file");
        return 0;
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
        if (S_ISDIR(st.st_mode)) added = (add_dir_to_zip(&z, base_dir, tok, MZ_DEFAULT_COMPRESSION) == 0);
        else added = mz_zip_writer_add_file(&z, tok, full, NULL, 0, MZ_DEFAULT_COMPRESSION);
        if (!added) { bad = 1; break; }
        any = 1;
    }
    if (bad || !any || !mz_zip_writer_finalize_archive(&z)) {
        mz_zip_writer_end(&z);
        remove(zip_path);
        snprintf(err, errcap, bad ? "zip: an entry could not be added" : "zip: nothing to add");
        return 0;
    }
    mz_zip_writer_end(&z);
    return 1;
}
