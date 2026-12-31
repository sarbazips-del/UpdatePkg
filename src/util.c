/* util.c — توابع عمومی (لاگ، مسیرها، URL، JSON، MIME) */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <errno.h>
#include <ctype.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>

void onix_log(const char *fmt, ...)
{
    char buf[3300];
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    /* audit دور۷: هم‌قالب با debuglog — برش پیام در stderr/فایل نشان بگیرد */
    if (r >= (int)sizeof(buf) && sizeof(buf) > 16) {
        const char *m = " [truncated]";
        size_t ml = strlen(m);
        memcpy(buf + sizeof(buf) - 1 - ml, m, ml);
        buf[sizeof(buf) - 1] = 0;
    }
    fprintf(stderr, "[onix] %s\n", buf);
    /* سیستم دیباگ: هر خط لاگ روی دیسک هم ثبت می‌شود (tee) */
    onix_debug_write("INFO", NULL, "%s", buf);
}

const char *onix_data_dir(void)
{
    const char *d = getenv(ONIX_DATA_DIR_ENV);
    return (d && *d) ? d : ONIX_DATA_DIR_DEF;
}

char *onix_data_path(char *buf, size_t cap, const char *rel)
{
    snprintf(buf, cap, "%s/%s", onix_data_dir(), rel);
    return buf;
}

/* fsync بازگشتی درخت فایل/پوشه — پارامتر unpack sync (قرارداد GUI) */
int onix_sync_tree(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char c[2048];
            snprintf(c, sizeof(c), "%s/%s", path, de->d_name);
            onix_sync_tree(c);
        }
        closedir(d);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) { fsync(fd); close(fd); }
    } else {
        int fd = open(path, O_RDONLY);
        if (fd >= 0) { fsync(fd); close(fd); }
    }
    return 0;
}

int onix_mkdirs(const char *path)
{
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void onix_url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') { *o++ = ' '; continue; }
        if (s[0] == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
            *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2]));
            s += 2;
            continue;
        }
        *o++ = *s;
    }
    *o = 0;
}

/* مقدار key را از رشته‌ی query یا body فرم‌ URL-encoded بیرون می‌کشد (decode شده) */
static int param_from(const char *src, const char *key, char *out, size_t cap, char sep)
{
    size_t klen = strlen(key);
    const char *p = src;
    out[0] = 0;
    while (p && *p) {
        const char *end = strchr(p, sep);
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - klen - 1;
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = 0;
            onix_url_decode(out);
            return 1;
        }
        p = end ? end + 1 : NULL;
    }
    return 0;
}

int onix_qparam(const char *query, const char *key, char *out, size_t cap)
{
    return param_from(query, key, out, cap, '&');
}

int onix_form_param(const char *body, const char *key, char *out, size_t cap)
{
    if (!body) { out[0] = 0; return 0; }
    return param_from(body, key, out, cap, '&');
}

void onix_json_escape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (; in && *in && o + 7 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\r') { out[o++] = '\\'; out[o++] = 'r'; }
        else if (c == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (c < 0x20) { o = onix_snfmt(out, cap, o, "\\u%04x", c); }
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

/* audit دور۱۰ (رفع باگ سرریز واقعی): جایگزین امن الگوی
 * «off += snprintf(buf+off, cap-off, ...)"» — طولِ برگشتی snprintf «قصد» را
 * می‌گوید نه «نوشتن» را؛ جمع‌کردنشان off را از cap رد می‌کرد و نوشتن بعدی
 * با اندازه‌ی سرریز‌شده (size_t) روی هیپ/استک می‌نوشت (PoC با ASan ثابت شد).
 * این helper off را همیشه ≤ cap-1 نگه می‌دارد. */
size_t onix_snfmt(char *buf, size_t cap, size_t off, const char *fmt, ...)
{
    va_list ap;
    int w;
    if (!buf || cap == 0) return off;
    if (off >= cap) off = cap - 1;
    va_start(ap, fmt);
    w = vsnprintf(buf + off, cap - off, fmt ? fmt : "", ap);
    va_end(ap);
    if (w < 0) return off;
    if ((size_t)w >= cap - off) return cap - 1;
    return off + (size_t)w;
}

void onix_rand_hex(char *out, size_t nbytes)
{
    static const char hx[] = "0123456789abcdef";
    unsigned char rb[64];
    size_t got = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { got = fread(rb, 1, nbytes > sizeof(rb) ? sizeof(rb) : nbytes, f); fclose(f); }
    if (got < nbytes) {
        for (size_t i = got; i < nbytes; i++) rb[i] = (unsigned char)(rand() & 0xff);
    }
    for (size_t i = 0; i < nbytes; i++) {
        out[i * 2]     = hx[rb[i] >> 4];
        out[i * 2 + 1] = hx[rb[i] & 0xf];
    }
    out[nbytes * 2] = 0;
}

const char *onix_mime(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcasecmp(dot, ".html")) return "text/html; charset=utf-8";
    if (!strcasecmp(dot, ".js"))   return "application/javascript; charset=utf-8";
    if (!strcasecmp(dot, ".css"))  return "text/css; charset=utf-8";
    if (!strcasecmp(dot, ".json")) return "application/json; charset=utf-8";
    if (!strcasecmp(dot, ".png"))  return "image/png";
    if (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcasecmp(dot, ".svg"))  return "image/svg+xml";
    if (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".log")) return "text/plain; charset=utf-8";
    if (!strcasecmp(dot, ".pkg"))  return "application/octet-stream";
    return "application/octet-stream";
}

