/*
 * update.c — سرویس آپدیت Onix Hub (قرارداد GUI v18)
 *
 * جریان GUI: مرورگر update.json را از GitHub می‌خواند و متن خام را به
 * POST /api/update/feed می‌فرستد (کنسول DNS/TLS مطمئن ندارد)؛ دکمه‌ی
 * «به‌روزرسانی» یا ELF را از مرورگر می‌گیرد و با /api/fs/upload به
 * ما می‌رساند (+ /api/update/local)، یا از کنسول دانلود می‌کند
 * (apply). حالت «App» (mode=app) فایل PPSA01959.zip را در پوشه‌ی
 * homebrew باز می‌کند و در صورت delicon=1 آیکون خانگی ONIXH0001 را
 * حذف می‌کند تا اپ واقعی باز شود.
 *
 * دانلود کنسولی: http:// با سوکت خام؛ https:// روی PS5 با SceHttp2
 * (libSceHttp2/libSceSsl از SDK — امضاها از samples/http2_get).
 * روی هاست https خطای صریح می‌دهد تا GUI مسیر مرورگر را امتحان کند.
 * sha256 فید همیشه قبل از آماده‌سازی
 * (state=5) بررسی می‌شود.
 *
 * state: 0=بدون آپدیت 1=آپدیت موجود 4=در حال اعمال 5=آماده
 * maxDismiss ثابت سرور است؛ پس از آن forced می‌شود (قرارداد GUI).
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <dirent.h>

#define UPD_MAX_DISMISS 3
#define UPD_FEED_CAP    65536

typedef struct {
    pthread_mutex_t mx;
    int loaded;
    int state;              /* 0|1|4|5 */
    int app_done;
    int busy;               /* نخ اعمال در حال اجرا */
    char last_error[256];
    /* فید */
    double version;         /* عددی (روی سیم: عدد یا رشته) */
    char version_str[32];
    char name[64];
    char url[1024];
    char app_url[1024];
    char sha256[80];
    double size_mb;
    char notes_obj[8192];   /* آبجکت notes خام (JSON) */
    /* dismiss */
    long dismissed;
    char dismissed_for[32]; /* version_str که برایش شمرده شده */
    /* autoload */
    int al_busy;
    char al_error[128];
} upd_t;

static upd_t U = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, 0, "", 0, "", "", "", "", "", 0, "", 0, "", 0, "" };

static void upd_state_path(char *out, size_t cap)
{
    onix_data_path(out, cap, "update-state.json");
}

static void upd_staged_path(char *out, size_t cap)
{
    onix_data_path(out, cap, "onix-hub.elf.new");
}

/* ---------------- autoload targets ---------------- */

static const char *al_dir(int target)
{
    /* [INFERRED] مسیرهای استاندارد لودرهای PS5؛ با متغیر محیطی قابل override (تست) */
    if (target == 1) {
        const char *e = getenv("ONIX_AL_Y2JB");
        return e && e[0] ? e : "/data/Y2JB";
    }
    if (target == 2) {
        const char *e = getenv("ONIX_AL_PM");
        return e && e[0] ? e : "/data/homebrew/payloads";
    }
    return NULL;
}

static const char *al_source_elf(void)
{
    /* قرارداد GUI (alE6): /data/onixhub/onix-hub.elf — در هاست: datadir */
    static _Thread_local char buf[2200];
    onix_data_path(buf, sizeof(buf), "onix-hub.elf");
    return buf;
}

static int dir_exists2(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* آیا autoload.txt در dir خط onix-hub.elf را دارد؟ */
static int al_installed(const char *dir)
{
    char p[2300];
    snprintf(p, sizeof(p), "%s/autoload.txt", dir);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    char line[600];
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        char *e = s + strlen(s);
        while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        if (!strcmp(s, "onix-hub.elf")) { found = 1; break; }
    }
    fclose(f);
    return found;
}

int onix_autoload_status(int *targets, int *installed, int *missing)
{
    int tg = 0, inst = 0, miss = 0;
    for (int t = 1; t <= 2; t++) {
        const char *d = al_dir(t);
        int bit = (t == 1) ? 1 : 2;
        if (d && dir_exists2(d)) {
            tg |= bit;
            if (al_installed(d)) inst |= bit;
            else miss |= bit;
        }
    }
    if (targets) *targets = tg;
    if (installed) *installed = inst;
    if (missing) *missing = miss;
    return 1;
}

/* audit ایمنی: کپی اتمیک (tmp کنار مقصد + fsync + rename) — قطع برق وسط
 * کپی، فایل مقصد قبلی (مثلاً ELF ثبت‌شده در autoload) را خراب نمی‌کند. */
