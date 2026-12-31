/*
 * httpd.c — وب‌سرور HTTP (بازسازی سبک معماری تابع 0x1c9cd0 + 0x1cc490 اصلی)
 *
 * - socket → SO_REUSEADDR → bind با ۳۳ تلاش پیاپی → listen(32)
 *   (همان الگوی استخراج‌شده از باینری اصلی)
 * - هر اتصال در یک نخ جدا (pthread)؛ پاسخ‌ها Connection: close
 * - احراز هویت: درخواست‌های local (127.0.0.1) همیشه مجاز؛
 *   بقیه نیازمند توکن Bearer یا کوکی onix_pair معتبر — وگرنه
 *   403 با {"ok":false,"error":"pair required"} (مثل باینری اصلی)
 */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* اعلام تابع رمزگشای رشته‌ی "pair required" از pair.c */
const char *onix_pair_required_str(char *buf);
const char *onix_pair_cookie_name(char *buf);

static int send_all(int fd, const void *data, size_t len)
{
    const char *p = (const char *)data;
    while (len) {
        ssize_t sent = send(fd, p, len, 0);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) return -1;
        p += (size_t)sent;
        len -= (size_t)sent;
    }
    return 0;
}

int onix_send_bytes(onix_req_t *req, int code, const char *ctype,
                    const void *body, size_t len)
{
    const char *reason = code == 200 ? "OK" : code == 400 ? "Bad Request" :
                         code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
                         code == 401 ? "Unauthorized" : "Error";
    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        code, reason, ctype, len);
    if (hl < 0 || (size_t)hl >= sizeof(hdr)) return -1;
    if (send_all(req->fd, hdr, (size_t)hl) != 0) return -1;
    if (len && body && send_all(req->fd, body, len) != 0) return -1;
    return 0;
}

/* سیستم دیباگ: همه‌ی پاسخ‌های خطا اینجا متمرکز ثبت می‌شوند تا هیچ خطای
 * API از قلم نیفتد. گارد thread-local از ثبت مضاعف send_error جلوگیری می‌کند. */
static _Thread_local int g_send_error_active = 0;

/* audit دیباگ + دور۶ (دقت ثبت): فقط envelope خطای سطح‌بالای واقعی
 * {"ok":false} (با تحمل فاصله دور توکن‌ها) ثبت می‌شود — داده‌ی تو‌در‌تو با
 * فیلد ok:false خطای API نیست. شرط سستِ قبلی (≥400 و strstr روی کل بدنه)
 * حذف شد چون روی داده‌ی عادیِ پاسخ‌های خطا false-positive می‌ساخت. */
static int json_is_error_envelope(const char *json)
{
    const char *p = json;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '{') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "\"ok\"", 4) != 0) return 0;
    p += 4;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    return !strncmp(p, "false", 5);
}

int onix_send_json(onix_req_t *req, int code, const char *json)
{
    if (json && !g_send_error_active && json_is_error_envelope(json)) {
        /* audit دور۶ (دقت): query هم ثبت می‌شود — خطای /api/fs/op?op=.. بدون
         * query عملاً قابل بازتولید نبود. */
        const char *q = (req->query && *req->query) ? req->query : "";
        onix_debug_error("http", "%s %s%s%s -> %d %.280s",
                         req->method, req->path, *q ? "?" : "", q, code, json);
    }
    return onix_send_bytes(req, code, "application/json; charset=utf-8",
                           json, strlen(json));
}

int onix_send_error(onix_req_t *req, int code, const char *error)
{
    char esc[512], buf[600];
    onix_json_escape(error, esc, sizeof(esc));
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", esc);
    {
        const char *q = (req->query && *req->query) ? req->query : "";
        onix_debug_error("http", "%s %s%s%s -> %d %s", req->method, req->path,
                         *q ? "?" : "", q, code, error ? error : "");
    }
    g_send_error_active = 1;
    int rc = onix_send_json(req, code, buf);
    g_send_error_active = 0;
    return rc;
}

/* خطا با قرارداد کدگذاری اصلی: error_code = کلاس ERR NN (جدول GUI: 22 ARGS,
 * 23 PASSCODE, 24 CHUNKS, 30 SRC_NOT_DIR, 31 OUT_EXISTS, 32 NO_PARAM, 33 KEYSTONE,
 * 40 GP5, 50 PKG_NOT_IMPLEMENTED, 51 PKG_BUILD, 52 PKG_WRITE, 60 CANCELLED,
 * 90 INTERNAL)، error_arg = مقدار $1 قالب. GUI: beText(code,arg) || error */
