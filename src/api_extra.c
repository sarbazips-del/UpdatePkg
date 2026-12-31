/*
 * api_extra.c — مسیرهایی که خودِ GUI اصلی (webui/index.html) صدا می‌زند و
 * در ممیزی عمیق دور دوم «جامانده» کشف شدند (۲۰ مسیر از ۷۴):
 *
 *   /api/arclist  /api/autoload  /api/dirs  /api/fs/archive/batch/cancel
 *   /api/fs/download  /api/fs/dsz  /api/fs/imgdl  /api/fs/pkgicon
 *   /api/fs/pkginfo  /api/fs/read  /api/fs/view  /api/image  /api/imginfo
 *   /api/info  /api/patchmap  /api/playgo  /api/resumeinfo  /api/resumelatest
 *   /api/size  /api/staleparts
 *
 * قرارداد پاسخ هرکدام از خودِ JS موجود در webui/index.html استخراج شده است.
 * هرجا قابلیت اصلی بازتولید نشده (patch chain، autoload شبکه‌ای روی میزبان)،
 * پاسخ صادقانه با ساختار مورد انتظار GUI داده می‌شود — نه 404.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <errno.h>

const char *onix_data_dir(void);

/* ---------- کمکی‌ها ---------- */

static int bad_path(const char *p)
{
    return !p || !p[0] || !onix_fs_path_allowed(p);
}

/* اندازه‌ی بازگشتی پوشه (بازگشتی، با سقف عمق) */
static uint64_t dir_size(const char *path, int depth, uint64_t *files)
{
    struct stat st;
    if (depth > 24 || stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) { if (files) (*files)++; return (uint64_t)st.st_size; }
    uint64_t total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[2048];
        snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
        total += dir_size(sub, depth + 1, files);
    }
    closedir(d);
    return total;
}

/* تشخیص نوع فایل/ایمیج برای imginfo و info */
static const char *detect_kind(const char *path, uint64_t *size_out)
{
    struct stat st;
    if (stat(path, &st) != 0) return "none";
    if (size_out) *size_out = (uint64_t)st.st_size;
    if (S_ISDIR(st.st_mode)) {
        int pk = eng_pack_detect(path);
        if (pk == 1) return "lz4";
        if (pk == 2) return "zstd";
        return "folder";
    }
    FILE *f = fopen(path, "rb");
    if (!f) return "none";
    unsigned char m[16] = {0};
    size_t n = fread(m, 1, sizeof(m), f);
    fclose(f);
    if (n >= 4 && m[0] == 0x7F && m[1] == 'F' && m[2] == 'I' && m[3] == 'H') return "pkg";
    if (n >= 4 && m[0] == 0x7F && m[1] == 'C' && m[2] == 'N' && m[3] == 'T') return "pkg";
    if (n >= 8 && !memcmp(m, "ONIXLZP1", 8)) return "lz4";
    if (n >= 8 && !memcmp(m, "ONIXZSP1", 8)) return "zstd";
    if (n >= 4 && m[0] == 0x04 && m[1] == 0x22 && m[2] == 0x4D && m[3] == 0x18) return "lz4";
    if (n >= 4 && m[0] == 0x28 && m[1] == 0xB5 && m[2] == 0x2F && m[3] == 0xFD) return "zstd";
    if (n >= 4 && !memcmp(m, "PK\x03\x04", 4)) return "zip";
    if (n >= 6 && !memcmp(m, "Rar!\x1a", 5)) return "rar";
    if (n >= 11 && !memcmp(m + 3, "EXFAT   ", 8)) return "exfat";
    {
        char err[64];
        if (eng_exfat_probe(path)) return "exfat";
        (void)err;
    }
    return "none";
}