static int copy_file_plain(const char *src, const char *dst)
{
    char tmp[4608];
    if (snprintf(tmp, sizeof(tmp), "%s.part", dst) >= (int)sizeof(tmp)) return 0;
    FILE *a = fopen(src, "rb");
    if (!a) return 0;
    FILE *b = fopen(tmp, "wb");
    if (!b) { fclose(a); return 0; }
    char buf[65536];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0)
        if (fwrite(buf, 1, n, b) != n) { ok = 0; break; }
    if (ok && fflush(b) != 0) ok = 0;
    if (ok && fsync(fileno(b)) != 0) ok = 0;
    if (fclose(b) != 0) ok = 0;
    fclose(a);
    if (!ok || rename(tmp, dst) != 0) { remove(tmp); return 0; }
    return 1;
}

/* کدها مطابق رشته‌های GUI: -1 هدف اشتباه، -2 پوشه نیست، -3 ساخت پوشه نشد،
 * -4 کپی ELF نشد، -5 نوشتن autoload.txt نشد، -6 ELF مبدأ پیدا نشد؛ 1=از قبل هست */
int onix_autoload_install(int target, int *code, char *msg, size_t msgcap)
{
    const char *dir = al_dir(target);
    if (!dir) {
        *code = -1;
        snprintf(msg, msgcap, "wrong target");
        return 0;
    }
    pthread_mutex_lock(&U.mx);
    U.al_busy = 1;
    U.al_error[0] = 0;
    pthread_mutex_unlock(&U.mx);

    int rc = 0;
    const char *src = al_source_elf();
    struct stat st;
    if (stat(src, &st) != 0) {
        *code = -6;
        snprintf(msg, msgcap, "ELF not found at %s", src);
        rc = 0;
        goto done;
    }
    if (!dir_exists2(dir)) {
        if (onix_mkdirs(dir) != 0 || !dir_exists2(dir)) {
            *code = -3;
            snprintf(msg, msgcap, "cannot create folder %s", dir);
            goto done;
        }
    }
    if (al_installed(dir)) {
        /* از قبل در autoload.txt هست — کپی را هم مطمئن شو */
        char dst[2300];
        snprintf(dst, sizeof(dst), "%s/onix-hub.elf", dir);
        struct stat dst_st;
        if (stat(dst, &dst_st) != 0 || dst_st.st_size != st.st_size)
            copy_file_plain(src, dst);
        *code = 1;
        snprintf(msg, msgcap, "already in autoload");
        rc = 1;
        goto done;
    }
    {
        char dst[2300];
        snprintf(dst, sizeof(dst), "%s/onix-hub.elf", dir);
        if (!copy_file_plain(src, dst)) {
            *code = -4;
            snprintf(msg, msgcap, "cannot copy ELF to %s", dst);
            goto done;
        }
        char ap[2300];
        snprintf(ap, sizeof(ap), "%s/autoload.txt", dir);
        FILE *f = fopen(ap, "ab");
        if (!f) {
            *code = -5;
            snprintf(msg, msgcap, "cannot write autoload.txt in %s", dir);
            goto done;
        }
        struct stat ast;
        /* اگر فایل خالی نیست و با \n تمام نمی‌شود، نخست جداکننده بگذار */
        long sz = stat(ap, &ast) == 0 ? (long)ast.st_size : 0;
        if (sz > 0) {
            FILE *r = fopen(ap, "rb");
            int last = '\n';
            if (r) { if (fseek(r, -1, SEEK_END) == 0) last = fgetc(r); fclose(r); }
            freopen(ap, "ab", f);
            if (last != '\n') fputc('\n', f);
        }
        int wok = fputs("onix-hub.elf\n", f) >= 0;
        if (fclose(f) != 0) wok = 0;
        if (!wok) {
            *code = -5;
            snprintf(msg, msgcap, "cannot write autoload.txt in %s", dir);
            goto done;
        }
    }
    *code = 0;
    snprintf(msg, msgcap, "autoload installed");
    rc = 1;

done:
    pthread_mutex_lock(&U.mx);
    U.al_busy = 0;
    if (!rc) snprintf(U.al_error, sizeof(U.al_error), "%s", msg);
    pthread_mutex_unlock(&U.mx);
    /* audit دور۶ (دقت پوشش): شکست autoload هم روی دیسک ثبت می‌شود. */
    if (!rc)
        onix_debug_error("autoload", "%s", msg);
    return rc;
}

/* ---------------- بارگذاری/ذخیره‌ی وضعیت ---------------- */

static long cur_version_num(void)
{
    return strtol(ONIX_VERSION, NULL, 10);
}

static int feed_available_locked(void)
{
    return U.loaded && (long)U.version > cur_version_num();
}

static int is_forced_locked(void)
{
    if (!feed_available_locked()) return 0;
    return U.dismissed >= UPD_MAX_DISMISS &&
           !strcmp(U.dismissed_for, U.version_str);
}

