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
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[onix] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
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
        else if (c < 0x20) { o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c); }
        else out[o++] = (char)c;
    }
    out[o] = 0;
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