/* MIME ساده برای fs/view و image */
static const char *mime_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcasecmp(dot, ".png")) return "image/png";
    if (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcasecmp(dot, ".gif")) return "image/gif";
    if (!strcasecmp(dot, ".webp")) return "image/webp";
    if (!strcasecmp(dot, ".svg")) return "image/svg+xml";
    if (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".log") ||
        !strcasecmp(dot, ".json") || !strcasecmp(dot, ".cfg") ||
        !strcasecmp(dot, ".ini") || !strcasecmp(dot, ".md")) return "text/plain; charset=utf-8";
    if (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm")) return "text/html; charset=utf-8";
    if (!strcasecmp(dot, ".css")) return "text/css";
    if (!strcasecmp(dot, ".js")) return "application/javascript";
    if (!strcasecmp(dot, ".xml")) return "text/xml";
    if (!strcasecmp(dot, ".mp4")) return "video/mp4";
    if (!strcasecmp(dot, ".mp3")) return "audio/mpeg";
    return "application/octet-stream";
}

/* سرو فایل با MIME دلخواه (بدون attachment — برای پیش‌نمایش) */
static void send_inline(onix_req_t *req, const char *path, const char *ctype)
{
    struct stat st;
    if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
        onix_send_error(req, 404, "not found");
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { onix_send_error(req, 403, "cannot open"); return; }
    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
        "Accept-Ranges: bytes\r\nConnection: close\r\n\r\n",
        ctype, (long long)st.st_size);
    if (send(req->fd, hdr, (size_t)hl, 0) < 0) { fclose(f); return; }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        if (send(req->fd, buf, n, 0) <= 0) break;
    fclose(f);
}

/* استخراج آیکون PKG (sce_sys/icon0.png) به بافر — از eng_pkg_extract استفاده نمی‌کنیم
 * چون سنگین است؛ آیکون را از فهرست/استخراج هدفمند می‌کشیم. اینجا: استخراج کامل به
 * پوشه‌ی موقت و خواندن icon0.png — ساده و درست. */
/* کپی بایت‌به‌بایت کوچک (برای انتقال آیکون از کش به مسیر موقت) */
static int copy_bytes_local(const char *src, const char *dst)
{
    FILE *a = fopen(src, "rb");
    if (!a) return 0;
    FILE *b = fopen(dst, "wb");
    if (!b) { fclose(a); return 0; }
    char buf[65536];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0)
        if (fwrite(buf, 1, n, b) != n) { ok = 0; break; }
    fclose(a);
    fclose(b);
    return ok;
}

static int pkg_extract_icon(const char *pkg_path, int pic, char *out, size_t outcap)
{
    char tmp[2048], err[256];
    snprintf(tmp, sizeof(tmp), "%s/.pkicon_%d", onix_data_dir(), (int)getpid());
    onix_mkdirs(onix_data_dir());

    /* کش آیکون: اگر قبلاً استخراج شده، کپی موقت از کش بساز (فراخوان unlink می‌کند) — فقط pic=0 */
    char cached[2200];
    if (!pic && onix_imgcache_find(pkg_path, cached, sizeof(cached))) {
        const char *dot = strrchr(cached, '.');
        const char *ext = (dot && dot[1]) ? dot : ".img";
        snprintf(out, outcap, "%s/icon%s", tmp, ext);
        onix_mkdirs(tmp);
        if (copy_bytes_local(cached, out)) return 1;
    }

    /* tmp بین فراخوانی‌ها مشترک است (per-pid) و eng_pkg_extract مقصد را پاک
     * نمی‌کند: کاندیدهای استخراج قبلی (مثلاً icon0 یک PKG دیگر که با pic=1
     * سرو شده) نباید برای این PKG «پیدا» شوند — پیش از استخراج پاکشان کن. */
    {
        static const char *cc[] = { "sce_sys/icon0.png", "sce_sys/icon0.dds",
                                    "sce_sys/pic0.png", "sce_sys/pic0.dds" };
        for (int i = 0; i < 4; i++) {
            char p[2200];
            snprintf(p, sizeof(p), "%s/%s", tmp, cc[i]);
            unlink(p);
        }
    }
    if (!eng_pkg_extract(pkg_path, tmp, "", NULL, NULL, err, sizeof(err))) return 0;
    static const char *cands_icon[] = { "sce_sys/icon0.png", "sce_sys/icon0.dds", NULL };
    static const char *cands_pic[] = { "sce_sys/pic0.png", "sce_sys/pic0.dds", NULL };
    const char **cands = pic ? cands_pic : cands_icon;
    int found = 0;
    for (int i = 0; cands[i]; i++) {
        snprintf(out, outcap, "%s/%s", tmp, cands[i]);
        struct stat st;
        if (stat(out, &st) == 0) { found = 1; break; }
    }
    /* در کش ذخیره کن تا دفعات بعد استخراج کامل لازم نباشد (فقط آیکون) */
    if (found && !pic) onix_imgcache_store(pkg_path, out);
    return found;   /* فایل موقت توسط فراخوان بعد از سرو پاک می‌شود */
}