long onix_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* ---------- استخراج حداقلی مقادیر JSON (برای update feed و ژورنال resume) ---------- */

/* رمزگشایی یک رشته‌ی JSON در *pp (فرض: **pp == '"')؛ اشاره‌گر را بعد از رشته می‌برد */
static int json_parse_string(const char **pp, char *out, size_t cap)
{
    const char *p = *pp;
    size_t o = 0;
    if (!p || *p != '"') return 0;
    p++;
    while (*p && *p != '"') {
        unsigned char c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            char e = *p;
            if (e == 'n') { if (o + 1 < cap) out[o++] = '\n'; }
            else if (e == 'r') { if (o + 1 < cap) out[o++] = '\r'; }
            else if (e == 't') { if (o + 1 < cap) out[o++] = '\t'; }
            else if (e == 'b') { if (o + 1 < cap) out[o++] = '\b'; }
            else if (e == 'f') { if (o + 1 < cap) out[o++] = '\f'; }
            else if (e == 'u' && p[1] && p[2] && p[3] && p[4]) {
                unsigned cp = 0;
                for (int i = 1; i <= 4; i++) {
                    char h = p[i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                }
                p += 4;
                /* surrogate pair ساده */
                if (cp >= 0xD800 && cp <= 0xDBFF && p[1] == '\\' && p[2] == 'u') {
                    unsigned lo = 0;
                    for (int i = 3; i <= 6; i++) {
                        char h = p[i];
                        lo <<= 4;
                        if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                    }
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                if (cp < 0x80) { if (o + 1 < cap) out[o++] = (char)cp; }
                else if (cp < 0x800) {
                    if (o + 2 < cap) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
                } else if (cp < 0x10000) {
                    if (o + 3 < cap) {
                        out[o++] = (char)(0xE0 | (cp >> 12));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                } else {
                    if (o + 4 < cap) {
                        out[o++] = (char)(0xF0 | (cp >> 18));
                        out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                }
            }
            else if (o + 1 < cap) out[o++] = e;   /* \" \\ \/ و بقیه عیناً */
            p++;
            continue;
        }
        if (o + 1 < cap) out[o++] = (char)c;
        p++;
    }
    if (*p == '"') p++;
    if (cap) out[o] = 0;
    *pp = p;
    return 1;
}

static const char *json_find_value(const char *js, const char *key)
{
    /* جستجوی "key" با عبور از رشته‌های قبلی (برای پرهیز از تطابق داخل مقدارها) */
    const char *p = js;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t pl = strlen(pat);
    while (*p) {
        if (*p == '"') {
            if (!strncmp(p, pat, pl)) {
                const char *q = p + pl;
                while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
                if (*q == ':') {
                    q++;
                    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
                    return q;
                }
                return NULL;
            }
            /* رد شدن از یک رشته‌ی کامل */
            char tmp[4];
            const char *r = p;
            json_parse_string(&r, tmp, sizeof(tmp));
            p = r;
            continue;
        }
        p++;
    }
    return NULL;
}

int onix_json_get_str(const char *js, const char *key, char *out, size_t cap)
{
    if (!js || !key) { if (cap) out[0] = 0; return 0; }
    const char *v = json_find_value(js, key);
    if (!v || *v != '"') { if (cap) out[0] = 0; return 0; }
    return json_parse_string(&v, out, cap);
}

long onix_json_get_num(const char *js, const char *key, long dflt)
{
    if (!js || !key) return dflt;
    const char *v = json_find_value(js, key);
    if (!v) return dflt;
    char *end = NULL;
    long n = strtol(v, &end, 10);
    return end != v ? n : dflt;
}

double onix_json_get_dnum(const char *js, const char *key, double dflt)
{
    if (!js || !key) return dflt;
    const char *v = json_find_value(js, key);
    if (!v) return dflt;
    char *end = NULL;
    double n = strtod(v, &end);
    return end != v ? n : dflt;
}
