/*
 * fm.c — فایل‌منیجر کنسول (لیست/عملیات/دانلود/آپلود/ریشه‌ها)
 * سازگار با GUI اصلی:
 *   GET  /api/fs/ls?path=           → {ok, path, entries:[{n,d,s,t,m}]}
 *   POST /api/mkdir path=&name=     → {ok, path}
 *   POST /api/fs/op  op=mkdir|rename|delete|chmod|copy|move
 *   GET  /api/fmget?path=          → دانلود مستقیم فایل (stream + Range)
 *   POST /api/fs/upload?path=      → آپلود بدنه‌ی خام در مسیر
 *   GET  /api/fs/mounts             → {ok, items:[{k,p,label,t,f}]}
 *   GET  /api/roots                 → {roots:[{kind,label,path}]}
 *   GET  /api/fs/diagnostics        → live uid / path / mount permission probe
 * PS5 roots: /data, /user (read-only), /mnt/usb*, /mnt/ntfs*, /mnt/ext*.
 * Writes are restricted to /data and mounted user storage; system paths remain
 * read-only even when browser pairing is disabled. Host tests use ONIX_FS_ROOT.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>

/* اعلان جلو برای وضعیت عملیات فایل‌منیجر (تعریف کامل پایین‌تر، قبل از onix_fs_op) */
static void fsjob_add_done(uint64_t n);
static int fsjob_cancelled(void);
static void fsjob_set_total(uint64_t t);

const char *onix_data_dir(void);

/* در حالت host ریشه‌ی فایل‌منیجر به دایرکتوری داده محدود است */
#ifdef HOST_BUILD
static const char *fs_root(void)
{
    const char *r = getenv("ONIX_FS_ROOT");
    return (r && *r) ? r : NULL; /* NULL = بدون محدودیت */
}
#endif

static int path_has_parent_component(const char *p)
{
    const char *s = p;
    while (s && *s) {
        while (*s == '/') s++;
        const char *start = s;
        while (*s && *s != '/') s++;
        if ((size_t)(s - start) == 2 && start[0] == '.' && start[1] == '.')
            return 1;
    }
    return 0;
}

static int path_is_within(const char *path, const char *root)
{
    size_t n;
    if (!path || !root || !*path || !*root) return 0;
    n = strlen(root);
    while (n > 1 && root[n - 1] == '/') n--;
    if (n == 1 && root[0] == '/') return path[0] == '/';
    return strncmp(path, root, n) == 0 &&
           (path[n] == '\0' || path[n] == '/');
}

static int indexed_mount_path(const char *path, const char *prefix, int limit)
{
    size_t n = strlen(prefix);
    const char *s;
    char *end = NULL;
    long idx;
    if (strncmp(path, prefix, n) != 0) return 0;
    s = path + n;
    if (!*s) return 0;
    idx = strtol(s, &end, 10);
    if (end == s || idx < 0 || idx >= limit) return 0;
    return *end == '\0' || *end == '/';
}

static int canonical_path_within_root(const char *path, const char *root);
#ifndef HOST_BUILD
static int canonical_path_within_indexed_mount(const char *path,
                                               const char *prefix, int limit);
#endif

int onix_fs_path_allowed(const char *p)
{
    if (!p || p[0] != '/' || path_has_parent_component(p)) return 0;
#ifdef HOST_BUILD
    {
        const char *r = fs_root();
        return !r || !*r || (path_is_within(p, r) && canonical_path_within_root(p, r));
    }
#else
    /* The unauthenticated LAN API may browse user storage and mounted user
     * media, but never arbitrary system paths. Canonicalization blocks
     * symlinks that would escape one of these approved roots. */
    if (path_is_within(p, "/data"))
        return canonical_path_within_root(p, "/data");
    if (path_is_within(p, "/user"))
        return canonical_path_within_root(p, "/user");
    if (!strcmp(p, "/mnt"))
        return canonical_path_within_root(p, "/mnt");
    if (indexed_mount_path(p, "/mnt/usb", 8))
        return canonical_path_within_indexed_mount(p, "/mnt/usb", 8);
    if (indexed_mount_path(p, "/mnt/ntfs", 16))
        return canonical_path_within_indexed_mount(p, "/mnt/ntfs", 16);
    if (indexed_mount_path(p, "/mnt/ext", 2))
        return canonical_path_within_indexed_mount(p, "/mnt/ext", 2);
    return 0;
#endif
}
static int path_matches_root(const char *path, const char *root)
{
    size_t n;
    if (!path || !root) return 0;
    n = strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    return n == strlen(root) && strncmp(path, root, n) == 0;
}

static int indexed_mount_root(const char *path, const char *prefix, int limit)
{
    const char *digits;
    char *end = NULL;
    if (!indexed_mount_path(path, prefix, limit)) return 0;
    digits = path + strlen(prefix);
    (void)strtol(digits, &end, 10);
    if (!end || end == digits) return 0;
    while (*end == '/') end++;
    return *end == '\0';
}