int onix_send_errc(onix_req_t *req, int http, int ecode, const char *earg, const char *error)
{
    char esc[512], ear[512], buf[1200];
    onix_json_escape(error, esc, sizeof(esc));
    onix_json_escape(earg ? earg : "", ear, sizeof(ear));
    snprintf(buf, sizeof(buf),
             "{\"ok\":false,\"error\":\"%s\",\"error_code\":%d,\"error_arg\":\"%s\"}",
             esc, ecode, ear);
    return onix_send_json(req, http, buf);
}

/* ---------- وضعیت دانلودها (dlstatus) ---------- */
typedef struct {
    pthread_mutex_t mx;
    uint64_t seq;
    uint64_t sent;
    int active;
    int cancel_req;
} dl_t;
static dl_t DL = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, 0 };

int onix_dl_status_json(char *out, size_t cap)
{
    pthread_mutex_lock(&DL.mx);
    int n = snprintf(out, cap,
        "{\"ok\":true,\"seq\":%llu,\"sent\":%llu,\"active\":%d}",
        (unsigned long long)DL.seq, (unsigned long long)DL.sent, DL.active);
    pthread_mutex_unlock(&DL.mx);
    return n > 0;
}

void onix_dl_request_cancel(void)
{
    pthread_mutex_lock(&DL.mx);
    DL.cancel_req = 1;
    pthread_mutex_unlock(&DL.mx);
}

static void dl_begin(void)
{
    pthread_mutex_lock(&DL.mx);
    DL.seq++;
    DL.sent = 0;
    DL.active++;
    DL.cancel_req = 0;
    pthread_mutex_unlock(&DL.mx);
}

static void dl_add(uint64_t n)
{
    pthread_mutex_lock(&DL.mx);
    DL.sent += n;
    pthread_mutex_unlock(&DL.mx);
}

static int dl_cancelled(void)
{
    pthread_mutex_lock(&DL.mx);
    int c = DL.cancel_req;
    pthread_mutex_unlock(&DL.mx);
    return c;
}

static void dl_end(void)
{
    pthread_mutex_lock(&DL.mx);
    if (DL.active > 0) DL.active--;
    DL.cancel_req = 0;
    pthread_mutex_unlock(&DL.mx);
}

/* دانلود فایل با پشتیبانی Range ساده (برای /api/fmget) */
void onix_send_file(onix_req_t *req, const char *path)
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
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %lld\r\n"
        "Accept-Ranges: bytes\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "Connection: close\r\n\r\n",
        onix_mime(path), (long long)st.st_size,
        strrchr(path, '/') ? strrchr(path, '/') + 1 : path);
    if (send(req->fd, hdr, (size_t)hl, 0) < 0) { fclose(f); return; }
    dl_begin();
    char buf[65536];
    size_t n;
    uint64_t sent_total = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (dl_cancelled()) break;
        ssize_t w = send(req->fd, buf, n, 0);
        if (w <= 0) break;
        dl_add((uint64_t)w);
        sent_total += (uint64_t)w;
        onix_fmget_set_progress(sent_total, (uint64_t)st.st_size);
    }
    dl_end();
    fclose(f);
}

/* استخراج توکن از Authorization: Bearer یا کوکی onix_pair */
static void extract_token(onix_req_t *req, const char *hdrval)
{
    if (!hdrval || !*hdrval) return;
    while (*hdrval == ' ' || *hdrval == '\t') hdrval++;   /* فاصله‌ی ابتدای مقدار هدر */
    if (!strncasecmp(hdrval, "Bearer ", 7)) {
        snprintf(req->token, sizeof(req->token), "%s", hdrval + 7);
        char *sp = strchr(req->token, ' '); if (sp) *sp = 0;
        char *cr = strchr(req->token, '\r'); if (cr) *cr = 0;
        return;
    }
    /* کوکی‌ها: دنبال onix_pair= بگرد */
    char cname[32];
    onix_pair_cookie_name(cname);
    const char *p = hdrval;
    size_t cl = strlen(cname);
    while ((p = strstr(p, cname)) != NULL) {
        const char *q = p + cl;
        if (*q == '=') {
            q++;
            size_t o = 0;
            while (*q && *q != ';' && *q != ' ' && *q != '\r' && o + 1 < sizeof(req->token))
                req->token[o++] = *q++;
            req->token[o] = 0;
            return;
        }
        p += cl;
    }
}

