/* settings.c — تنظیمات و زبان UI با ماندگاری در /data/onixhub/settings.json */
#include "onix.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

onix_settings_t g_settings;

static void set_defaults(void)
{
    memset(&g_settings, 0, sizeof(g_settings));
    snprintf(g_settings.lang, sizeof(g_settings.lang), "en");
    snprintf(g_settings.sdk, sizeof(g_settings.sdk), "auto");
    snprintf(g_settings.drm, sizeof(g_settings.drm), "standard");
    g_settings.chunks = 0;
}

/* استخراج ساده‌ی مقدار رشته‌ای/عددی از فایل JSON تنظیمات */
static int json_get(const char *js, const char *key, char *out, size_t cap)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    if (*p == '"') {
        p++;
        size_t o = 0;
        while (*p && *p != '"' && o + 1 < cap) out[o++] = *p++;
        out[o] = 0;
        return 1;
    }
    size_t o = 0;
    while (*p && ((*p >= '0' && *p <= '9') || *p == '-') && o + 1 < cap) out[o++] = *p++;
    out[o] = 0;
    return o > 0;
}

void onix_settings_load(void)
{
    set_defaults();
    char path[1024];
    onix_data_path(path, sizeof(path), "settings.json");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    char v[160];
    if (json_get(buf, "lang", v, sizeof(v)))        snprintf(g_settings.lang, sizeof(g_settings.lang), "%.7s", v);
    if (json_get(buf, "lang_chosen", v, sizeof(v))) g_settings.lang_chosen = atoi(v);
    if (json_get(buf, "sdk", v, sizeof(v)))         snprintf(g_settings.sdk, sizeof(g_settings.sdk), "%.7s", v);
    if (json_get(buf, "drm", v, sizeof(v)))         snprintf(g_settings.drm, sizeof(g_settings.drm), "%.15s", v);
    if (json_get(buf, "chunks", v, sizeof(v)))      g_settings.chunks = atoi(v);
    if (json_get(buf, "passcode", v, sizeof(v)))    snprintf(g_settings.passcode, sizeof(g_settings.passcode), "%.32s", v);
    if (json_get(buf, "playgo_langs", v, sizeof(v)))snprintf(g_settings.playgo_langs, sizeof(g_settings.playgo_langs), "%.127s", v);
}

int onix_settings_save(void)
{
    char path[1024];
    onix_data_path(path, sizeof(path), "");
    onix_mkdirs(path);
    onix_data_path(path, sizeof(path), "settings.json");
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f,
        "{\"lang\":\"%s\",\"lang_chosen\":%d,\"sdk\":\"%s\",\"drm\":\"%s\","
        "\"chunks\":%d,\"passcode\":\"%s\",\"playgo_langs\":\"%s\"}\n",
        g_settings.lang, g_settings.lang_chosen, g_settings.sdk, g_settings.drm,
        g_settings.chunks, g_settings.passcode, g_settings.playgo_langs);
    fclose(f);
    return 0;
}