static int is_ps5_storage_root(const char *path)
{
#ifdef HOST_BUILD
    (void)path;
    return 0;
#else
    return path_matches_root(path, "/data") ||
           indexed_mount_root(path, "/mnt/usb", 8) ||
           indexed_mount_root(path, "/mnt/ntfs", 16) ||
           indexed_mount_root(path, "/mnt/ext", 2);
#endif
}

/* On PS5 the remote file manager is deliberately limited to user data and
 * mounted storage for writes. Reads may inspect other paths, but a LAN client
 * cannot modify system partitions through the unauthenticated API. realpath()
 * checks the nearest existing ancestor as well, preventing symlink escapes. */
static int canonical_path_within_root(const char *path, const char *root)
{
    char real_root[4096], candidate[4096], real_candidate[4096];
    if (!realpath(root, real_root)) return 0;
    if (realpath(path, real_candidate))
        return path_is_within(real_candidate, real_root);

    if (snprintf(candidate, sizeof(candidate), "%s", path) >= (int)sizeof(candidate))
        return 0;
    for (;;) {
        char *slash;
        if (realpath(candidate, real_candidate))
            return path_is_within(real_candidate, real_root);
        if (!strcmp(candidate, "/")) break;
        slash = strrchr(candidate, '/');
        if (!slash) break;
        if (slash == candidate) candidate[1] = '\0';
        else *slash = '\0';
    }
    return 0;
}

#ifndef HOST_BUILD
static int canonical_path_within_indexed_mount(const char *path,
                                               const char *prefix, int limit)
{
    char root[64];
    char *end = NULL;
    long idx;
    const char *digits;
    if (!indexed_mount_path(path, prefix, limit)) return 0;
    digits = path + strlen(prefix);
    idx = strtol(digits, &end, 10);
    if (end == digits) return 0;
    if (snprintf(root, sizeof(root), "%s%ld", prefix, idx) >= (int)sizeof(root))
        return 0;
    return canonical_path_within_root(path, root);
}
#endif

int onix_fs_path_writable(const char *p)
{
    if (!onix_fs_path_allowed(p)) return 0;
#ifdef HOST_BUILD
    {
        const char *r = fs_root();
        return !r || !*r || canonical_path_within_root(p, r);
    }
#else
    if (path_is_within(p, "/data"))
        return canonical_path_within_root(p, "/data");
    if (indexed_mount_path(p, "/mnt/usb", 8))
        return canonical_path_within_indexed_mount(p, "/mnt/usb", 8);
    if (indexed_mount_path(p, "/mnt/ntfs", 16))
        return canonical_path_within_indexed_mount(p, "/mnt/ntfs", 16);
    if (indexed_mount_path(p, "/mnt/ext", 2))
        return canonical_path_within_indexed_mount(p, "/mnt/ext", 2);
    return 0;
#endif
}

static void fs_error_json(char *buf, size_t cap, const char *operation,
                          const char *path, int errnum)
{
    char message[640], escaped[800];
    snprintf(message, sizeof(message), "%s '%s' failed: %s (errno %d)",
             operation, path ? path : "", strerror(errnum), errnum);
    onix_json_escape(message, escaped, sizeof(escaped));
    snprintf(buf, cap, "{\"ok\":false,\"error\":\"%s\",\"errno\":%d}",
             escaped, errnum);
}

int onix_fs_ls_json(const char *path, int fast, char *buf, size_t cap)
{
    if (!onix_fs_path_allowed(path)) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"invalid path\"}");
        return 0;
    }
    DIR *d = opendir(path);
    if (!d) {
        int e = errno;
        fs_error_json(buf, cap, "opendir", path, e);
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
        int isdir;
        unsigned long long sz = 0;
        long mt = 0;
        unsigned long md = 0;
        if (fast) {
            /* مسیر سریع GUI: نوع از d_type، بدون stat (اندازه/زمان/مد نامعلوم=۰) */
            unsigned char dt = de->d_type;
            if (dt == DT_DIR) isdir = 1;
            else if (dt == DT_REG || dt == DT_LNK) isdir = 0;
            else if (lstat(full, &st) == 0) isdir = S_ISDIR(st.st_mode);
            else continue;
        } else {
            if (lstat(full, &st) != 0) continue;
            isdir = S_ISDIR(st.st_mode);
            sz = isdir ? 0 : (unsigned long long)st.st_size;
            mt = (long)st.st_mtime;
            md = (unsigned long)(st.st_mode & 07777);
        }
        char ne[600];
        onix_json_escape(de->d_name, ne, sizeof(ne));
        o += (size_t)snprintf(buf + o, cap - o, "%s{\"n\":\"%s\",\"d\":%s,\"s\":%llu,\"t\":%ld,\"m\":%lu}",
            first ? "" : ",", ne,
            isdir ? "true" : "false",
            sz, mt, md);
        first = 0;
    }
    closedir(d);
    /* GUI (fsRO): پوشه‌ی بدون دسترسی نوشتن → readonly=true و خاموشی ویرایش */
    snprintf(buf + o, cap - o, "],\"readonly\":%s}",
             access(path, W_OK) == 0 ? "false" : "true");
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
    if (!path || !*path || !onix_fs_path_writable(path)) {
        snprintf(err, errcap, "folder path is not writable or is outside user storage");
        return 0;
    }
    snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") ? path : "", name);
    if (!onix_fs_path_writable(full)) {
        snprintf(err, errcap, "new folder path is outside writable user storage");
        return 0;
    }
    if (mkdir(full, 0777) != 0) {
        int e = errno;
        if (e == EEXIST) snprintf(err, errcap, "a file with this name already exists");
        else snprintf(err, errcap, "mkdir failed: %s (errno %d)", strerror(e), e);
        return 0;
    }
    snprintf(newpath, cap, "%s", full);
    return 1;
}

