/*
 * native_ui.c — UI دسته‌ی نیتیو ONIX HUB برای PS5
 *
 * رندر مستقیم با SceVideoOut (۱۹۲۰×۱۰۸۰، دو بافر) + خواندن دسته با ScePad.
 * متن با فونت bitmap تعبیه‌شده‌ی 8x8 (font8x8.h) و در صورت وجود فایل
 * /data/onixhub/font.ttf با stb_truetype درشت‌تر رندر می‌شود.
 * کلید OPTIONSUI را می‌بندد؛ سرور HTTP در ادامه فعال می‌ماند.
 *
 * فراخوانی: onix_ui_start(port) — نخ جدا می‌سازد و فوراً برمی‌گردد.
 * در build میزبان (HOST_BUILD) این فایل هیچ کاری نمی‌کند.
 */
#include "../onix.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifdef PS5_PAYLOAD

#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include "font8x8.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../../third_party/stb/stb_truetype.h"

/* ---------- SceVideoOut ---------- */
typedef struct {
    uint32_t pixelFormat, tilingMode, aspectRatio;
    uint32_t width, height, pitchInPixel;
    uint32_t option, pad0;
    uint64_t pad1;
    uint32_t pad2[3];
    uint32_t pad3;
} video_attr_t;   /* 0x40 بایت */

int  sceVideoOutOpen(int userId, int busType, int index, const void *param);
int  sceVideoOutClose(int handle);
void sceVideoOutSetBufferAttribute(video_attr_t *attr, uint32_t pixelFormat, uint32_t tilingMode,
                                    uint32_t aspectRatio, uint32_t width, uint32_t height,
                                    uint32_t pitchInPixel);
int  sceVideoOutRegisterBuffers(int handle, int setIndex, void **addresses, int buffersNum,
                                const video_attr_t *attr);
int  sceVideoOutSubmitFlip(int handle, int bufferIndex, uint32_t flipMode, int64_t flipArg);
int  sceVideoOutSetFlipRate(int handle, int rate);
int  sceVideoOutWaitVblank(int handle);

/* ---------- ScePad ---------- */
typedef struct {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry, l2, r2;
    uint8_t reserved[130];   /* بزرگ‌تر از ساختار واقعی — امن */
} pad_data_t;

int scePadInit(void);
int scePadOpen(int userId, int type, int index, const void *param);
int scePadClose(int handle);
int scePadReadState(int handle, pad_data_t *data);

#define PAD_OPTIONS 0x00000008u
#define PAD_CIRCLE  0x00002000u
#define PAD_CROSS   0x00004000u

#define VW 1920
#define VH 1080
#define PF_A8B8G8R8_SRGB 0x80000000u
#define NBUF 2

static uint32_t *g_fb[NBUF];
static int g_vh = -1, g_pad = -1;
static int g_port = 9021;
static volatile int g_ui_running = 0;

/* فونت TTF اختیاری کاربر */
static stbtt_fontinfo g_ttf;
static unsigned char *g_ttf_data = NULL;
static int g_has_ttf = 0;

static uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    /* A8B8G8R8 در حافظه‌ی little-endian: بایت‌ها R,G,B,A */
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

static void px(int bi, int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= VW || y >= VH) return;
    g_fb[bi][(size_t)y * VW + x] = c;
}

static void fill_rect(int bi, int x0, int y0, int w, int h, uint32_t c)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) px(bi, x, y, c);
}

static void draw_char(int bi, int x, int y, char ch, int scale, uint32_t c)
{
    if (ch < 32 || ch > 126) ch = '?';
    const unsigned char *gl = onix_font8x8[ch - 32];
    for (int r = 0; r < 8; r++)
        for (int b = 0; b < 8; b++)
            if (gl[r] & (1u << b))
                fill_rect(bi, x + b * scale, y + r * scale, scale, scale, c);
}

static void draw_text(int bi, int x, int y, const char *s, int scale, uint32_t c)
{
    for (const char *p = s; *p; p++) {
        draw_char(bi, x, y, *p, scale, c);
        x += 8 * scale;
    }
}

static void draw_text_shadow(int bi, int x, int y, const char *s, int scale, uint32_t c)
{
    draw_text(bi, x + scale, y + scale, s, scale, rgba(0, 0, 0, 255));
    draw_text(bi, x, y, s, scale, c);
}

