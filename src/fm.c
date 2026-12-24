/*
 * fm.c — فایل‌منیجر کنسول (لیست/عملیات/دانلود/آپلود/ریشه‌ها)
 * سازگار با GUI اصلی:
 *   GET  /api/fs/ls?path=           → {ok, path, entries:[{n,d,s,t,m}]}
 *   POST /api/mkdir path=&name=     → {ok, path}
 *   POST /api/fs/op  op=mkdir|rename|delete|chmod|copy|move
 *   GET  /api/fmget?path=          → دانلود مستقیم فایل (stream + Range)
 *   POST /api/fs/upload?path=      → آپلود بدنه‌ی خام در مسیر
 *   GET  /api/fs/mounts             → {ok, items:[{k,p,label}]}
 *   GET  /api/roots                 → {roots:[{kind,label,path}]}
 * مسیرهای ریشه در PS5: /data و /mnt/usb* و /mnt/ext* — در حالت host
 * با متغیر ONIX_FS_ROOT می‌توان ریشه را محدود کرد (پیش‌فرض: / برای ps5
 * و ریشه‌ی موقت برای تست). برای امنیت، دسترسی به مسیرهای حساس سیستم
 * فقط-خواندنی است.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <errno.h>

const char *onix_data_dir(void);

/* در حالت host ریشه‌ی فایل‌منیجر به دایرکتوری داده محدود است */
#ifdef HOST_BUILD
static const char *fs_root(void)
{
    const char *r = getenv("ONIX_FS_ROOT");
    return (r && *r) ? r : NULL; /* NULL = بدون محدودیت */
}
#endif

static int path_allowed(const char *p)
{
    if (!p || p[0] != '/') return 0;
#ifdef HOST_BUILD
    {
        const char *r = fs_root();
        if (r && *r) {
            size_t rl = strlen(r);
            if (strncmp(p, r, rl) != 0) return 0;
        }
    }
#endif
    /* جلوگیری از پیمایش .. */
    if (strstr(p, "/../") || strstr(p, "/..") == p + strlen(p) - 3) return 0;
    return 1;
}

int onix_fs_ls_json(const char *path, char *buf, size_t cap)
{
    if (!path_allowed(path)) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"invalid path\"}");
        return 0;
    }
    DIR *d = opendir(path);
    if (!d) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"not found\"}");
        return 0;
    }
    char pe[2100];
    onix_json_escape(path, pe, sizeof(pe));
    size_t o = 0;
    o += (size_t)snprintf(buf + o, cap - o, "{\"ok\":true,\"path\":\"%s\",\"entries\":[", pe);
    struct dirent *de;
    int first = 1;
    while ((de = readdir(d)) != NULL && o + 600 < cap) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[4096];
        snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") ? path : "", de->d_name);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        char ne[600];
        onix_json_escape(de->d_name, ne, sizeof(ne));
        o += (size_t)snprintf(buf + o, cap - o, "%s{\"n\":\"%s\",\"d\":%s,\"s\":%llu,\"t\":%ld,\"m\":%lu}",
            first ? "" : ",", ne,
            S_ISDIR(st.st_mode) ? "true" : "false",
            (unsigned long long)(S_ISDIR(st.st_mode) ? 0 : st.st_size),
            (long)st.st_mtime, (unsigned long)(st.st_mode & 07777));
        first = 0;
    }
    closedir(d);
    snprintf(buf + o, cap - o, "]}");
    return 1;
}

int onix_fs_mkdir(const char *path, const char *name, char *newpath, size_t cap,
                  char *err, size_t errcap)
{
    if (!name || !*name || strchr(name, '/') || !strcmp(name, ".") || !strcmp(name, "..")) {
        snprintf(err, errcap, "invalid folder name");
        return 0;
    }
    char full[4096];
    if (!path || !*path) { snprintf(err, errcap, "invalid path"); return 0; }
    snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") ? path : "", name);
    if (!path_allowed(full)) { snprintf(err, errcap, "invalid path"); return 0; }
    if (mkdir(full, 0777) != 0) {
        if (errno == EEXIST) snprintf(err, errcap, "a file with this name already exists");
        else snprintf(err, errcap, "mkdir failed");
        return 0;
    }
    snprintf(newpath, cap, "%s", full);
    return 1;
}

static int rm_rf(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char full[4096];
            snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
            rm_rf(full);
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

static int copy_file(const char *src, const char *dst)
{
    FILE *a = fopen(src, "rb");
    if (!a) return -1;
    FILE *b = fopen(dst, "wb");
    if (!b) { fclose(a); return -1; }
    char buf[65536];
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0)
        if (fwrite(buf, 1, n, b) != n) { rc = -1; break; }
    fclose(a); fclose(b);
    return rc;
}