/* audit ایمنی: سقف عمق (جلوگیری از stack-overflow با تو‌در‌توهای عمیق)،
 * خطای فرزندان به caller برگردد (نه موفقیت دروغین)، برش snprintf رد شود
 * (مسیر اشتباه هرگز حذف نمی‌شود). lstat یعنی symlink هرگز دنبال نمی‌شود. */
static int rm_rf_depth(const char *path, int depth)
{
    struct stat st;
    if (depth > 64) { errno = ENAMETOOLONG; return -1; }
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        int rc = 0;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char full[4096];
            if (snprintf(full, sizeof(full), "%s/%s", path, de->d_name) >= (int)sizeof(full)) {
                rc = -1; errno = ENAMETOOLONG; continue;
            }
            if (rm_rf_depth(full, depth + 1) != 0) rc = -1;
        }
        closedir(d);
        if (rmdir(path) != 0) rc = -1;
        return rc;
    }
    return unlink(path);
}
static int rm_rf(const char *path) { return rm_rf_depth(path, 0); }

static int copy_file(const char *src, const char *dst)
{
    FILE *a = fopen(src, "rb");
    if (!a) return -1;
    FILE *b = fopen(dst, "wb");
    if (!b) { fclose(a); return -1; }
    char buf[65536];
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0) {
        if (fwrite(buf, 1, n, b) != n) { rc = -1; break; }
        fsjob_add_done(n);
        if (fsjob_cancelled()) { rc = -2; break; }
    }
    fclose(a); fclose(b);
    if (rc == -2) remove(dst);
    return rc;
}

/* audit ایمنی: سقف عمق + برش مسیر رد می‌شود؛ symlink و ویژه‌ها (مثل ‎/dev/zero‎)
 * نه دنبال می‌شوند و نه کپی — فقط پوشه‌ی واقعی و فایل معمولی. */
static int copy_any_depth(const char *src, const char *dst, int depth)
{
    struct stat st;
    if (depth > 64) { errno = ENAMETOOLONG; return -1; }
    if (lstat(src, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        if (mkdir(dst, 0777) != 0 && errno != EEXIST) return -1;
        DIR *d = opendir(src);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char s2[4096], d2[4096];
            if (snprintf(s2, sizeof(s2), "%s/%s", src, de->d_name) >= (int)sizeof(s2) ||
                snprintf(d2, sizeof(d2), "%s/%s", dst, de->d_name) >= (int)sizeof(d2)) {
                closedir(d); errno = ENAMETOOLONG; return -1;
            }
            if (fsjob_cancelled()) { closedir(d); return -2; }
            if (copy_any_depth(s2, d2, depth + 1) != 0) { closedir(d); return -1; }
        }
        closedir(d);
        return 0;
    }
    if (!S_ISREG(st.st_mode)) return 0;   /* symlink/special: رد می‌شود */
    return copy_file(src, dst);
}
static int copy_any(const char *src, const char *dst) { return copy_any_depth(src, dst, 0); }

/* ---------- وضعیت زنده‌ی عملیات فایل‌منیجر (fs/job) ----------
 * عملیات copy/move/zip/unzip/delete در نخ جدا اجرا و با /api/fs/job
 * گزارش می‌شوند تا GUI بتواند در حین کار لغو کند. عملیات سبک
 * (mkdir/rename/chmod) همگام می‌مانند. */
typedef struct {
    pthread_mutex_t mx;
    int running;
    int cancel_req;
    long finished_ms;
    char op[24];
    char error[512];
    uint64_t done, total;
    char state[16];
} fsjob_t;
static fsjob_t FJ = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, "", "", 0, 0, "idle" };