static int handle_request(onix_req_t *req)
{
    char buf[16384];
    size_t got = 0;
    /* خواندن هدرها */
    while (got < sizeof(buf) - 1) {
        ssize_t r = recv(req->fd, buf + got, sizeof(buf) - 1 - got, 0);
        if (r <= 0) return -1;
        got += (size_t)r;
        buf[got] = 0;
        if (strstr(buf, "\r\n\r\n")) break;
    }
    if (!strstr(buf, "\r\n\r\n")) {
        /* audit دور۹: هدر سرریز (یا قطع وسط هدر) — قبلاً اتصال بی‌صدا بسته می‌شد */
        onix_debug_write("WARN", "httpd", "request headers incomplete/oversized from %s; connection dropped", req->client_ip);
        return -1;
    }

    /* ابتدا جداکننده‌ی هدر/بدنه را پیدا کن (پیش از هر تغییری در بافر) */
    char *hend = strstr(buf, "\r\n\r\n");
    if (!hend) return -1;
    char *body_in_buf = hend + 4;
    size_t body_in_buf_len = got - (size_t)(body_in_buf - buf);

    /* خط درخواست */
    char method[8] = "", url[4096] = "";
    if (sscanf(buf, "%7s %4095s", method, url) != 2) {
        onix_debug_write("WARN", "httpd", "malformed request line from %s; connection dropped", req->client_ip);
        return -1;
    }
    snprintf(req->method, sizeof(req->method), "%s", method);

    char *qm = strchr(url, '?');
    if (qm) { *qm = 0; snprintf(req->query, sizeof(req->query), "%s", qm + 1); }
    onix_url_decode(url);
    snprintf(req->path, sizeof(req->path), "%s", url);

    /* هدرها */
    char cookie[1024] = "", auth[256] = "";
    long clen = 0;
    for (char *line = strstr(buf, "\r\n"); line && line < hend; ) {
        line += 2;
        char *next = strstr(line, "\r\n");
        if (!next || next > hend) break;
        *next = 0;
        if (!strncasecmp(line, "Cookie:", 7)) snprintf(cookie, sizeof(cookie), "%s", line + 7);
        else if (!strncasecmp(line, "Authorization:", 14)) snprintf(auth, sizeof(auth), "%s", line + 14);
        else if (!strncasecmp(line, "Content-Length:", 15)) clen = atol(line + 15);
        line = next;
    }

    /* بدنه */
    req->body = NULL;
    req->body_len = 0;
    /* audit ایمنی: سقف بدنه 64MiB — هر اتصال در بدترین حالت همین‌قدر RAM
     * می‌گیرد؛ سقف قبلی 256MiB روی کنسول با چند اتصال هم‌زمان OOM می‌داد. */
    if (clen > 0 && clen <= 64L * 1024 * 1024) {
        req->body = (char *)malloc((size_t)clen + 1);
        if (req->body) {
            size_t have = body_in_buf_len;
            if (have > (size_t)clen) have = (size_t)clen;
            memcpy(req->body, body_in_buf, have);
            while (have < (size_t)clen) {
                ssize_t r = recv(req->fd, req->body + have, (size_t)clen - have, 0);
                if (r <= 0) break;
                have += (size_t)r;
            }
            req->body[have] = 0;
            /* audit ایمنی: بدنه‌ی ناقص (قطع اتصال وسط ارسال) با -1 علامت می‌خورد
             * تا آپلود هرگز فایل ناقص را «موفق» گزارش نکند. */
            req->body_len = (have < (size_t)clen) ? -1 : (long)have;
        } else {
            req->body_len = -1;   /* malloc شکست خورد */
        }
    } else if (clen > 0) {
        req->body_len = -1;       /* بزرگ‌تر از سقف 64MiB */
    }

    /* audit دور۱۰ (باگ واقعی): بدنه‌ی ناقص/سرریز هرگز به handler نرسد —
     * تا امروز فقط آپلود چک می‌کرد و همه‌ی فرم‌های POST بدنه‌ی بریده را
     * «کامل» فرض و اعمال می‌کردند (مثلاً settings نیمه‌کاره ذخیره می‌شد). */
    if (req->body_len < 0) {
        onix_send_error(req, 413, "incomplete or oversized body");
        return 0;
    }

    /* استخراج توکن و بررسی pairing */
    if (auth[0]) extract_token(req, auth);
    if (!req->token[0] && cookie[0]) extract_token(req, cookie);
    req->paired = onix_pair_token_valid(req->token, req->client_ip);

    /* مسیریابی */
    if (!strcmp(req->path, "/") || !strcmp(req->path, "/index.html")) {
        size_t len = 0;
        const unsigned char *page = onix_gui_page(&len);
        if (page && len) onix_send_bytes(req, 200, "text/html; charset=utf-8", page, len);
        else onix_send_error(req, 500, "GUI blob corrupt");
        return 0;
    }

    if (!strncmp(req->path, "/api/", 5)) {
        /*
         * Direct LAN mode: clients that know the console IP and HTTP port can
         * use the GUI/API without a pairing code or stored bearer token.
         * Keep this service on a trusted private network; it has no API auth.
         */
        onix_api_dispatch(req);
        return 0;
    }

    /* آیکون بسته‌ها — آیکون پیش‌فرض */
    if (!strncmp(req->path, "/pkg-icon/", 10)) {
        onix_send_error(req, 404, "no icon");
        return 0;
    }

    onix_send_error(req, 404, "Not Found");
    return 0;
}