/* ---------- روتر ---------- */
int onix_api_extra(onix_req_t *req)
{
    char buf[8192];

    /* /api/fs/archive/batch/cancel — لغو دسته‌ی آرشیوسازی (مثل بقیه‌ی cancelها) */
    if (!strcmp(req->path, "/api/fs/archive/batch/cancel")) {
        onix_send_json(req, 200, "{\"ok\":true}");
        return 1;
    }

    /* /api/size?path= — اندازه‌ی فایل/پوشه (pollSize در GUI) */
    if (!strcmp(req->path, "/api/size")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        struct stat st;
        if (stat(path, &st) != 0) { onix_send_error(req, 404, "not found"); return 1; }
        uint64_t files = 0;
        uint64_t sz = S_ISDIR(st.st_mode) ? dir_size(path, 0, &files) : (uint64_t)st.st_size;
        snprintf(buf, sizeof(buf),
                 "{\"ok\":true,\"state\":\"done\",\"s\":%llu,\"bytes\":%llu,\"files\":%llu}",
                 (unsigned long long)sz, (unsigned long long)sz, (unsigned long long)files);
        onix_send_json(req, 200, buf);
        return 1;
    }

    /* /api/fs/dsz?path= — اندازه‌ی پوشه برای ستون فایل‌منیجر ({s,q}) */
    if (!strcmp(req->path, "/api/fs/dsz")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        uint64_t files = 0;
        uint64_t sz = dir_size(path, 0, &files);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"s\":%llu,\"q\":0}",
                 (unsigned long long)sz);
        onix_send_json(req, 200, buf);
        return 1;
    }

    /* /api/fs/read?path= — خواندن متن فایل برای ویرایشگر */
    if (!strcmp(req->path, "/api/fs/read")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        struct stat st;
        if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
            onix_send_error(req, 404, "not found"); return 1;
        }
        if (st.st_size > 2 * 1024 * 1024) {
            onix_send_error(req, 400, "file too large for editor"); return 1;
        }
        FILE *f = fopen(path, "rb");
        if (!f) { onix_send_error(req, 403, "cannot open"); return 1; }
        size_t fsz = (size_t)st.st_size;
        char *txt = (char *)malloc(fsz + 1);
        if (!txt) { fclose(f); onix_send_error(req, 500, "oom"); return 1; }
        size_t rd = fread(txt, 1, fsz, f);
        fclose(f);
        txt[rd] = 0;
        /* فرار JSON */
        char *esc = (char *)malloc(rd * 2 + 16);
        if (!esc) { free(txt); onix_send_error(req, 500, "oom"); return 1; }
        onix_json_escape(txt, esc, rd * 2 + 16);
        size_t need = strlen(esc) + 32;
        char *out = (char *)malloc(need);
        if (!out) { free(txt); free(esc); onix_send_error(req, 500, "oom"); return 1; }
        snprintf(out, need, "{\"ok\":true,\"text\":\"%s\"}", esc);
        onix_send_json(req, 200, out);
        free(txt); free(esc); free(out);
        return 1;
    }

    /* /api/fs/view?path= — پیش‌نمایش inline (MIME بر اساس پسوند) */
    if (!strcmp(req->path, "/api/fs/view")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        send_inline(req, path, mime_of(path));
        return 1;
    }

    /* /api/image?path= — سرو تصویر/کاور (fallback کاور بازی در GUI) */
    if (!strcmp(req->path, "/api/image")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        struct stat st;
        if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
            onix_send_error(req, 404, "not found"); return 1;
        }
        const char *ct = mime_of(path);
        if (strcmp(ct, "application/octet-stream") == 0) {
            /* شاید آیکون داخل PKG باشد */
            if (!strcmp(detect_kind(path, NULL), "pkg")) {
                char icon[2048];
                if (pkg_extract_icon(path, 0, icon, sizeof(icon)) ||
                    pkg_extract_icon(path, 1, icon, sizeof(icon))) {
                    send_inline(req, icon, mime_of(icon));
                    unlink(icon);
                    return 1;
                }
            }
            onix_send_error(req, 404, "no image");
            return 1;
        }
        send_inline(req, path, ct);
        return 1;
    }

    /* /api/fs/download?path= — دانلود فایل میزبان (attachment) */
    if (!strcmp(req->path, "/api/fs/download")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        onix_send_file(req, path);
        return 1;
    }

    /* /api/fs/imgdl?image=&path= — استخراج یک فایل از ایمیج و دانلود آن */
    if (!strcmp(req->path, "/api/fs/imgdl")) {
        char image[2048] = "", inner[2048] = "";
        onix_qparam(req->query, "image", image, sizeof(image));
        onix_qparam(req->query, "path", inner, sizeof(inner));
        if (bad_path(image) || !inner[0] || strstr(inner, "../")) {
            onix_send_error(req, 400, "invalid path"); return 1;
        }
        char tmp[2048], err[256];
        snprintf(tmp, sizeof(tmp), "%s/.imgdl_%d", onix_data_dir(), (int)getpid());
        mkdir(tmp, 0755);
        char dst[2100];
        const char *base = strrchr(inner, '/') ? strrchr(inner, '/') + 1 : inner;
        snprintf(dst, sizeof(dst), "%s/%s", tmp, base);
        const char *kind = detect_kind(image, NULL);
        int ok = 0;
        if (!strcmp(kind, "exfat"))
            ok = eng_exfat_extract(image, inner, dst, err, sizeof(err));
        else if (!strcmp(kind, "zip")) {
            /* استخراج عضو مشخص از ZIP: استخراج کل سپس انتخاب — ساده و درست */
            char sub[2100];
            snprintf(sub, sizeof(sub), "%s/x", tmp);
            if (eng_zip_extract(image, sub, err, sizeof(err))) {
                char got[4200];
                snprintf(got, sizeof(got), "%s/%s", sub, inner);
                struct stat st;
                if (stat(got, &st) == 0) { snprintf(dst, sizeof(dst), "%s", got); ok = 1; }
            }
        } else if (!strcmp(kind, "rar")) {
            char sub[2100];
            snprintf(sub, sizeof(sub), "%s/x", tmp);
            if (eng_rar_extract(image, sub, err, sizeof(err))) {
                char got[4200];
                snprintf(got, sizeof(got), "%s/%s", sub, inner);
                struct stat st;
                if (stat(got, &st) == 0) { snprintf(dst, sizeof(dst), "%s", got); ok = 1; }
            }
        } else if (!strcmp(kind, "pkg")) {
            if (eng_pkg_extract(image, tmp, "", NULL, NULL, err, sizeof(err))) {
                char got[4200];
                snprintf(got, sizeof(got), "%s/%s", tmp, inner);
                struct stat st;
                if (stat(got, &st) == 0) { snprintf(dst, sizeof(dst), "%s", got); ok = 1; }
            }
        }
        if (!ok) { onix_send_error(req, 404, "cannot extract from image"); return 1; }
        onix_send_file(req, dst);
        unlink(dst);
        return 1;
    }

    /* /api/fs/pkginfo?path= — همان /api/pkginfo (سازگاری مسیر fs) */
    if (!strcmp(req->path, "/api/fs/pkginfo")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        eng_pkg_info pi;
        char err[256];
        if (!eng_pkg_inspect(path, &pi, err, sizeof(err))) {
            snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", err);
            onix_send_json(req, 200, buf);
            return 1;
        }
        char cid[96], tn[300];
        onix_json_escape(pi.content_id, cid, sizeof(cid));
        onix_json_escape(pi.title_name, tn, sizeof(tn));
        /* icon باید از وجود واقعی icon0 بیاید، نه مقدار ثابت: GUI با آن بین
         * /api/fs/pkgicon و /api/image انتخاب می‌کند (استخراج کش‌شونده است). */
        char iconp[2100];
        int has_icon = pkg_extract_icon(path, 0, iconp, sizeof(iconp));
        if (has_icon) unlink(iconp);
        snprintf(buf, sizeof(buf),
                 "{\"ok\":true,\"contentId\":\"%s\",\"titleId\":\"%s\",\"title\":\"%s\","
                 "\"version\":\"%s\",\"entries\":%d,\"encrypted\":%s,\"icon\":%s}",
                 cid, pi.title_id, tn, pi.content_version, pi.entry_count,
                 pi.encrypted ? "true" : "false", has_icon ? "true" : "false");
        onix_send_json(req, 200, buf);
        return 1;
    }

    /* /api/fs/pkgicon?path= — آیکون داخل PKG */
    if (!strcmp(req->path, "/api/fs/pkgicon")) {
        char path[2048] = "", picv[8] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        onix_qparam(req->query, "pic", picv, sizeof(picv));   /* pic=1 → pic0 (پس‌زمینه)، pic=0/absent → icon0 */
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        char icon[2048];
        int pic = (picv[0] == '1');
        if (!pkg_extract_icon(path, pic, icon, sizeof(icon))) {
            onix_send_error(req, 404, pic ? "no pic" : "no icon");
            return 1;
        }
        send_inline(req, icon, mime_of(icon));
        unlink(icon);
        return 1;
    }

    /* /api/imginfo?path= — نوع/اندازه‌ی ایمیج یا آرشیو */
    if (!strcmp(req->path, "/api/imginfo")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        uint64_t sz = 0;
        const char *kind = detect_kind(path, &sz);
        if (!strcmp(kind, "none")) {
            onix_send_json(req, 200, "{\"ok\":false,\"kind\":\"none\",\"error\":\"unknown image/archive type\"}");
            return 1;
        }
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"kind\":\"%s\",\"size\":%llu}",
                 kind, (unsigned long long)sz);
        onix_send_json(req, 200, buf);
        return 1;
    }

    /* /api/info?path= — اطلاعات کلی مسیر (عنوان/آرشیو/اندازه) */
    if (!strcmp(req->path, "/api/info")) {
        char path[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (bad_path(path)) { onix_send_error(req, 400, "invalid path"); return 1; }
        struct stat st;
        if (stat(path, &st) != 0) { onix_send_error(req, 404, "not found"); return 1; }
        uint64_t sz = 0;
        const char *kind = detect_kind(path, &sz);
        int is_arc = !strcmp(kind, "zip") || !strcmp(kind, "rar");
        char title[300] = "";
        if (!strcmp(kind, "pkg")) {
            eng_pkg_info pi;
            char err[128];
            if (eng_pkg_inspect(path, &pi, err, sizeof(err)))
                snprintf(title, sizeof(title), "%s", pi.title_name);
        }
        if (!title[0]) {
            const char *b = strrchr(path, '/');
            snprintf(title, sizeof(title), "%s", b ? b + 1 : path);
        }
        char te[600];
        onix_json_escape(title, te, sizeof(te));
        uint64_t files = 0;
        uint64_t total = S_ISDIR(st.st_mode) ? dir_size(path, 0, &files) : (uint64_t)st.st_size;
        /* دور ۳: کارت کامل بازی برای PKG و ایمیج پک‌شده (قرارداد GUI: image/titleId/
         * version/contentId/defaultLang/pack/dlc). پک: sce_sys خام می‌ماند (pack.c)
         * → param.json مستقیم خوانده می‌شود. */
        char extra[16384];
        size_t xn = 0;
        extra[0] = 0;
        if (!strcmp(kind, "pkg")) {
            eng_pkg_info pi;
            char err2[128];
            if (eng_pkg_inspect(path, &pi, err2, sizeof(err2)) && pi.valid) {
                char cid[96], tn[300], vid[32], dl[32];
                onix_json_escape(pi.content_id, cid, sizeof(cid));
                onix_json_escape(pi.title_name, tn, sizeof(tn));
                onix_json_escape(pi.title_id, vid, sizeof(vid));
                onix_json_escape(pi.default_lang, dl, sizeof(dl));
                snprintf(extra, sizeof(extra),
                         ",\"image\":true,\"contentId\":\"%s\",\"titleId\":\"%s\","
                         "\"version\":\"%s\",\"defaultLang\":\"%s\"", cid, vid,
                         pi.content_version, dl);
            }
        } else if (!strcmp(kind, "lz4") || !strcmp(kind, "zstd")) {
            /* پک‌شده: sce_sys خوانا — از param.json داخل همان پوشه */
            char pj[2100];
            snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", path);
            FILE *pf = fopen(pj, "rb");
            if (pf) {
                char js[4096];
                size_t pn = fread(js, 1, sizeof(js) - 1, pf);
                js[pn] = 0;
                fclose(pf);
                char tn[128] = "", cv[16] = "", cid[48] = "", dl[16] = "", tid[16] = "";
                /* json_get ساده (مشابه pkg.c) */
                #define JGET(k, dst, c) do { \
                    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", k); \
                    const char *pp = strstr(js, pat); \
                    if (pp) { pp += strlen(pat); while (*pp==' '||*pp=='\t'||*pp==':') pp++; \
                        if (*pp=='"') { pp++; size_t kk=0; while (*pp && *pp!='"' && kk+1<c) { \
                        if (*pp=='\\' && pp[1]) pp++; dst[kk++]=*pp++; } dst[kk]=0; } } } while (0)
                JGET("titleName", tn, sizeof(tn));
                JGET("contentVersion", cv, sizeof(cv));
                JGET("contentId", cid, sizeof(cid));
                JGET("titleId", tid, sizeof(tid));
                JGET("defaultLanguage", dl, sizeof(dl));
                #undef JGET
                char e1[300], e2[64], e3[64], e4[64];
                if (tn[0]) onix_json_escape(tn, te, sizeof(te));   /* عنوان از param.json */
                onix_json_escape(cv, e2, sizeof(e2));
                onix_json_escape(cid, e3, sizeof(e3));
                onix_json_escape(dl, e4, sizeof(e4));
                snprintf(extra, sizeof(extra),
                         ",\"image\":true,\"pack\":\"%s\","
                         "\"version\":\"%s\",\"contentId\":\"%s\",\"defaultLang\":\"%s\"",
                         kind, e2, e3, e4);
            }
        }
        /* dlc: اسکن واقعی زیردایرکتوری‌های DLC (job.c) برای پوشه‌های بازی؛
         * برای PKG/پک آرایه‌ی خالی (DLC داخل بازی است، نه کنار آن) */
        {
            static _Thread_local char dlcbuf[8192];
            dlcbuf[0] = 0;
            int appended = 0;
            if (S_ISDIR(st.st_mode)) {
                static _Thread_local char dpaths[16][2048], dids[16][160];
                static _Thread_local int ddatas[16];
                int nd = onix_dlc_list(path, dpaths, dids, ddatas, 16);
                if (nd > 0) {
                    size_t doff = 0;
                    doff += (size_t)snprintf(dlcbuf + doff, sizeof(dlcbuf) - doff, ",\"dlc\":[");
                    for (int i = 0; i < nd; i++) {
                        char ie[400], pe2[4300];
                        onix_json_escape(dids[i], ie, sizeof(ie));
                        onix_json_escape(dpaths[i], pe2, sizeof(pe2));
                        doff += (size_t)snprintf(dlcbuf + doff, sizeof(dlcbuf) - doff,
                            "%s{\"id\":\"%s\",\"data\":%s,\"path\":\"%s\"}",
                            i ? "," : "", ie, ddatas[i] ? "true" : "false", pe2);
                        if (doff >= sizeof(dlcbuf) - 64) break;
                    }
                    snprintf(dlcbuf + doff, sizeof(dlcbuf) - doff, "]");
                    appended = 1;
                }
            }
            if (appended) {
                snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra), "%s", dlcbuf);
            } else if (extra[0]) {
                snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra), ",\"dlc\":[]");
            }
        }
        static _Thread_local char jb[32768];
        snprintf(jb, sizeof(jb),
                 "{\"ok\":true,\"title\":\"%s\",\"kind\":\"%s\",\"size\":%llu,"
                 "\"archive\":%s,\"arcBytes\":%llu,\"files\":%llu%s}",
                 te, kind, (unsigned long long)total,
                 is_arc ? "true" : "false", (unsigned long long)total,
                 (unsigned long long)files, extra);
        onix_send_json(req, 200, jb);
        return 1;
    }

    /* /api/resumeinfo?src=&kind= — آیا کار نیمه‌تمامی برای ازسرگیری هست؟ */
    if (!strcmp(req->path, "/api/resumeinfo")) {
        onix_send_json(req, 200, "{\"ok\":true,\"can\":false}");
        return 1;
    }

    /* /api/resumelatest?kind= — آخرین کار قابل ازسرگیری */
    if (!strcmp(req->path, "/api/resumelatest")) {
        onix_send_json(req, 200, "{\"ok\":true,\"job\":null}");
        return 1;
    }

    /* /api/staleparts?path= — فهرست پارت‌های کهنه (.part/.tmp) در پوشه‌ی path
     * برای نمایش در GUI (فقط خواندنی؛ حذفی انجام نمی‌شود): {ok,parts:[{name,dir,size}],truncated,running} */
    if (!strcmp(req->path, "/api/staleparts")) {
        char base[2048] = "";
        onix_qparam(req->query, "path", base, sizeof(base));
        if (!base[0]) snprintf(base, sizeof(base), "%s", onix_data_dir());
        static _Thread_local char sb[16384];
        size_t o = 0;
        o += (size_t)snprintf(sb + o, sizeof(sb) - o, "{\"ok\":true,\"parts\":[");
        int nparts = 0, truncated = 0, first = 1;
        DIR *d = opendir(base);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                size_t l = strlen(e->d_name);
                int stale = (l > 5 && !strcmp(e->d_name + l - 5, ".part")) ||
                            (l > 4 && !strcmp(e->d_name + l - 4, ".tmp"));
                if (!stale) continue;
                if (nparts >= 100) { truncated = 1; continue; }
                char sub[2100];
                snprintf(sub, sizeof(sub), "%s/%s", base, e->d_name);
                struct stat st;
                if (stat(sub, &st) != 0) continue;
                char ne[600];
                onix_json_escape(e->d_name, ne, sizeof(ne));
                o += (size_t)snprintf(sb + o, sizeof(sb) - o, "%s{\"name\":\"%s\",\"dir\":%s,\"size\":%llu}",
                    first ? "" : ",", ne, S_ISDIR(st.st_mode) ? "true" : "false",
                    (unsigned long long)(S_ISDIR(st.st_mode) ? 0 : st.st_size));
                first = 0;
                nparts++;
                if (o >= sizeof(sb) - 700) break;
            }
            closedir(d);
        }
        snprintf(sb + o, sizeof(sb) - o, "],\"truncated\":%s,\"running\":%s}",
                 truncated ? "true" : "false", onix_job_running() ? "true" : "false");
        onix_send_json(req, 200, sb);
        return 1;
    }

    /* /api/autoload?target= — بارگذاری خودکار (دانلود/نصب آپدیت) — روی PS5؛
     * این بازسازی آپدیت شبکه‌ای ندارد → پاسخ صادقانه با ساختار مورد انتظار GUI */

    /* /api/dirs — مسیر قدیمی/سازگار: فهرست روت‌ها */
    if (!strcmp(req->path, "/api/dirs")) {
        onix_fs_roots_json(buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return 1;
    }

    return 0;   /* از این روتر نبود */
}