static void fsjob_set_total(uint64_t t)
{
    pthread_mutex_lock(&FJ.mx);
    FJ.total = t;
    pthread_mutex_unlock(&FJ.mx);
}
static void fsjob_add_done(uint64_t n)
{
    pthread_mutex_lock(&FJ.mx);
    FJ.done += n;
    pthread_mutex_unlock(&FJ.mx);
}
static int fsjob_cancelled(void)
{
    pthread_mutex_lock(&FJ.mx);
    int c = FJ.cancel_req;
    pthread_mutex_unlock(&FJ.mx);
    return c;
}
/* کالبک پیشرفت موتورهای zip برای عملیات فایل‌منیجر: لغو و درصد */
int onix_fsjob_progress_cb(uint64_t done, uint64_t total, const char *stage, void *u)
{
    (void)stage; (void)u;
    pthread_mutex_lock(&FJ.mx);
    if (total > 0 && total <= 100000000000ULL) {
        /* total بایتی: done را مستقیم بگیر؛ مصنوعی: تجمعی */
        FJ.total = total;
        FJ.done = done;
    } else {
        FJ.done = done;
    }
    int c = FJ.cancel_req;
    pthread_mutex_unlock(&FJ.mx);
    return c ? 0 : 1;
}

static uint64_t tree_total(const char *path, int depth)
{
    struct stat st;
    if (depth > 32 || stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
    uint64_t tot = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[4096];
        snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        tot += tree_total(full, depth + 1);
    }
    closedir(d);
    return tot;
}

int onix_fsjob_running(void)
{
    pthread_mutex_lock(&FJ.mx);
    int r = FJ.running;
    pthread_mutex_unlock(&FJ.mx);
    return r;
}

long onix_fsjob_last_ms(void)
{
    pthread_mutex_lock(&FJ.mx);
    long r = FJ.finished_ms;
    pthread_mutex_unlock(&FJ.mx);
    return r;
}

void onix_fsjob_cancel(void)
{
    pthread_mutex_lock(&FJ.mx);
    if (FJ.running) FJ.cancel_req = 1;
    pthread_mutex_unlock(&FJ.mx);
}

int onix_fsjob_json(char *out, size_t cap)
{
    pthread_mutex_lock(&FJ.mx);
    char ee[1100], oe[64];
    onix_json_escape(FJ.error, ee, sizeof(ee));
    onix_json_escape(FJ.op, oe, sizeof(oe));
    int n = snprintf(out, cap,
        "{\"ok\":true,\"state\":\"%s\",\"done\":%llu,\"total\":%llu,"
        "\"op\":\"%s\",\"error\":\"%s\"}",
        FJ.state, (unsigned long long)FJ.done, (unsigned long long)FJ.total, oe, ee);
    pthread_mutex_unlock(&FJ.mx);
    return n > 0;
}

typedef struct { char *body; int result; char err[512]; } fsjob_arg_t;
static int onix_fs_op_inner(const char *body, char *err, size_t errcap);

static void *fsjob_worker(void *arg)
{
    fsjob_arg_t *a = (fsjob_arg_t *)arg;
    a->result = onix_fs_op_inner(a->body, a->err, sizeof(a->err));
    pthread_mutex_lock(&FJ.mx);
    FJ.running = 0;
    FJ.finished_ms = onix_now_ms();
    if (FJ.cancel_req && !a->result) snprintf(FJ.state, sizeof(FJ.state), "cancelled");
    else snprintf(FJ.state, sizeof(FJ.state), "%s", a->result ? "done" : "error");
    if (!a->result) snprintf(FJ.error, sizeof(FJ.error), "%s", a->err);
    pthread_mutex_unlock(&FJ.mx);
    /* audit دور۶ (دقت پوشش): شکست عملیات async فایل قبلاً فقط در حافظه‌ی
     * FJ می‌ماند و روی دیسک ثبت نمی‌شد — گزارش کنسول آن را نمی‌دید. */
    if (!a->result)
        onix_debug_error("fsjob", "fs op failed: %s", a->err);
    return NULL;
}

/* audit ایمنی: chmod روی symlink هدف را تغییر می‌دهد — symlink هرگز chmod
 * نمی‌شود؛ سقف عمق و رد برش مسیر مثل rm_rf. */
static int chmod_rf_depth(const char *path, mode_t m, int depth)
{
    struct stat st;
    if (depth > 64) { errno = ENAMETOOLONG; return -1; }
    if (lstat(path, &st) != 0) return -1;
    if (S_ISLNK(st.st_mode)) return 0;
    if (chmod(path, m) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        int rc = 0;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char full[4096];
            if (snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") ? path : "", de->d_name) >= (int)sizeof(full)) {
                rc = -1; errno = ENAMETOOLONG; continue;
            }
            if (chmod_rf_depth(full, m, depth + 1) != 0) rc = -1;
        }
        closedir(d);
        return rc;
    }
    return 0;
}
static int chmod_rf(const char *path, mode_t m) { return chmod_rf_depth(path, m, 0); }