/* متن درشت با stb_truetype (اگر فونت کاربر موجود باشد) */
static int draw_text_ttf(int bi, int x, int y, const char *s, float size, uint32_t c)
{
    if (!g_has_ttf) return 0;
    float scale = stbtt_ScaleForPixelHeight(&g_ttf, size);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&g_ttf, &asc, &desc, &gap);
    int base = y + (int)(asc * scale);
    int pen = x;
    for (const char *p = s; *p; p++) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&g_ttf, *p, &adv, &lsb);
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(&g_ttf, *p, scale, scale, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0 && gw < 512 && gh < 512) {
            unsigned char tmp[512 * 64];
            if (gh <= 64) {
                stbtt_MakeCodepointBitmap(&g_ttf, tmp, gw, gh, gw, scale, scale, *p);
                for (int yy = 0; yy < gh; yy++)
                    for (int xx = 0; xx < gw; xx++) {
                        int a = tmp[yy * gw + xx];
                        if (a > 40) px(bi, pen + x0 + xx, base + y0 + yy, c);
                    }
            }
        }
        pen += (int)(adv * scale);
        if (p[1]) pen += (int)(stbtt_GetCodepointKernAdvance(&g_ttf, p[0], p[1]) * scale);
    }
    return pen - x;
}

static void draw_background(int bi, int t)
{
    /* پس‌زمینه‌ی تیره‌ی گرادیانی با نوار متحرک */
    for (int y = 0; y < VH; y++) {
        uint8_t g = (uint8_t)(14 + (y * 18) / VH);
        uint32_t row = rgba(8, g, (uint8_t)(g + 14), 255);
        uint32_t *line = g_fb[bi] + (size_t)y * VW;
        for (int x = 0; x < VW; x++) line[x] = row;
    }
    /* نوار بالای صفحه */
    fill_rect(bi, 0, 0, VW, 6, rgba(0, 200, 255, 255));
    /* نوار متحرک زیر عنوان */
    int seg = (t / 4) % (VW + 400) - 400;
    for (int x = 0; x < VW; x++) {
        int d = x - seg;
        if (d >= 0 && d < 400) {
            uint8_t v = (uint8_t)(255 - (d * 180) / 400);
            px(bi, x, 150, rgba(0, v, 255, 255));
            px(bi, x, 151, rgba(0, v, 255, 255));
        }
    }
}

static void render_frame(int bi, int frame, time_t started)
{
    draw_background(bi, frame);
    uint32_t white = rgba(235, 240, 250, 255);
    uint32_t cyan  = rgba(0, 200, 255, 255);
    uint32_t gray  = rgba(150, 160, 175, 255);
    uint32_t green = rgba(90, 220, 130, 255);

    /* عنوان */
    if (g_has_ttf) draw_text_ttf(bi, 96, 84, "ONIX HUB", 64.0f, white);
    else draw_text_shadow(bi, 96, 92, "ONIX HUB", 7, white);
    draw_text_shadow(bi, 100, 170, "PS5 payload server - reconstructed build", 3, cyan);

    time_t now = time(NULL);
    long up = (long)(now - started);
    char line[128];

    int y = 280;
    draw_text_shadow(bi, 100, y, "SERVER STATUS", 4, cyan); y += 70;
    draw_text_shadow(bi, 120, y, "HTTP + WebGUI active on:", 3, gray); y += 52;
    snprintf(line, sizeof(line), "http://<PS5-IP>:%d/", g_port);
    draw_text_shadow(bi, 140, y, line, 4, green); y += 70;
    draw_text_shadow(bi, 120, y, "Send ELF payloads to TCP port 9021", 3, gray); y += 48;
    snprintf(line, sizeof(line), "Uptime: %02ld:%02ld:%02ld", up / 3600, (up / 60) % 60, up % 60);
    draw_text_shadow(bi, 120, y, line, 3, white); y += 64;

    draw_text_shadow(bi, 100, y, "FEATURES", 4, cyan); y += 64;
    draw_text_shadow(bi, 120, y, "- File manager, ZIP/RAR, exFAT image builder", 3, gray); y += 44;
    draw_text_shadow(bi, 120, y, "- PKG inspect / extract / debug build", 3, gray); y += 44;
    draw_text_shadow(bi, 120, y, "- LZ4 + ZSTD packing, remote package install", 3, gray); y += 44;
    draw_text_shadow(bi, 120, y, "- Web pairing with on-screen code (local access)", 3, gray); y += 70;

    draw_text_shadow(bi, 100, VH - 186, "CROSS : Open in browser (console WebGUI)", 3, white);
    draw_text_shadow(bi, 100, VH - 140, "OPTIONS / CIRCLE : hide this screen (server keeps running)", 3, white);
    draw_text_shadow(bi, 100, VH - 96, "Open the WebGUI from any browser on your network.", 3, gray);
}