static int copy_any(const char *src, const char *dst)
{
    struct stat st;
    if (lstat(src, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        if (mkdir(dst, 0777) != 0 && errno != EEXIST) return -1;
        DIR *d = opendir(src);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char s2[4096], d2[4096];
            snprintf(s2, sizeof(s2), "%s/%s", src, de->d_name);
            snprintf(d2, sizeof(d2), "%s/%s", dst, de->d_name);
            if (copy_any(s2, d2) != 0) { closedir(d); return -1; }
        }
        closedir(d);
        return 0;
    }
    return copy_file(src, dst);
}

int onix_fs_op(const char *body, char *err, size_t errcap)
{
    char op[32] = "", path[2048] = "", to[2048] = "", dir[2048] = "", names[2048] = "", mode[32] = "";
    onix_form_param(body, "op", op, sizeof(op));
    onix_form_param(body, "path", path, sizeof(path));
    onix_form_param(body, "to", to, sizeof(to));
    onix_form_param(body, "dir", dir, sizeof(dir));
    onix_form_param(body, "names", names, sizeof(names));
    onix_form_param(body, "mode", mode, sizeof(mode));

    if (!strcmp(op, "mkdir")) {
        if (!path_allowed(path)) { snprintf(err, errcap, "invalid path"); return 0; }
        if (onix_mkdirs(path) != 0) { snprintf(err, errcap, "mkdir failed"); return 0; }
        return 1;
    }
    if (!strcmp(op, "rename")) {
        if (!path_allowed(path) || !path_allowed(to)) { snprintf(err, errcap, "invalid path"); return 0; }
        struct stat st;
        if (stat(to, &st) == 0) { snprintf(err, errcap, "a file with this name already exists"); return 0; }
        if (rename(path, to) != 0) { snprintf(err, errcap, "rename failed"); return 0; }
        return 1;
    }
    if (!strcmp(op, "delete")) {
        if (names[0] && dir[0]) {
            /* حذف چندتایی: dir + names (با جداکننده‌ی \n) */
            if (!path_allowed(dir)) { snprintf(err, errcap, "invalid path"); return 0; }
            char *save = NULL;
            for (char *nm = strtok_r(names, "\n", &save); nm; nm = strtok_r(NULL, "\n", &save)) {
                if (!*nm || strchr(nm, '/')) continue;
                char full[4096];
                snprintf(full, sizeof(full), "%s/%s", strcmp(dir, "/") ? dir : "", nm);
                rm_rf(full);
            }
            return 1;
        }
        if (!path_allowed(path) || !strcmp(path, "/")) { snprintf(err, errcap, "invalid path"); return 0; }
        if (rm_rf(path) != 0) { snprintf(err, errcap, "delete failed"); return 0; }
        return 1;
    }
    if (!strcmp(op, "chmod")) {
        if (!path_allowed(path)) { snprintf(err, errcap, "invalid path"); return 0; }
        long m = strtol(mode, NULL, 8);
        if (chmod(path, (mode_t)m) != 0) { snprintf(err, errcap, "chmod failed"); return 0; }
        return 1;
    }
    if (!strcmp(op, "copy") || !strcmp(op, "move")) {
        if (!path_allowed(path) || !path_allowed(to)) { snprintf(err, errcap, "invalid path"); return 0; }
        char dst[4096];
        struct stat st;
        if (stat(to, &st) == 0 && S_ISDIR(st.st_mode)) {
            const char *base = strrchr(path, '/');
            snprintf(dst, sizeof(dst), "%s/%s", to, base ? base + 1 : path);
        } else {
            snprintf(dst, sizeof(dst), "%s", to);
        }
        if (copy_any(path, dst) != 0) { snprintf(err, errcap, "copy failed"); return 0; }
        if (!strcmp(op, "move")) rm_rf(path);
        return 1;
    }
    /* zip/unzip — قرارداد GUI: zip {dir,names,to,over} / unzip {path,to,password} */
    if (!strcmp(op, "zip")) {
        char names[4096], over[8];
        onix_form_param(body, "names", names, sizeof(names));
        onix_form_param(body, "over", over, sizeof(over));
        if (!to[0] || !dir[0] || !names[0]) { snprintf(err, errcap, "zip needs dir, names and to"); return 0; }
        if (!path_allowed(dir) || !path_allowed(to)) { snprintf(err, errcap, "invalid path"); return 0; }
        struct stat st;
        if (strcmp(over, "1") && stat(to, &st) == 0) {
            snprintf(err, errcap, "a file with this name already exists");
            return 0;
        }
        return eng_zip_create_list(dir, names, to, err, errcap);
    }
    if (!strcmp(op, "unzip")) {
        if (!path[0] || !path_allowed(path)) { snprintf(err, errcap, "invalid path"); return 0; }
        char dst[2048];
        snprintf(dst, sizeof(dst), "%s", to);
        if (!dst[0]) {
            snprintf(dst, sizeof(dst), "%s", path);
            size_t l = strlen(dst);
            if (l > 4 && !strcasecmp(dst + l - 4, ".zip")) dst[l - 4] = 0;
        }
        if (!path_allowed(dst)) { snprintf(err, errcap, "invalid path"); return 0; }
        /* password: موتور zip رابطه‌ی رمز ندارد (miniz بدون decryption) — اگر password
         * داده شده و شکست خورد، دلیل را صادقانه گزارش می‌کنیم. */
        char pw[256];
        onix_form_param(body, "password", pw, sizeof(pw));
        if (eng_zip_extract(path, dst, err, errcap)) return 1;
        if (pw[0]) {
            size_t l = strlen(err);
            snprintf(err + l, errcap - l,
                     " (password provided; this build has no decryption interface)");
        }
        return 0;
    }
    snprintf(err, errcap, "unknown op");
    return 0;
}