/* استخراج آبجکت خام برای کلید (تعادل آکولادها؛ برای notes) */
static int json_raw_object(const char *js, const char *key, char *out, size_t cap)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ':') p++;
    if (*p == '{') {
        int depth = 0, instr = 0, esc = 0;
        size_t o = 0;
        for (; *p; p++) {
            if (o + 1 < cap) out[o++] = *p;
            if (esc) { esc = 0; continue; }
            if (*p == '\\' && instr) { esc = 1; continue; }
            if (*p == '"') instr = !instr;
            else if (!instr && *p == '{') depth++;
            else if (!instr && *p == '}') {
                depth--;
                if (depth == 0) { if (cap) out[o] = 0; return 1; }
            }
        }
        if (cap) out[o] = 0;
        return depth == 0;
    }
    if (*p == '"') {
        /* رشته بود — به‌صورت آبجکت تک‌زبانه‌ی en برگردان */
        char tmp[8192];
        const char *q = p;
        /* کپی سریع رشته (بدون تفسیر escape پیچیده) */
        size_t o = 0;
        q++;
        while (*q && *q != '"' && o + 1 < sizeof(tmp)) tmp[o++] = *q++;
        tmp[o] = 0;
        char e[8500];
        onix_json_escape(tmp, e, sizeof(e));
        snprintf(out, cap, "{\"en\":\"%s\"}", e);
        return 1;
    }
    if (cap) out[0] = 0;
    return 0;
}

