/*
 * pair.c — جفت‌سازی دستگاه‌ها با کد شش‌رقمی
 * بازسازی پروتکل کشف‌شده از GUI اصلی (app.js بخش pair):
 *   GET  /api/pair/status → {local, paired, need_pair, code?, lang}
 *   POST /api/pair/start  → {code}
 *   POST /api/pair/show   → {ok, code}   (نمایش دوباره‌ی کد روی کنسول)
 *   POST /api/pair        code=XXXXXX → {ok, token} | {ok:false, err}
 *   خطاها: bad_code / locked / slots_full / local_only
 *   توکن Bearer در هدر Authorization یا کوکی onix_pair؛ نشست‌ها در
 *   /data/onixhub/pair_sessions.txt — مثل باینری اصلی.
 *
 * نکته‌ی وفاداری: رشته‌های حساس با همان الگوریتم XOR اصلی مبهم‌سازی
 * و در اجرا رمزگشایی می‌شوند (نگاه کنید به obf_decode_str).
 */
#include "onix.h"
#include <errno.h>   /* audit دور۹ */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <stdarg.h>

static pthread_mutex_t g_pair_mutex = PTHREAD_MUTEX_INITIALIZER;

onix_pair_state_t g_pair;

/* --- رشته‌های مبهم‌سازی‌شده (تولیدشده با tools/obf_str.py) ---
 * تصحیح ممیزی: در باینری اصلی این دو رشته plaintext هستند («pair required» در
 * VA 0x5557ce و «onix_pair» در VA 0x551a0d — اثبات‌شده با جستجوی بایتی در ELF).
 * الگوریتم XOR زنجیره‌ای (0xA3577267) در خودِ باینری اصلی فقط برای لایه‌ی درونی
 * بلاب GUI به کار رفته است. مبهم‌سازی این دو رشته در این بازسازی، یک لایه‌ی
 * اضافی و هم‌خانواده با همان الگوریتم است — نه بازتولید رفتار اصلی. */
/* "pair required" با کلید 0x6F69786E */
static const uint8_t OBF_PAIR_REQUIRED[] = {
    0x44,0x3d,0x13,0x76,0x8a,0x88,0x9a,0x04,0x95,0x84,0x61,0xa3,0x7b};
/* "onix_pair" با کلید 0x6F69786E */
static const uint8_t OBF_COOKIE_NAME[] = {0x5b,0x2d,0x03,0x6c,0xef,0xef,0xf9,0x7f,0xe9};

static void obf_decode_str(const uint8_t *src, size_t n, uint32_t key, char *out)
{
    onix_obf_decode(src, (uint8_t *)out, n, key);
    out[n] = 0;
}

const char *onix_pair_cookie_name(char *buf)
{
    obf_decode_str(OBF_COOKIE_NAME, sizeof(OBF_COOKIE_NAME), 0x6F69786Eu, buf);
    return buf;
}

void onix_pair_init(void)
{
    memset(&g_pair, 0, sizeof(g_pair));
    /* بارگذاری نشست‌ها از pair_sessions.txt (مثل باینری اصلی) */
    char path[1024];
    onix_data_path(path, sizeof(path), "pair_sessions.txt");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) && g_pair.count < ONIX_MAX_DEVICES) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        /* قالب: token|ip|name|since */
        char *bar1 = strchr(line, '|');
        if (!bar1) continue;
        *bar1 = 0;
        char *bar2 = strchr(bar1 + 1, '|');
        if (!bar2) continue;
        *bar2 = 0;
        char *bar3 = strchr(bar2 + 1, '|');
        if (!bar3) continue;
        *bar3 = 0;
        onix_device_t *d = &g_pair.dev[g_pair.count];
        snprintf(d->token, sizeof(d->token), "%.64s", line);
        snprintf(d->ip, sizeof(d->ip), "%s", bar1 + 1);
        snprintf(d->name, sizeof(d->name), "%s", bar2 + 1);
        d->since = atol(bar3 + 1);
        if (d->token[0]) g_pair.count++;
    }
    fclose(f);
}