static void *ui_thread(void *arg)
{
    (void)arg;
    int uid = onix_platform_user_id();   /* مطابق اصلی: sceUserServiceGetInitialUser */
    g_vh = sceVideoOutOpen(uid, 0 /* bus main */, 0, NULL);
    if (g_vh < 0) { onix_log("UI: sceVideoOutOpen failed (%d)", g_vh); return NULL; }

    size_t fbsz = (size_t)VW * VH * 4;
    for (int i = 0; i < NBUF; i++) {
        void *m = mmap(NULL, (fbsz + 0x1FFFFF) & ~0x1FFFFFull,
                       PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (m == MAP_FAILED) { onix_log("UI: framebuffer mmap failed"); return NULL; }
        g_fb[i] = (uint32_t *)m;
        memset(m, 0, fbsz);
    }
    video_attr_t attr;
    memset(&attr, 0, sizeof(attr));
    sceVideoOutSetBufferAttribute(&attr, PF_A8B8G8R8_SRGB, 0, 0, VW, VH, VW);
    void *addrs[NBUF] = { g_fb[0], g_fb[1] };
    int r = sceVideoOutRegisterBuffers(g_vh, 0, addrs, NBUF, &attr);
    if (r < 0) { onix_log("UI: RegisterBuffers failed (%d)", r); return NULL; }
    sceVideoOutSetFlipRate(g_vh, 0);

    scePadInit();
    g_pad = scePadOpen(uid, 0, 0, NULL);

    /* فونت اختیاری کاربر */
    {
        char fp[1024];
        onix_data_path(fp, sizeof(fp), "font.ttf");
        FILE *f = fopen(fp, "rb");
        if (f) {
            fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
            if (sz > 1000 && sz < 8 * 1024 * 1024) {
                g_ttf_data = (unsigned char *)malloc((size_t)sz);
                if (g_ttf_data && fread(g_ttf_data, 1, (size_t)sz, f) == (size_t)sz &&
                    stbtt_InitFont(&g_ttf, g_ttf_data, stbtt_GetFontOffsetForIndex(g_ttf_data, 0)))
                    g_has_ttf = 1;
            }
            fclose(f);
        }
    }

    onix_log("native UI: 1920x1080 ready (pad %s)", g_pad >= 0 ? "ok" : "unavailable");
    time_t started = time(NULL);
    int cur = 0, frame = 0;
    uint32_t prev_buttons = 0;
    g_ui_running = 1;
    time_t last_keepalive = 0;
    while (g_ui_running) {
        render_frame(cur, frame++, started);
        sceVideoOutSubmitFlip(g_vh, cur, 1 /* vsync */, 0);
        sceVideoOutWaitVblank(g_vh);
        cur ^= 1;
        /* مطابق اصلی: صفحه هنگام نمایش UI روشن بماند (هر ۲ ثانیه) */
        {
            time_t now = time(NULL);
            if (now - last_keepalive >= 2) { onix_platform_ui_keepalive(); last_keepalive = now; }
        }
        if (g_pad >= 0) {
            pad_data_t pd;
            memset(&pd, 0, sizeof(pd));
            if (scePadReadState(g_pad, &pd) == 0) {
                uint32_t pressed = pd.buttons & ~prev_buttons;
                prev_buttons = pd.buttons;
                if (pressed & PAD_CROSS) {
                    /* مطابق اصلی: «Open in browser» — باز کردن WebGUI در مرورگر کنسول.
                     * نکته‌ی ممیزی: انتخاب کلید CROSS برای این کار INFERRED است
                     * (رشته‌های «Open in browser» و sceSystemServiceLaunchWebBrowser در
                     * اصلی اثبات شده‌اند؛ کلید دقیق از باینری قابل استخراج نبود). */
                    char url[128], err[128];
                    snprintf(url, sizeof(url), "http://127.0.0.1:%d/", g_port);
                    if (!onix_platform_open_browser(url, err, sizeof(err)))
                        onix_notify("Onix Hub: %s", err);
                }
                if (pressed & (PAD_OPTIONS | PAD_CIRCLE)) {
                    onix_log("native UI: closed by user — HTTP server keeps running");
                    break;
                }
            }
        }
    }
    if (g_pad >= 0) scePadClose(g_pad);
    if (g_vh >= 0) sceVideoOutClose(g_vh);
    g_ui_running = 0;
    return NULL;
}

void onix_ui_start(int port)
{
    g_port = port;
    pthread_t t;
    if (pthread_create(&t, NULL, ui_thread, NULL) == 0)
        pthread_detach(t);
    else
        onix_log("UI: cannot start thread");
}

void onix_ui_stop(void) { g_ui_running = 0; }

#else /* HOST_BUILD — بدون UI */

void onix_ui_start(int port) { (void)port; }
void onix_ui_stop(void) {}

#endif