static void upd_load(void)
{
    pthread_mutex_lock(&U.mx);
    if (U.loaded) { pthread_mutex_unlock(&U.mx); return; }
    U.loaded = 1;   /* فید در init خالی می‌ماند؛ load واقعی در اولین feed/status */

    char path[2200];
    upd_state_path(path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (f) {
        char *raw = (char *)malloc(262144);
        if (raw) {
            size_t n = fread(raw, 1, 262143, f);
            raw[n] = 0;
            fclose(f);
            char vs[32] = "";
            double ver = onix_json_get_dnum(raw, "version", 0);
            onix_json_get_str(raw, "version_str", vs, sizeof(vs));
            /* نسخه‌ی ذخیره‌شده در فایل state فقط برای dismiss است؛ فید جداگانه
             * با feed ذخیره نمی‌شود (مرورگر هر دقیقه می‌فرستد) — پس فقط شمارنده‌ها */
            snprintf(U.dismissed_for, sizeof(U.dismissed_for), "%s", vs);
            U.dismissed = onix_json_get_num(raw, "dismissed", 0);
            U.state = (int)onix_json_get_num(raw, "state", 0);
            U.app_done = onix_json_get_num(raw, "app_done", 0) ? 1 : 0;
            (void)ver;
            free(raw);
        } else fclose(f);
    }
    pthread_mutex_unlock(&U.mx);
}

static void upd_save_locked(void)
{
    /* audit دور۹: اتمیک (tmp+rename) + شکست با WARN — قبلاً مستقیم روی فایل
     * اصلی می‌نوشت (قطع برق خرابش می‌کرد) و خطای fopen بی‌صدا رد می‌شد. */
    char path[2200], tmp[2300];
    upd_state_path(path, sizeof(path));
    char dir[2100];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    onix_mkdirs(dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        onix_debug_write("WARN", "update", "cannot save update state to %s (errno %d)", tmp, errno);
        return;
    }
    int ok = fprintf(f, "{\"dismissed\":%ld,\"dismissed_for\":\"%s\",\"state\":%d,\"app_done\":%d}",
            U.dismissed, U.dismissed_for, U.state == 5 ? 5 : (U.state == 4 ? 1 : U.state), U.app_done) >= 0;
    if (ok && fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        onix_debug_write("WARN", "update", "cannot save update state to %s (errno %d)", path, errno);
    }
}

/* ---------------- دانلود https روی PS5 (SceHttp2) ----------------
 * امضاهای دقیق از نمونه‌ی رسمی SDK (samples/http2_get/main.c):
 * sceNetInit → sceNetPoolCreate → sceSslInit → sceHttp2Init →
 * CreateTemplate → CreateRequestWithURL("GET") → SendRequest →
 * GetStatusCode → ReadData. کانتکست‌ها یک‌بار ساخته و در طول عمر
 * پیلود نگه داشته می‌شوند؛ template/request به‌ازای هر دانلود/پرش
 * ساخته و حذف می‌شوند. ریدایرکت 3xx (دانلود گیت‌هاب 302 است) با
 * Location دستی دنبال می‌شود. روی سخت‌افزار تست نشده — همه‌ی گام‌ها
 * کد بازگشتی را چک می‌کنند و در خطا پیام صادقانه برمی‌گردد. */
#ifdef PS5_PAYLOAD
#include <stdint.h>
#include <strings.h>
int sceNetInit(void);
int sceNetPoolCreate(const char *name, int size, int flags);
int sceSslInit(size_t size);
int sceHttp2Init(int net_mem_id, int ssl_ctx_id, size_t size, int flag);
int sceHttp2CreateTemplate(int http_ctx, const char *user_agent, int arg3, int arg4);
int sceHttp2DeleteTemplate(int tmpl_id);
int sceHttp2CreateRequestWithURL(int tmpl_id, const char *method, const char *url, uint64_t content_length);
int sceHttp2DeleteRequest(int req_id);
int sceHttp2SendRequest(int req_id, const void *content, size_t length);
int sceHttp2GetStatusCode(int req_id, int *status);
int sceHttp2ReadData(int req_id, void *buf, size_t length);
int sceHttp2GetAllResponseHeaders(int req_id, char *buf, size_t length);
int sceHttp2SetAutoRedirect(int tmpl_id, int enable);

static int g_upd_http_ctx = -1;

static int upd_https_ctx_init(void)
{
    if (g_upd_http_ctx >= 0) return 1;
    sceNetInit();   /* شبکه ممکن است از قبل توسط لودر بالا باشد؛ نتیجه نادیده */
    int net_mem = sceNetPoolCreate("onix-upd", 32 * 1024, 0);
    if (net_mem < 0) return 0;
    int ssl_ctx = sceSslInit(256 * 1024);
    if (ssl_ctx < 0) return 0;
    int http_ctx = sceHttp2Init(net_mem, ssl_ctx, 256 * 1024, 1);
    if (http_ctx < 0) return 0;
    g_upd_http_ctx = http_ctx;
    return 1;
}

/* scheme://authority از روی URL جاری (برای ریدایرکت نسبی "/...") */
static void upd_url_origin(const char *url, char *out, size_t cap)
{
    const char *p = strstr(url, "://");
    if (!p) { snprintf(out, cap, "%s", url); return; }
    const char *a = p + 3;
    const char *slash = strchr(a, '/');
    size_t n = slash ? (size_t)(slash - url) : strlen(url);
    if (n >= cap) n = cap - 1;
    memcpy(out, url, n);
    out[n] = 0;
}

static int https_download_ps5(const char *url_in, const char *dst_path, char *err, size_t errcap)
{
    if (!upd_https_ctx_init()) {
        snprintf(err, errcap, "https init failed (SceHttp2 unavailable)");
        return 0;
    }
    int tmpl = sceHttp2CreateTemplate(g_upd_http_ctx, "OnixHub-Update/1", 3, 1);
    if (tmpl < 0) {
        snprintf(err, errcap, "https template failed");
        return 0;
    }
    sceHttp2SetAutoRedirect(tmpl, 1);   /* best-effort؛ ریدایرکت دستی هم هست */

    char cur[2048];
    snprintf(cur, sizeof(cur), "%s", url_in);
    int ok = 0;
    for (int hop = 0; hop < 6 && !ok; hop++) {
        int req = sceHttp2CreateRequestWithURL(tmpl, "GET", cur, 0);
        if (req < 0) {
            snprintf(err, errcap, "https request create failed");
            break;
        }
        if (sceHttp2SendRequest(req, NULL, 0) != 0) {
            snprintf(err, errcap, "https send failed");
            sceHttp2DeleteRequest(req);
            break;
        }
        int status = 0;
        sceHttp2GetStatusCode(req, &status);
        if (status == 200) {
            /* audit ایمنی: دانلود روی ‎.part‎ و rename پس از تکمیل */
            char tmpath[4096];
            if (snprintf(tmpath, sizeof(tmpath), "%s.part", dst_path) >= (int)sizeof(tmpath)) {
                snprintf(err, errcap, "staged path too long");
                sceHttp2DeleteRequest(req);
                break;
            }
            FILE *out = fopen(tmpath, "wb");
            if (!out) {
                snprintf(err, errcap, "cannot write staged file");
                sceHttp2DeleteRequest(req);
                break;
            }
            char buf[65536];
            int n = 0;
            ok = 1;
            while ((n = sceHttp2ReadData(req, buf, sizeof(buf))) > 0) {
                if (fwrite(buf, 1, (size_t)n, out) != (size_t)n) { ok = 0; break; }
            }
            if (n < 0) ok = 0;
            if (ok && fflush(out) != 0) ok = 0;
            if (ok && fsync(fileno(out)) != 0) ok = 0;
            if (fclose(out) != 0) ok = 0;
            sceHttp2DeleteRequest(req);
            if (!ok) { remove(tmpath); snprintf(err, errcap, "https download interrupted"); }
            else if (rename(tmpath, dst_path) != 0) {
                remove(tmpath); ok = 0;
                snprintf(err, errcap, "cannot stage downloaded file");
            }
            break;
        }
        if (status >= 300 && status < 400) {
            char hdrs[8192] = "";
            sceHttp2GetAllResponseHeaders(req, hdrs, sizeof(hdrs) - 1);
            char *loc = NULL;
            for (char *p = hdrs; *p; p++) {
                if ((p == hdrs || p[-1] == '\n') && !strncasecmp(p, "location:", 9)) { loc = p + 9; break; }
            }
            sceHttp2DeleteRequest(req);
            if (!loc) {
                snprintf(err, errcap, "redirect (HTTP %d) without Location", status);
                break;
            }
            while (*loc == ' ' || *loc == '\t') loc++;
            char *eol = loc;
            while (*eol && *eol != '\r' && *eol != '\n') eol++;
            *eol = 0;
            if (!strncmp(loc, "http://", 7) || !strncmp(loc, "https://", 8)) {
                snprintf(cur, sizeof(cur), "%s", loc);
            } else if (loc[0] == '/') {
                char org[1024];
                upd_url_origin(cur, org, sizeof(org));
                snprintf(cur, sizeof(cur), "%s%s", org, loc);
            } else {
                snprintf(err, errcap, "unsupported redirect location");
                break;
            }
            continue;
        }
        snprintf(err, errcap, "update server returned HTTP %d", status);
        sceHttp2DeleteRequest(req);
        break;
    }
    sceHttp2DeleteTemplate(tmpl);
    return ok;
}
#endif /* PS5_PAYLOAD */

/* ---------------- دانلود http ---------------- */

static int http_download(const char *url, const char *dst_path, char *err, size_t errcap)
{
    if (strncmp(url, "http://", 7)) {
#ifdef PS5_PAYLOAD
        return https_download_ps5(url, dst_path, err, errcap);
#else
        /* هاست: TLS ندارد — صادقانه خطا بده تا GUI مسیر مرورگر را برود */
        snprintf(err, errcap, "https download unavailable in this build (no TLS); use the browser upload path");
        return 0;
#endif
    }
    char hostport[512] = "";
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    size_t hl = slash ? (size_t)(slash - p) : strlen(p);
    if (hl >= sizeof(hostport)) hl = sizeof(hostport) - 1;
    memcpy(hostport, p, hl);
    hostport[hl] = 0;
    const char *path = slash ? slash : "/";
    char host[256] = "";
    int port = 80;
    char *colon = strrchr(hostport, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
        if (port <= 0) port = 80;
    }
    snprintf(host, sizeof(host), "%s", hostport);

    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, portstr, &hints, &res) != 0 || !res) {
        snprintf(err, errcap, "DNS failed for %s", host);
        return 0;
    }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); snprintf(err, errcap, "socket failed"); return 0; }
    struct timeval tv;
    tv.tv_sec = 15; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        close(fd);
        freeaddrinfo(res);
        snprintf(err, errcap, "connect failed for %s:%d", host, port);
        return 0;
    }
    freeaddrinfo(res);

    char reqh[1200];
    const char *fn = strrchr(dst_path, '/');
    (void)fn;
    int rl = snprintf(reqh, sizeof(reqh),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: OnixHub-Update/1\r\nConnection: close\r\nAccept: */*\r\n\r\n",
        path, host);
    if (send(fd, reqh, (size_t)rl, 0) < 0) {
        close(fd);
        snprintf(err, errcap, "send failed");
        return 0;
    }
    /* هدرها */
    char hdr[8192];
    size_t hn = 0;
    while (hn < sizeof(hdr) - 1 && !strstr(hdr, "\r\n\r\n")) {
        ssize_t r = recv(fd, hdr + hn, sizeof(hdr) - 1 - hn, 0);
        if (r <= 0) break;
        hn += (size_t)r;
        hdr[hn] = 0;
    }
    if (!strstr(hdr, "\r\n\r\n")) { close(fd); snprintf(err, errcap, "no response from update server"); return 0; }
    int status = 0;
    sscanf(hdr, "HTTP/%*s %d", &status);
    if (status >= 300 && status < 400) {
        /* ریدایرکت: Location را برای پیام خطا نگه دار (https معمول است) */
        close(fd);
        snprintf(err, errcap, "redirect (HTTP %d) not followed; use the browser upload path", status);
        return 0;
    }
    if (status != 200) {
        close(fd);
        snprintf(err, errcap, "update server returned HTTP %d", status);
        return 0;
    }
    /* audit ایمنی: دانلود روی فایل ‎.part‎؛ فقط پس از تکمیل rename می‌شود */
    char tmpath[4096];
    if (snprintf(tmpath, sizeof(tmpath), "%s.part", dst_path) >= (int)sizeof(tmpath)) {
        close(fd); snprintf(err, errcap, "staged path too long"); return 0;
    }
    FILE *out = fopen(tmpath, "wb");
    if (!out) { close(fd); snprintf(err, errcap, "cannot write staged file"); return 0; }
    /* باقیمانده‌ی بدنه در بافر هدر */
    const char *body = strstr(hdr, "\r\n\r\n") + 4;
    size_t blen = hn - (size_t)(body - hdr);
    int ok = 1;
    if (blen && fwrite(body, 1, blen, out) != blen) ok = 0;
    char buf[65536];
    while (ok) {
        ssize_t r = recv(fd, buf, sizeof(buf), 0);
        if (r < 0) { if (errno == EINTR) continue; ok = 0; break; }
        if (r == 0) break;
        if (fwrite(buf, 1, (size_t)r, out) != (size_t)r) { ok = 0; break; }
    }
    if (ok && fflush(out) != 0) ok = 0;
    if (ok && fsync(fileno(out)) != 0) ok = 0;
    if (fclose(out) != 0) ok = 0;
    close(fd);
    if (!ok) { remove(tmpath); snprintf(err, errcap, "download interrupted"); return 0; }
    if (rename(tmpath, dst_path) != 0) {
        remove(tmpath);
        snprintf(err, errcap, "cannot stage downloaded file");
        return 0;
    }
    return 1;
}