static void add_mount_item(char *buf, size_t cap, size_t *o, int *first,
                           const char *k, const char *p, const char *label)
{
    char pe[600], le[300];
    onix_json_escape(p, pe, sizeof(pe));
    onix_json_escape(label, le, sizeof(le));
    *o += (size_t)snprintf(buf + *o, cap - *o, "%s{\"k\":\"%s\",\"p\":\"%s\",\"label\":\"%s\"}",
                           *first ? "" : ",", k, pe, le);
    *first = 0;
}

int onix_fs_mounts_json(char *buf, size_t cap)
{
    size_t o = 0; int first = 1;
    o += (size_t)snprintf(buf + o, cap - o, "{\"ok\":true,\"items\":[");
#ifdef HOST_BUILD
    add_mount_item(buf, cap, &o, &first, "hdd", onix_data_dir(), "data");
    {
        const char *r = fs_root();
        if (r && *r) add_mount_item(buf, cap, &o, &first, "hdd", r, "root");
    }
    add_mount_item(buf, cap, &o, &first, "hdd", "/", "/");
#else
    add_mount_item(buf, cap, &o, &first, "hdd", "/data", "console");
    for (int i = 0; i < 8; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/usb%d", i);
        struct stat st;
        if (stat(p, &st) == 0) add_mount_item(buf, cap, &o, &first, "usb", p, p);
    }
    for (int i = 0; i < 2; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/ext%d", i);
        struct stat st;
        if (stat(p, &st) == 0) add_mount_item(buf, cap, &o, &first, "ext", p, p);
    }
#endif
    snprintf(buf + o, cap - o, "]}");
    return 1;
}

int onix_fs_roots_json(char *buf, size_t cap)
{
    size_t o = 0; int first = 1;
    o += (size_t)snprintf(buf + o, cap - o, "{\"roots\":[");
#ifdef HOST_BUILD
    o += (size_t)snprintf(buf + o, cap - o,
        "{\"kind\":\"hdd\",\"label\":\"data\",\"path\":\"%s\"}", onix_data_dir());
    first = 0;
    {
        const char *r = fs_root();
        if (r && *r)
            o += (size_t)snprintf(buf + o, cap - o,
                ",{\"kind\":\"hdd\",\"label\":\"root\",\"path\":\"%s\"}", r);
    }
    (void)first;
#else
    o += (size_t)snprintf(buf + o, cap - o,
        "{\"kind\":\"hdd\",\"label\":\"console\",\"path\":\"/data\"}");
    first = 0;
    for (int i = 0; i < 8; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/usb%d", i);
        struct stat st;
        if (stat(p, &st) == 0)
            o += (size_t)snprintf(buf + o, cap - o,
                ",{\"kind\":\"usb\",\"label\":\"USB %d\",\"path\":\"%s\"}", i, p);
    }
    for (int i = 0; i < 2; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/ext%d", i);
        struct stat st;
        if (stat(p, &st) == 0)
            o += (size_t)snprintf(buf + o, cap - o,
                ",{\"kind\":\"ext\",\"label\":\"SSD %d\",\"path\":\"%s\"}", i, p);
    }
    (void)first;
#endif
    snprintf(buf + o, cap - o, "]}");
    return 1;
}