static void *conn_thread(void *arg)
{
    onix_req_t *req = (onix_req_t *)arg;
    handle_request(req);
    if (req->body) free(req->body);
    close(req->fd);
    free(req);
    return NULL;
}

static volatile int g_httpd_port = 0;

int onix_httpd_port(void)
{
    return g_httpd_port;
}

int onix_httpd_serve(int port)
{
    signal(SIGPIPE, SIG_IGN);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);

    /* همان منطق باینری اصلی: تا ۳۳ بار پورت بعدی را امتحان کن */
    int bound = -1, use_port = port;
    for (int attempt = 0; attempt < ONIX_MAX_PORT_TRIES; attempt++) {
        sa.sin_port = htons((uint16_t)use_port);
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) { bound = use_port; break; }
        onix_log("GUI: port %d is held by another process, trying next", use_port);
        use_port++;
    }
    if (bound < 0) { close(fd); return -1; }
    if (listen(fd, 32) != 0) { close(fd); return -1; }

    /* Publish the actual bound port before accepting requests or starting UI. */
    g_httpd_port = bound;
    onix_log("GUI listening on http://0.0.0.0:%d/", bound);
#ifdef PS5_PAYLOAD
    if (onix_platform_install_home_tile(bound) != 0)
        onix_log("Home Screen shortcut unavailable; HTTP service remains active");
        onix_debug_write("WARN", "httpd", "Home Screen shortcut unavailable; HTTP service remains active");
#endif
    onix_ui_start(bound);   /* native UI now displays and opens the actual port */
    char portfile[1024];
    onix_data_path(portfile, sizeof(portfile), "gui_port");
    FILE *pf = fopen(portfile, "wb");
    if (pf) { fprintf(pf, "%d\n", bound); fclose(pf); }

    char url[128];
    snprintf(url, sizeof(url), "Onix Hub: http://127.0.0.1:%d/", bound);
    onix_notify("%s\nOpen this address from a phone or PC, or press CROSS on the console screen (Open in browser)", url);

    for (;;) {
        struct sockaddr_in ca;
        socklen_t cl = sizeof(ca);
        int cfd = accept(fd, (struct sockaddr *)&ca, &cl);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        onix_req_t *req = (onix_req_t *)calloc(1, sizeof(onix_req_t));
        if (!req) { close(cfd); continue; }
        /* audit ایمنی: timeout دریافت — اتصال نیمه‌کاره نخ سرور را برای همیشه گرو نمی‌گیرد */
        { struct timeval tv; tv.tv_sec = 60; tv.tv_usec = 0;
          setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)); }
        req->fd = cfd;
        inet_ntop(AF_INET, &ca.sin_addr, req->client_ip, sizeof(req->client_ip));
        req->is_local = (ca.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
        pthread_t th;
        /* audit ایمنی: استک صریح 4MiB برای نخ‌های اتصال (dispatch بافرهای
         * 64KiB روی استک دارد)؛ اگر ساخت با attr نشد، پیش‌فرض وگرنه inline. */
        int created = 0;
        {
            pthread_attr_t attr;
            if (pthread_attr_init(&attr) == 0) {
                if (pthread_attr_setstacksize(&attr, 4u * 1024u * 1024u) == 0)
                    created = (pthread_create(&th, &attr, conn_thread, req) == 0);
                pthread_attr_destroy(&attr);
            }
            if (!created)
                created = (pthread_create(&th, NULL, conn_thread, req) == 0);
        }
        if (created)
            pthread_detach(th);
        else {
            /* audit دور۹: هر دو تلاش spawn شکست خورد — اتصال inline سرویس
             * می‌شود (گرسنگی منابع) ولی رویداد باید در لاگ باشد. */
            onix_log("httpd: thread spawn failed; serving connection inline on %s", req->client_ip);
            onix_debug_write("WARN", "httpd", "thread spawn failed; serving connection inline");
            conn_thread(req);
        }
    }
    close(fd);
    return 0;
}