/* هش کل فایل (خواندن یکجا — فایل آپدیت ~۱۲MB) */
static int file_sha256_hex(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return 0; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz ? (size_t)sz : 1);
    if (!buf) { fclose(f); return 0; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    uint8_t d[32];
    sha256_hash(buf, rd, d);
    free(buf);
    static const char hx[] = "0123456789abcdef";
    size_t o = 0;
    for (int i = 0; i < 32 && o + 2 < cap; i++) {
        out[o++] = hx[d[i] >> 4];
        out[o++] = hx[d[i] & 15];
    }
    out[o] = 0;
    return 1;
}

static int sha_matches(const char *path, const char *expect_hex)
{
    if (!expect_hex || !expect_hex[0]) return 1;   /* فید هش نداده — رد شو */
    char got[80];
    if (!file_sha256_hex(path, got, sizeof(got))) return 0;
    return !strcasecmp(got, expect_hex);
}

/* حذف بازگشتی (برای آیکون خانگی در حالت app) */
static void upd_remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char sub[1200];
                snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
                upd_remove_tree(sub);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

/* ---------------- نخ اعمال ---------------- */

typedef struct { int app_mode; int delicon; } upd_job_t;

static void *upd_worker(void *arg)
{
    upd_job_t *job = (upd_job_t *)arg;
    char err[512] = "";
    int ok = 0;

    char staged[2200];
    upd_staged_path(staged, sizeof(staged));

    pthread_mutex_lock(&U.mx);
    char url[1024], app_url[1024], sha[80];
    snprintf(url, sizeof(url), "%s", U.url);
    snprintf(app_url, sizeof(app_url), "%s", U.app_url);
    snprintf(sha, sizeof(sha), "%s", U.sha256);
    pthread_mutex_unlock(&U.mx);

    if (!job->app_mode) {
        struct stat st;
        if (stat(staged, &st) == 0 && sha_matches(staged, sha)) {
            ok = 1;   /* از قبل دانلود شده و معتبر است */
        } else {
            if (http_download(url, staged, err, sizeof(err)) && sha_matches(staged, sha))
                ok = 1;
            else {
                if (!err[0]) snprintf(err, sizeof(err), "sha256 mismatch");
                remove(staged);
            }
        }
    } else {
        struct stat st;
        char homebrew[2200];
        if (stat("/data", &st) == 0 && S_ISDIR(st.st_mode))
            snprintf(homebrew, sizeof(homebrew), "/data/homebrew");
        else
            onix_data_path(homebrew, sizeof(homebrew), "homebrew");
        onix_mkdirs(homebrew);
        char zip[2300];
        snprintf(zip, sizeof(zip), "%s/PPSA01959.zip", homebrew);
        if (http_download(app_url, zip, err, sizeof(err))) {
            char zerr[256] = "";
            if (eng_zip_extract_cb(zip, homebrew, NULL, NULL, zerr, sizeof(zerr)))
                ok = 1;
            else
                snprintf(err, sizeof(err), "app zip: %s", zerr);
            remove(zip);
        }
        if (ok && job->delicon) {
            /* آیکون خانگی ELF (ONIXH0001) را حذف کن تا اپ واقعی باز شود */
            upd_remove_tree("/user/app/ONIXH0001");
        }
    }

    pthread_mutex_lock(&U.mx);
    U.busy = 0;
    if (ok) {
        U.state = 5;
        U.app_done = job->app_mode ? 1 : 0;
        U.last_error[0] = 0;
    } else {
        U.state = feed_available_locked() ? 1 : 0;
        snprintf(U.last_error, sizeof(U.last_error), "%s", err);
    }
    upd_save_locked();
    pthread_mutex_unlock(&U.mx);
    /* audit دور۶ (دقت پوشش): شکست دانلود/اعمال async روی دیسک ثبت می‌شود. */
    if (!ok)
        onix_debug_error("update", "download/apply failed: %s", err);
    free(job);
    (void)err;
    return NULL;
}