static void sessions_save(void)
{
    /* audit دور۹: اتمیک (tmp+rename) + شکست با WARN ثبت می‌شود — قبلاً قطع
     * وسط نوشتن نشست‌ها را بی‌صدا خراب/گم می‌کرد. */
    char path[1024], tmp[1100];
    onix_data_path(path, sizeof(path), "pair_sessions.txt");
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        onix_debug_write("WARN", "pair", "cannot save pair sessions to %s (errno %d)", tmp, errno);
        return;
    }
    int ok = 1;
    for (int i = 0; i < g_pair.count && ok; i++)
        ok = fprintf(f, "%s|%s|%s|%ld\n", g_pair.dev[i].token, g_pair.dev[i].ip,
                     g_pair.dev[i].name, g_pair.dev[i].since) >= 0;
    if (ok && fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        onix_debug_write("WARN", "pair", "cannot save pair sessions to %s (errno %d)", path, errno);
    }
}

static int pair_notify_code_locked(void)
{
    char msg[64];
    snprintf(msg, sizeof(msg), "Onix Hub pairing code: %s", g_pair.code);
    return onix_notify("%s", msg);
}

int onix_pair_code_start(char *code_out)
{
    long now = onix_now_ms();
    pthread_mutex_lock(&g_pair_mutex);
    if (g_pair.code[0] && now < g_pair.code_expires_ms) {
        snprintf(code_out, 8, "%s", g_pair.code);
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    char hx[8];
    onix_rand_hex(hx, 3);
    unsigned v = (unsigned)strtoul(hx, NULL, 16) % 1000000u;
    snprintf(g_pair.code, sizeof(g_pair.code), "%06u", v);
    g_pair.code_expires_ms = now + 5 * 60 * 1000;
    g_pair.fails = 0;
    g_pair.last_show_ms = 0;
    snprintf(code_out, 8, "%s", g_pair.code);
    int notify_rc = pair_notify_code_locked();
    onix_log("pair code generated");
    pthread_mutex_unlock(&g_pair_mutex);
    return notify_rc < 0 ? -1 : 0;
}

/* Return 1 on successful re-notification, 0 when no code is active,
 * -1 during the 30-second cooldown, and -2 when the PS5 notification fails. */
int onix_pair_code_show(long *retry_after)
{
    long now = onix_now_ms();
    if (retry_after) *retry_after = 0;
    pthread_mutex_lock(&g_pair_mutex);
    if (!g_pair.code[0] || now >= g_pair.code_expires_ms) {
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    if (g_pair.last_show_ms && now >= g_pair.last_show_ms &&
        now - g_pair.last_show_ms < 30 * 1000) {
        if (retry_after)
            *retry_after = (30 * 1000 - (now - g_pair.last_show_ms)) / 1000 + 1;
        pthread_mutex_unlock(&g_pair_mutex);
        return -1;
    }
    int notify_rc = pair_notify_code_locked();
    if (notify_rc < 0) {
        pthread_mutex_unlock(&g_pair_mutex);
        return -2;
    }
    g_pair.last_show_ms = now;
    pthread_mutex_unlock(&g_pair_mutex);
    return 1;
}

/* The status endpoint may reveal the code only to the loopback/local UI. */
void onix_pair_code_status(char *out, size_t cap, int allow_code)
{
    long now = onix_now_ms();
    pthread_mutex_lock(&g_pair_mutex);
    if (allow_code && g_pair.code[0] && now < g_pair.code_expires_ms)
        snprintf(out, cap, "\"%s\"", g_pair.code);
    else
        snprintf(out, cap, "null");
    pthread_mutex_unlock(&g_pair_mutex);
}

int onix_pair_check_code(const char *code, const char *ip,
                         char *token_out, size_t cap, char *err, size_t errcap)
{
    long now = onix_now_ms();
    pthread_mutex_lock(&g_pair_mutex);
    if (now < g_pair.lock_until_ms) {
        snprintf(err, errcap, "locked");
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    if (!g_pair.code[0] || now >= g_pair.code_expires_ms) {
        snprintf(err, errcap, "bad_code");
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    if (strcmp(code, g_pair.code) != 0) {
        if (++g_pair.fails >= 5) {
            g_pair.lock_until_ms = now + 60 * 1000; /* یک دقیقه قفل */
            g_pair.fails = 0;
        }
        snprintf(err, errcap, "bad_code");
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    if (g_pair.count >= ONIX_MAX_DEVICES) {
        snprintf(err, errcap, "slots_full");
        pthread_mutex_unlock(&g_pair_mutex);
        return 0;
    }
    onix_device_t *d = &g_pair.dev[g_pair.count];
    memset(d, 0, sizeof(*d));
    onix_rand_hex(d->token, 24);
    snprintf(d->ip, sizeof(d->ip), "%s", ip ? ip : "");
    snprintf(d->name, sizeof(d->name), "%.60s", ip ? ip : "device");
    d->since = (long)time(NULL);
    snprintf(token_out, cap, "%s", d->token);
    g_pair.count++;
    g_pair.code[0] = 0;          /* کد یک‌بارمصرف */
    g_pair.code_expires_ms = 0;
    sessions_save();
    onix_log("device paired: ip=%s (slots %d/%d)", ip ? ip : "?", g_pair.count, ONIX_MAX_DEVICES);
    pthread_mutex_unlock(&g_pair_mutex);
    return 1;
}

static void pair_json_append(char *buf, size_t cap, size_t *used, const char *fmt, ...)
{
    if (!buf || !used || *used >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= cap - *used) *used = cap - 1;
    else *used += (size_t)n;
}

int onix_pair_device_count(void)
{
    pthread_mutex_lock(&g_pair_mutex);
    int count = g_pair.count;
    pthread_mutex_unlock(&g_pair_mutex);
    return count;
}

int onix_pair_token_valid(const char *token, const char *ip)
{
    (void)ip;
    if (!token || !*token) return 0;
    int valid = 0;
    pthread_mutex_lock(&g_pair_mutex);
    for (int i = 0; i < g_pair.count; i++) {
        if (strcmp(g_pair.dev[i].token, token) == 0) {
            valid = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_pair_mutex);
    return valid;
}

void onix_pair_devices_json(char *buf, size_t cap, const char *me_token)
{
    if (!buf || cap == 0) return;
    size_t o = 0;
    char meid[17] = "";
    if (me_token && *me_token) snprintf(meid, sizeof(meid), "%.16s", me_token);

    pthread_mutex_lock(&g_pair_mutex);
    pair_json_append(buf, cap, &o, "\"me\":\"%s\",\"list\":[", meid);
    pair_json_append(buf, cap, &o,
        "{\"id\":\"console\",\"host\":true,\"name\":\"%s\"}", ONIX_TITLE);
    long now = (long)time(NULL);
    for (int i = 0; i < g_pair.count && o < cap - 1; i++) {
        char ide[17], ipe[80];
        snprintf(ide, sizeof(ide), "%.16s", g_pair.dev[i].token);
        onix_json_escape(g_pair.dev[i].ip, ipe, sizeof(ipe));
        long since = now - g_pair.dev[i].since;
        if (since < 0) since = 0;
        pair_json_append(buf, cap, &o,
            ",{\"id\":\"%s\",\"ip\":\"%s\",\"since\":%ld,\"host\":false}",
            ide, ipe, since);
    }
    pair_json_append(buf, cap, &o, "]");
    pthread_mutex_unlock(&g_pair_mutex);
}

int onix_pair_kick(const char *id)
{
    if (!id || !*id) return 0;
    int removed = 0;
    pthread_mutex_lock(&g_pair_mutex);
    for (int i = 0; i < g_pair.count; i++) {
        if (strncmp(g_pair.dev[i].token, id, 16) == 0) {
            for (int j = i; j + 1 < g_pair.count; j++)
                g_pair.dev[j] = g_pair.dev[j + 1];
            g_pair.count--;
            sessions_save();
            removed = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_pair_mutex);
    return removed;
}

const char *onix_pair_required_str(char *buf)
{
    obf_decode_str(OBF_PAIR_REQUIRED, sizeof(OBF_PAIR_REQUIRED), 0x6F69786Eu, buf);
    return buf;
}