static int onix_fs_op_inner(const char *body, char *err, size_t errcap)
{
    char op[32] = "", path[2048] = "", to[2048] = "", dir[2048] = "", names[2048] = "", mode[32] = "", rec[16] = "";
    onix_form_param(body, "op", op, sizeof(op));
    onix_form_param(body, "path", path, sizeof(path));
    onix_form_param(body, "to", to, sizeof(to));
    onix_form_param(body, "dir", dir, sizeof(dir));
    onix_form_param(body, "names", names, sizeof(names));
    onix_form_param(body, "mode", mode, sizeof(mode));
    onix_form_param(body, "rec", rec, sizeof(rec));

    if (!strcmp(op, "mkdir")) {
        if (!onix_fs_path_writable(path)) { snprintf(err, errcap, "mkdir target is outside writable user storage"); return 0; }
        if (onix_mkdirs(path) != 0) { int e = errno; snprintf(err, errcap, "mkdir failed: %s (errno %d)", strerror(e), e); return 0; }
        return 1;
    }
    if (!strcmp(op, "rename")) {
        if (!onix_fs_path_writable(path) || !onix_fs_path_writable(to) ||
            is_ps5_storage_root(path) || is_ps5_storage_root(to)) {
            snprintf(err, errcap, "rename is limited to writable user-storage paths"); return 0;
        }
        struct stat st;
        if (stat(to, &st) == 0) { snprintf(err, errcap, "a file with this name already exists"); return 0; }
        if (rename(path, to) != 0) { int e = errno; snprintf(err, errcap, "rename failed: %s (errno %d)", strerror(e), e); return 0; }
        return 1;
    }
    if (!strcmp(op, "delete")) {
        if (names[0] && dir[0]) {
            /* حذف چندتایی: dir + names (با جداکننده‌ی \n) */
            if (!onix_fs_path_writable(dir)) { snprintf(err, errcap, "delete directory is outside writable user storage"); return 0; }
            char *save = NULL;
            for (char *nm = strtok_r(names, "\n", &save); nm; nm = strtok_r(NULL, "\n", &save)) {
                if (!*nm || strchr(nm, '/')) continue;
                char full[4096];
                snprintf(full, sizeof(full), "%s/%s", strcmp(dir, "/") ? dir : "", nm);
                if (!onix_fs_path_writable(full)) { snprintf(err, errcap, "delete target is outside writable user storage"); return 0; }
                if (rm_rf(full) != 0) { int e = errno; snprintf(err, errcap, "delete failed: %s (errno %d)", strerror(e), e); return 0; }
            }
            return 1;
        }
        if (!onix_fs_path_writable(path) || !strcmp(path, "/") || is_ps5_storage_root(path)) {
            snprintf(err, errcap, "delete target is outside writable user storage or is a storage root"); return 0;
        }
        if (rm_rf(path) != 0) { int e = errno; snprintf(err, errcap, "delete failed: %s (errno %d)", strerror(e), e); return 0; }
        return 1;
    }
    if (!strcmp(op, "chmod")) {
        if (!onix_fs_path_writable(path) || is_ps5_storage_root(path)) { snprintf(err, errcap, "chmod is limited to writable user-storage files"); return 0; }
        long m = strtol(mode, NULL, 8);
        int recok = (rec[0] == '1' || !strcasecmp(rec, "true"));
        int rcr;
        {
            struct stat lst;
            if (lstat(path, &lst) != 0) { int e = errno; snprintf(err, errcap, "chmod failed: %s (errno %d)", strerror(e), e); return 0; }
            if (S_ISLNK(lst.st_mode)) { snprintf(err, errcap, "chmod on a symbolic link is not allowed"); return 0; }
            rcr = recok ? chmod_rf(path, (mode_t)m) : (chmod(path, (mode_t)m) == 0 ? 0 : -1);
        }
        if (rcr != 0) { int e = errno; snprintf(err, errcap, "chmod failed: %s (errno %d)", strerror(e), e); return 0; }
        return 1;
    }
    if (!strcmp(op, "copy") || !strcmp(op, "move")) {
        if (!onix_fs_path_allowed(path) || !onix_fs_path_writable(to) ||
            (!strcmp(op, "move") && (!onix_fs_path_writable(path) || is_ps5_storage_root(path)))) {
            snprintf(err, errcap, "copy/move target is outside writable user storage"); return 0;
        }
        char dst[4096];
        struct stat st;
        if (stat(to, &st) == 0 && S_ISDIR(st.st_mode)) {
            const char *base = strrchr(path, '/');
            snprintf(dst, sizeof(dst), "%s/%s", to, base ? base + 1 : path);
        } else {
            snprintf(dst, sizeof(dst), "%s", to);
        }
        if (!onix_fs_path_writable(dst)) { snprintf(err, errcap, "copy destination is outside writable user storage"); return 0; }
        {
            /* audit ایمنی: کپی روی خودش = truncate قبل از خواندن = از بین رفتن فایل */
            char rp1[4096], rp2[4096];
            if (realpath(path, rp1) && realpath(dst, rp2) && !strcmp(rp1, rp2)) {
                snprintf(err, errcap, "source and destination are the same file"); return 0;
            }
        }
        if (copy_any(path, dst) != 0) { int e = errno; snprintf(err, errcap, "copy failed: %s (errno %d)", strerror(e), e); return 0; }
        if (!strcmp(op, "move") && rm_rf(path) != 0) { int e = errno; snprintf(err, errcap, "move cleanup failed: %s (errno %d)", strerror(e), e); return 0; }
        return 1;
    }
    /* zip/unzip — قرارداد GUI: zip {dir,names,to,over} / unzip {path,to,password} */
    if (!strcmp(op, "zip")) {
        char names[4096], over[8];
        onix_form_param(body, "names", names, sizeof(names));
        onix_form_param(body, "over", over, sizeof(over));
        if (!to[0] || !dir[0] || !names[0]) { snprintf(err, errcap, "zip needs dir, names and to"); return 0; }
        if (!onix_fs_path_allowed(dir) || !onix_fs_path_writable(to)) { snprintf(err, errcap, "zip output is outside writable user storage"); return 0; }
        struct stat st;
        if (strcmp(over, "1") && stat(to, &st) == 0) {
            snprintf(err, errcap, "a file with this name already exists");
            return 0;
        }
        {
            int ok = eng_zip_create_list_cb(dir, names, to,
                       (eng_progress_cb)onix_fsjob_progress_cb, NULL, err, errcap);
            return ok;
        }
    }
    if (!strcmp(op, "unzip")) {
        if (!path[0] || !onix_fs_path_allowed(path)) { snprintf(err, errcap, "invalid path"); return 0; }
        char dst[2048];
        snprintf(dst, sizeof(dst), "%s", to);
        if (!dst[0]) {
            snprintf(dst, sizeof(dst), "%s", path);
            size_t l = strlen(dst);
            if (l > 4 && !strcasecmp(dst + l - 4, ".zip")) dst[l - 4] = 0;
        }
        if (!onix_fs_path_writable(dst)) { snprintf(err, errcap, "unzip output is outside writable user storage"); return 0; }
        /* password: موتور zip رابطه‌ی رمز ندارد (miniz بدون decryption) — اگر password
         * داده شده و شکست خورد، دلیل را صادقانه گزارش می‌کنیم. */
        char pw[256];
        onix_form_param(body, "password", pw, sizeof(pw));
        if (eng_zip_extract_cb(path, dst, (eng_progress_cb)onix_fsjob_progress_cb, NULL, err, errcap)) return 1;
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

int onix_fs_op(const char *body, char *err, size_t errcap)
{
    char op[32] = "";
    onix_form_param(body, "op", op, sizeof(op));
    int heavy = !strcmp(op, "copy") || !strcmp(op, "move") || !strcmp(op, "zip") ||
                !strcmp(op, "unzip") || !strcmp(op, "delete");
    if (!heavy) return onix_fs_op_inner(body, err, errcap);

    fsjob_arg_t *a = (fsjob_arg_t *)calloc(1, sizeof(*a));
    if (!a) { snprintf(err, errcap, "out of memory"); return 0; }
    a->body = strdup(body ? body : "");
    pthread_mutex_lock(&FJ.mx);
    if (FJ.running) {
        pthread_mutex_unlock(&FJ.mx);
        snprintf(err, errcap, "another file operation is running");
        free(a->body);
        free(a);
        return 0;
    }
    FJ.running = 1;
    FJ.cancel_req = 0;
    FJ.done = 0;
    FJ.total = 0;
    FJ.error[0] = 0;
    snprintf(FJ.op, sizeof(FJ.op), "%s", op);
    snprintf(FJ.state, sizeof(FJ.state), "running");
    pthread_mutex_unlock(&FJ.mx);

    /* مجموع بایت برای درصد: copy/move از مبدأ، unzip/zip از آرشیو/درخت */
    {
        char path[2048] = "", to[2048] = "", dir[2048] = "";
        onix_form_param(body, "path", path, sizeof(path));
        onix_form_param(body, "to", to, sizeof(to));
        onix_form_param(body, "dir", dir, sizeof(dir));
        if ((!strcmp(op, "copy") || !strcmp(op, "move")) && path[0])
            fsjob_set_total(tree_total(path, 0));
        else if (!strcmp(op, "unzip") && path[0]) {
            struct stat st;
            if (stat(path, &st) == 0) fsjob_set_total((uint64_t)st.st_size);
        } else if (!strcmp(op, "zip") && dir[0])
            fsjob_set_total(tree_total(dir, 0));
        else if (!strcmp(op, "delete") && path[0])
            fsjob_set_total(tree_total(path, 0));
    }

    pthread_t th;
    if (pthread_create(&th, NULL, fsjob_worker, a) != 0) {
        pthread_mutex_lock(&FJ.mx);
        FJ.running = 0;
        snprintf(FJ.state, sizeof(FJ.state), "error");
        snprintf(FJ.error, sizeof(FJ.error), "cannot start file worker");   /* audit دور۹: قبلاً FJ.error خالی می‌ماند */
        pthread_mutex_unlock(&FJ.mx);
        onix_debug_error("fsjob", "cannot start file worker");
        snprintf(err, errcap, "cannot start file worker");
        free(a->body);
        free(a);
        return 0;
    }
    pthread_detach(th);
    /* GUI با /api/fs/job ناظر است؛ پاسخ سریع ok */
    return 1;
}

static void mount_space(const char *path, unsigned long long *total,
                       unsigned long long *free_bytes)
{
    struct statvfs sv;
    *total = 0;
    *free_bytes = 0;
    if (statvfs(path, &sv) != 0) return;
    uint64_t unit = sv.f_frsize ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
    *total = (unsigned long long)((uint64_t)sv.f_blocks * unit);
    *free_bytes = (unsigned long long)((uint64_t)sv.f_bavail * unit);
}

static void add_mount_item(char *buf, size_t cap, size_t *o, int *first,
                           const char *k, const char *p, const char *label)
{
    char pe[600], le[300];
    unsigned long long total, free_bytes;
    size_t avail;
    int n;
    mount_space(p, &total, &free_bytes);
    onix_json_escape(p, pe, sizeof(pe));
    onix_json_escape(label, le, sizeof(le));
    avail = *o < cap ? cap - *o : 0;
    n = snprintf(buf + *o, avail,
                 "%s{\"k\":\"%s\",\"p\":\"%s\",\"label\":\"%s\",\"t\":%llu,\"f\":%llu}",
                 *first ? "" : ",", k, pe, le, total, free_bytes);
    if (n > 0) *o += (size_t)n < avail ? (size_t)n : avail;
    *first = 0;
}

static int fs_directory_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Mount directories can be pre-created under /mnt. Compare device IDs with
 * /mnt so empty placeholders are not reported as attached volumes. */
static int fs_is_mounted_dir(const char *path)
{
    struct stat st, parent;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
    if (stat("/mnt", &parent) != 0) return 0;
    return st.st_dev != parent.st_dev;
}

static void add_root_item(char *buf, size_t cap, size_t *o, int *first,
                          const char *kind, const char *label, const char *path)
{
    char le[300], pe[600];
    size_t avail;
    int n;
    onix_json_escape(label, le, sizeof(le));
    onix_json_escape(path, pe, sizeof(pe));
    avail = *o < cap ? cap - *o : 0;
    n = snprintf(buf + *o, avail, "%s{\"kind\":\"%s\",\"label\":\"%s\",\"path\":\"%s\"}",
                 *first ? "" : ",", kind, le, pe);
    if (n > 0) *o += (size_t)n < avail ? (size_t)n : avail;
    *first = 0;
}

int onix_fs_mounts_json(char *buf, size_t cap)
{
    size_t o = 0;
    int first = 1;
    o += (size_t)snprintf(buf + o, cap - o, "{\"ok\":true,\"items\":[");
#ifdef HOST_BUILD
    add_mount_item(buf, cap, &o, &first, "data", onix_data_dir(), "data");
    {
        const char *r = fs_root();
        if (r && *r) add_mount_item(buf, cap, &o, &first, "data", r, "root");
    }
#else
    /* Contract expected by webui/index.html: data / usb / ssd, with t=total
       and f=available bytes. Earlier code returned hdd/ext and omitted t/f. */
    add_mount_item(buf, cap, &o, &first, "data", "/data", "internal");
    if (fs_directory_exists("/data/homebrew"))
        add_mount_item(buf, cap, &o, &first, "home", "/data/homebrew", "Homebrew");
    for (int i = 0; i < 8; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/usb%d", i);
        if (fs_is_mounted_dir(p))
            add_mount_item(buf, cap, &o, &first, "usb", p, p);
    }
    /* NTFS volumes are exposed by current loaders under /mnt/ntfsN. */
    for (int i = 0; i < 16; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/ntfs%d", i);
        if (fs_is_mounted_dir(p))
            add_mount_item(buf, cap, &o, &first, "usb", p, p);
    }
    for (int i = 0; i < 2; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/mnt/ext%d", i);
        if (fs_is_mounted_dir(p))
            add_mount_item(buf, cap, &o, &first, "ssd", p, p);
    }
#endif
    if (o < cap) snprintf(buf + o, cap - o, "]}");
    return 1;
}

int onix_fs_roots_json(char *buf, size_t cap)
{
    size_t o = 0;
    int first = 1;
    o += (size_t)snprintf(buf + o, cap - o, "{\"roots\":[");
#ifdef HOST_BUILD
    add_root_item(buf, cap, &o, &first, "data", "Internal data", onix_data_dir());
    {
        const char *r = fs_root();
        if (r && *r) add_root_item(buf, cap, &o, &first, "data", "Test root", r);
    }
#else
    /* /data is the normal writable user-data area; /user is exposed only
       when the payload can actually enumerate it (read-only in the manager). */
    if (fs_directory_exists("/data"))
        add_root_item(buf, cap, &o, &first, "data", "Internal storage", "/data");
    if (fs_directory_exists("/data/homebrew"))
        add_root_item(buf, cap, &o, &first, "home", "Homebrew", "/data/homebrew");
    if (fs_directory_exists("/user"))
        add_root_item(buf, cap, &o, &first, "user", "User storage (read-only)", "/user");
    for (int i = 0; i < 8; i++) {
        char p[32], label[32];
        snprintf(p, sizeof(p), "/mnt/usb%d", i);
        snprintf(label, sizeof(label), "USB %d", i);
        if (fs_is_mounted_dir(p))
            add_root_item(buf, cap, &o, &first, "usb", label, p);
    }
    for (int i = 0; i < 16; i++) {
        char p[32], label[32];
        snprintf(p, sizeof(p), "/mnt/ntfs%d", i);
        snprintf(label, sizeof(label), "NTFS USB %d", i);
        if (fs_is_mounted_dir(p))
            add_root_item(buf, cap, &o, &first, "usb", label, p);
    }
    for (int i = 0; i < 2; i++) {
        char p[32], label[32];
        snprintf(p, sizeof(p), "/mnt/ext%d", i);
        snprintf(label, sizeof(label), "M.2 SSD %d", i);
        if (fs_is_mounted_dir(p))
            add_root_item(buf, cap, &o, &first, "ext", label, p);
    }
#endif
    if (o < cap) snprintf(buf + o, cap - o, "]}");
    return 1;
}

/* A lightweight live probe, useful for distinguishing a missing mount from
 * a sandbox/permission failure on the actual PS5 process. */
static void add_fs_probe(char *buf, size_t cap, size_t *o, int *first,
                         const char *path)
{
    struct stat st;
    struct statvfs sv;
    DIR *d = NULL;
    int exists = 0, is_dir = 0, listable = 0, readable = 0, writable = 0;
    unsigned mode = 0, owner_uid = 0, owner_gid = 0;
    int errnum = 0, n;
    unsigned long long total = 0, free_bytes = 0;
    char pe[600], ee[256];
    if (stat(path, &st) == 0) {
        exists = 1;
        is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        mode = (unsigned)(st.st_mode & 07777);
        owner_uid = (unsigned)st.st_uid;
        owner_gid = (unsigned)st.st_gid;
        readable = access(path, R_OK) == 0;
        writable = access(path, W_OK) == 0;
        if (is_dir) {
            d = opendir(path);
            if (d) { listable = 1; closedir(d); }
            else errnum = errno;
        }
        if (statvfs(path, &sv) == 0) {
            uint64_t unit = sv.f_frsize ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
            total = (unsigned long long)((uint64_t)sv.f_blocks * unit);
            free_bytes = (unsigned long long)((uint64_t)sv.f_bavail * unit);
        } else if (!errnum) errnum = errno;
    } else errnum = errno;
    onix_json_escape(path, pe, sizeof(pe));
    onix_json_escape(errnum ? strerror(errnum) : "", ee, sizeof(ee));
    n = snprintf(buf + *o, *o < cap ? cap - *o : 0,
        "%s{\"path\":\"%s\",\"exists\":%s,\"directory\":%s,\"readable\":%s,"
        "\"writable\":%s,\"listable\":%s,\"mode\":%u,\"owner_uid\":%u,\"owner_gid\":%u,\"total\":%llu,\"free\":%llu,"
        "\"errno\":%d,\"error\":\"%s\"}",
        *first ? "" : ",", pe,
        exists ? "true" : "false", is_dir ? "true" : "false",
        readable ? "true" : "false", writable ? "true" : "false",
        listable ? "true" : "false", mode, owner_uid, owner_gid, total, free_bytes, errnum, ee);
    if (n > 0) *o += (size_t)n < cap - *o ? (size_t)n : cap - *o;
    *first = 0;
}

int onix_fs_diagnostics_json(char *buf, size_t cap)
{
    char paths[40][64];
    size_t count = 0, o = 0;
    int first = 1;
    snprintf(paths[count++], sizeof(paths[0]), "/");
    snprintf(paths[count++], sizeof(paths[0]), "/data");
    snprintf(paths[count++], sizeof(paths[0]), "/data/homebrew");
    snprintf(paths[count++], sizeof(paths[0]), "/data/onixhub");
    snprintf(paths[count++], sizeof(paths[0]), "/data/onixhub/app_mode");
    snprintf(paths[count++], sizeof(paths[0]), "/user");
    snprintf(paths[count++], sizeof(paths[0]), "/mnt");
    for (int i = 0; i < 8; i++)
        snprintf(paths[count++], sizeof(paths[0]), "/mnt/usb%d", i);
    for (int i = 0; i < 16; i++)
        snprintf(paths[count++], sizeof(paths[0]), "/mnt/ntfs%d", i);
    for (int i = 0; i < 2; i++)
        snprintf(paths[count++], sizeof(paths[0]), "/mnt/ext%d", i);

    o += (size_t)snprintf(buf + o, cap - o,
        "{\"ok\":true,\"uid\":%u,\"euid\":%u,\"gid\":%u,\"egid\":%u,\"paths\":[",
        (unsigned)getuid(), (unsigned)geteuid(), (unsigned)getgid(), (unsigned)getegid());
    for (size_t i = 0; i < count; i++)
        add_fs_probe(buf, cap, &o, &first, paths[i]);
    if (o < cap) snprintf(buf + o, cap - o, "]}");
    return 1;
}