static int upd_start_worker(int app_mode, int delicon, char *err, size_t errcap)
{
    upd_job_t *job = (upd_job_t *)calloc(1, sizeof(*job));
    if (!job) { snprintf(err, errcap, "out of memory"); return 0; }
    job->app_mode = app_mode;
    job->delicon = delicon;
    pthread_mutex_lock(&U.mx);
    if (U.busy) {
        pthread_mutex_unlock(&U.mx);
        free(job);
        snprintf(err, errcap, "update already in progress");
        return 0;
    }
    U.busy = 1;
    U.state = 4;
    pthread_mutex_unlock(&U.mx);
    pthread_t th;
    if (pthread_create(&th, NULL, upd_worker, job) != 0) {
        pthread_mutex_lock(&U.mx);
        U.busy = 0;
        U.state = feed_available_locked() ? 1 : 0;
        pthread_mutex_unlock(&U.mx);
        free(job);
        snprintf(err, errcap, "cannot start update worker");
        return 0;
    }
    pthread_detach(th);
    return 1;
}

/* ---------------- پاسخ وضعیت ---------------- */

static void upd_status_json(char *out, size_t cap)
{
    upd_load();
    int tg = 0, inst = 0, miss = 0;
    onix_autoload_status(&tg, &inst, &miss);

    pthread_mutex_lock(&U.mx);
    int avail = feed_available_locked();
    int forced = is_forced_locked();
    int state = U.busy ? 4 : (U.state == 5 ? 5 : (avail ? 1 : 0));
    int appdone = U.state == 5 ? U.app_done : 0;
    char notes_obj[8500];
    snprintf(notes_obj, sizeof(notes_obj), "%s", U.notes_obj[0] ? U.notes_obj : "{}");
    char notes_en[2048] = "";
    onix_json_get_str(notes_obj, "en", notes_en, sizeof(notes_en));
    char ne[4300], ue[2200], au[2200], nm[200], errmsg[400];
    onix_json_escape(notes_en, ne, sizeof(ne));
    onix_json_escape(U.url, ue, sizeof(ue));
    onix_json_escape(U.app_url, au, sizeof(au));
    onix_json_escape(U.name, nm, sizeof(nm));
    onix_json_escape(U.last_error, errmsg, sizeof(errmsg));
    char verstr[48];
    if (U.version == (double)(long)U.version)
        snprintf(verstr, sizeof(verstr), "%ld", (long)U.version);
    else
        snprintf(verstr, sizeof(verstr), "%s", U.version_str);
    int n = snprintf(out, cap,
        "{\"ok\":true,\"state\":%d,\"available\":%s,\"latest\":%s,\"currentName\":\"v%s\","
        "\"forced\":%s,\"maxDismiss\":%d,\"dismissed\":%ld,\"appDone\":%s,"
        "\"name\":\"%s\",\"size\":%.1f,\"url\":\"%s\",\"appUrl\":\"%s\","
        "\"notesL\":%s,\"notes\":\"%s\",\"error\":\"%s\","
        "\"alMissing\":%d,\"alInstalled\":%d,\"alTargets\":%d,"
        "\"autoloadBusy\":%s,\"autoloadError\":\"%s\"}",
        state, avail ? "true" : "false", verstr, ONIX_VERSION,
        forced ? "true" : "false", UPD_MAX_DISMISS, U.dismissed,
        appdone ? "true" : "false",
        nm, U.size_mb, ue, au, notes_obj, ne, errmsg,
        miss, inst, tg,
        U.al_busy ? "true" : "false", U.al_error);
    (void)n;
    pthread_mutex_unlock(&U.mx);
}

/* ---------------- روتر ---------------- */

int onix_api_update(onix_req_t *req)
{
    const char *path = req->path;

    if (!strcmp(path, "/api/update")) {
        static _Thread_local char ub[65536];
        upd_status_json(ub, sizeof(ub));
        onix_send_json(req, 200, ub);
        return 1;
    }

    if (!strcmp(path, "/api/update/feed")) {
        if (strcmp(req->method, "POST")) { onix_send_error(req, 405, "POST required"); return 1; }
        const char *body = req->body ? req->body : "";
        char vs[32] = "";
        double ver = onix_json_get_dnum(body, "version", 0);
        if (!onix_json_get_str(body, "version_str", vs, sizeof(vs))) {
            onix_json_get_str(body, "version", vs, sizeof(vs));
            if (!vs[0] && ver > 0) snprintf(vs, sizeof(vs), "%.0f", ver);
        }
        pthread_mutex_lock(&U.mx);
        U.loaded = 1;
        U.version = ver;
        snprintf(U.version_str, sizeof(U.version_str), "%s", vs);
        onix_json_get_str(body, "name", U.name, sizeof(U.name));
        onix_json_get_str(body, "url", U.url, sizeof(U.url));
        onix_json_get_str(body, "app_url", U.app_url, sizeof(U.app_url));
        onix_json_get_str(body, "sha256", U.sha256, sizeof(U.sha256));
        U.size_mb = onix_json_get_dnum(body, "size", 0);
        json_raw_object(body, "notes", U.notes_obj, sizeof(U.notes_obj));
        /* نسخه عوض شده → شمارنده‌ی dismiss از نو */
        if (strcmp(U.dismissed_for, vs)) {
            U.dismissed = 0;
            snprintf(U.dismissed_for, sizeof(U.dismissed_for), "%s", vs);
        }
        if (!feed_available_locked()) U.state = 0;
        else if (U.state != 5 && !U.busy) U.state = 0;
        U.last_error[0] = 0;
        upd_save_locked();
        pthread_mutex_unlock(&U.mx);
        static _Thread_local char ub[65536];
        upd_status_json(ub, sizeof(ub));
        onix_send_json(req, 200, ub);
        return 1;
    }

    if (!strcmp(path, "/api/update/dismiss")) {
        if (strcmp(req->method, "POST")) { onix_send_error(req, 405, "POST required"); return 1; }
        pthread_mutex_lock(&U.mx);
        if (is_forced_locked()) {
            pthread_mutex_unlock(&U.mx);
            onix_send_error(req, 409, "update is forced");
            return 1;
        }
        if (feed_available_locked()) {
            U.dismissed++;
            upd_save_locked();
        }
        pthread_mutex_unlock(&U.mx);
        onix_send_json(req, 200, "{\"ok\":true}");
        return 1;
    }

    if (!strcmp(path, "/api/update/local")) {
        if (strcmp(req->method, "POST")) { onix_send_error(req, 405, "POST required"); return 1; }
        char staged[2200];
        upd_staged_path(staged, sizeof(staged));
        struct stat st;
        if (stat(staged, &st) != 0) {
            onix_send_error(req, 404, "no staged update file (onix-hub.elf.new) — upload it first");
            return 1;
        }
        pthread_mutex_lock(&U.mx);
        char sha[80];
        snprintf(sha, sizeof(sha), "%s", U.sha256);
        pthread_mutex_unlock(&U.mx);
        if (!sha_matches(staged, sha)) {
            remove(staged);
            onix_send_error(req, 400, "sha256 mismatch — staged file rejected");
            return 1;
        }
        pthread_mutex_lock(&U.mx);
        U.state = 5;
        U.app_done = 0;
        U.last_error[0] = 0;
        upd_save_locked();
        pthread_mutex_unlock(&U.mx);
        onix_send_json(req, 200, "{\"ok\":true,\"state\":5}");
        return 1;
    }

    if (!strcmp(path, "/api/update/apply")) {
        if (strcmp(req->method, "POST")) { onix_send_error(req, 405, "POST required"); return 1; }
        char mode[16] = "", delicon[8] = "";
        onix_qparam(req->query, "mode", mode, sizeof(mode));
        onix_qparam(req->query, "delicon", delicon, sizeof(delicon));
        int app_mode = !strcmp(mode, "app");
        pthread_mutex_lock(&U.mx);
        int avail = feed_available_locked();
        int busy = U.busy;
        const char *theurl = app_mode ? U.app_url : U.url;
        char urlcopy[1024];
        snprintf(urlcopy, sizeof(urlcopy), "%s", theurl);
        pthread_mutex_unlock(&U.mx);
        if (!avail) { onix_send_error(req, 409, "no update available (post a feed first)"); return 1; }
        if (busy) { onix_send_error(req, 409, "update already in progress"); return 1; }
        if (!urlcopy[0]) { onix_send_error(req, 400, app_mode ? "feed has no app_url" : "feed has no url"); return 1; }
        /* روی هاست TLS نیست: https را همین‌جا با 501 رد کن تا GUI پیام را
         * نشان دهد و مسیر مرورگر را امتحان کند. روی PS5 دانلود https با
         * SceHttp2 در ورکر انجام می‌شود (خطای runtime هم صادقانه برمی‌گردد). */
#ifndef PS5_PAYLOAD
        if (strncmp(urlcopy, "http://", 7)) {
            onix_send_error(req, 501,
                "console download needs http (no TLS in this build); the browser upload path (/api/update/local) works");
            return 1;
        }
#endif
        char err[256] = "";
        if (!upd_start_worker(app_mode, !strcmp(delicon, "1"), err, sizeof(err))) {
            onix_send_error(req, 500, err);
            return 1;
        }
        onix_send_json(req, 200, "{\"ok\":true,\"state\":4}");
        return 1;
    }

    if (!strcmp(path, "/api/autoload")) {
        char tg[16] = "";
        onix_qparam(req->query, "target", tg, sizeof(tg));
        if (!tg[0]) onix_form_param(req->body, "target", tg, sizeof(tg));
        int target = atoi(tg);
        int code = 0;
        char msg[256] = "";
        int ok = onix_autoload_install(target, &code, msg, sizeof(msg));
        char me[600];
        onix_json_escape(msg, me, sizeof(me));
        char jb[900];
        snprintf(jb, sizeof(jb), "{\"ok\":%s,\"code\":%d,\"msg\":\"%s\"}",
                 ok ? "true" : "false", code, me);
        onix_send_json(req, 200, jb);
        return 1;
    }

    return 0;
}
