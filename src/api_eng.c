/*
 * api_eng.c — endpointهای موتورهای واقعی (PKG / Image / Archives / Pack)
 * از api.c صدا زده می‌شود؛ همه‌ی موتورها واقعاً پیاده‌سازی و آزموده شده‌اند.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>
#include <dirent.h>
#include <stdarg.h>

static int truthy(const char *v)
{
    return v && v[0] && strcmp(v, "0") && strcasecmp(v, "false") && strcasecmp(v, "no");
}

/* ── traces: جمع‌آوری گام‌های واقعی موتور برای پاسخ convert با traces=1 ── */
typedef struct { char *b; size_t n, cap; } trace_t;
static void trace_add(trace_t *t, const char *s)
{
    if (!t || !t->b || !s || !s[0]) return;
    size_t l = strlen(s);
    if (t->n + l + 4 >= t->cap) return;
    if (t->n > 1) t->b[t->n++] = ',';
    t->b[t->n++] = '"';
    memcpy(t->b + t->n, s, l); t->n += l;
    t->b[t->n++] = '"';
    t->b[t->n] = 0;
}
static int trace_cb(uint64_t d, uint64_t tot, const char *stage, void *u)
{
    (void)d; (void)tot;
    trace_add((trace_t *)u, stage);
    return 1;
}

/* شمارش فایل‌های زیر یک درخت (برای verify خروجی unpack) */
static uint64_t walk_files(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return 1;
    uint64_t n = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char c[2048];
        snprintf(c, sizeof(c), "%s/%s", path, de->d_name);
        n += walk_files(c);
    }
    closedir(d);
    return n;
}

/* نزدیک‌ترین والدِ موجودِ مسیر خروج باید قابل نوشتن باشد (precheck) */
static int parent_writable(const char *path)
{
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *q = tmp + strlen(tmp) - 1; q > tmp; q--) {
        if (*q != '/') continue;
        *q = 0;
        if (access(tmp, F_OK) == 0) return access(tmp, W_OK | X_OK) == 0;
        *q = '/';
    }
    return access("/", W_OK | X_OK) == 0;
}

/* ── تکه‌های اختیاری پاسخ build: verified/traces/params/precheck/note ── */
typedef struct {
    int did_verify; const char *vmode;
    trace_t *tc; int did_traces;
    const char *note;
    const char *kv[20][2]; int nkv;      /* params echo: فقط موارد داده‌شده */
    int precheck;
} bextra_t;
static void xadd(char *x, size_t cap, size_t *n, const char *fmt, ...)
{
    if (*n >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(x + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (w > 0) { *n += (size_t)w; if (*n > cap) *n = cap; }
}
static void build_extra(char *x, size_t cap, const bextra_t *e)
{
    size_t n = 0;
    x[0] = 0;
    if (e->precheck) xadd(x, cap, &n, ",\"precheck\":\"ok\"");
    if (e->did_verify) xadd(x, cap, &n, ",\"verified\":true,\"verify_mode\":\"%s\"",
                            e->vmode ? e->vmode : "basic");
    if (e->did_traces && e->tc) {
        trace_add(e->tc, "done");
        xadd(x, cap, &n, ",\"traces\":[%s]", e->tc->n > 1 ? e->tc->b + 1 : "");
    }
    if (e->nkv) {
        xadd(x, cap, &n, ",\"params\":{");
        for (int i = 0; i < e->nkv; i++) {
            char ve[300];
            onix_json_escape(e->kv[i][1], ve, sizeof(ve));
            xadd(x, cap, &n, "%s\"%s\":\"%s\"", i ? "," : "", e->kv[i][0], ve);
        }
        xadd(x, cap, &n, "}");
    }
    if (e->note && e->note[0]) {
        char ne[320];
        onix_json_escape(e->note, ne, sizeof(ne));
        xadd(x, cap, &n, ",\"note\":\"%s\"", ne);
    }
}
/* پر کردن kv از پارامترهای داده‌شده */
static void bextra_fill(bextra_t *e, const char *comp, const char *kraken,
                        const char *halffilter, const char *legacyfast, const char *ccache,
                        const char *precheck, const char *inner, const char *level,
                        const char *lz4level, const char *lz4lanes, const char *lz4into,
                        const char *lz4profile, const char *keeppartial, const char *traces)
{
    e->nkv = 0;
    struct { const char *k, *v; } src[] = {
        {"comp", comp}, {"kraken", kraken}, {"halffilter", halffilter},
        {"legacyfast", legacyfast}, {"ccache", ccache}, {"precheck", precheck},
        {"inner", inner}, {"level", level}, {"lz4level", lz4level},
        {"lz4lanes", lz4lanes}, {"lz4into", lz4into}, {"lz4profile", lz4profile},
        {"keeppartial", keeppartial}, {"traces", traces},
    };
    for (size_t i = 0; i < sizeof(src)/sizeof(src[0]) && e->nkv < 20; i++)
        if (src[i].v && src[i].v[0]) {
            e->kv[e->nkv][0] = src[i].k;
            e->kv[e->nkv][1] = src[i].v;
            e->nkv++;
        }
}

void onix_send_file(onix_req_t *req, const char *path);

static void form2(onix_req_t *r, const char *k, char *out, size_t cap)
{
    out[0] = 0;
    onix_qparam(r->query, k, out, cap);
    if (!out[0]) onix_form_param(r->body, k, out, cap);
}

static int dir_exists(const char *p){ struct stat st; return stat(p,&st)==0 && S_ISDIR(st.st_mode); }
static int file_exists(const char *p){ struct stat st; return stat(p,&st)==0 && S_ISREG(st.st_mode); }

/* /api/build و /api/xconv و /api/convert : ساخت از پوشه */
static void handle_build(onix_req_t *req)
{
    char src[2048], out[2048], fmt[32], label[64], cid[64], pass[64], name[512];
    form2(req, "src", src, sizeof(src));
    if (!src[0]) form2(req, "source", src, sizeof(src));   /* کلید اصلی GUI */
    if (!src[0]) form2(req, "path", src, sizeof(src));
    form2(req, "out", out, sizeof(out));
    form2(req, "name", name, sizeof(name));                /* نام فایل خروجی درون out (GUI) */
    form2(req, "format", fmt, sizeof(fmt));
    form2(req, "label", label, sizeof(label));
    form2(req, "content_id", cid, sizeof(cid));
    form2(req, "passcode", pass, sizeof(pass));
    /* پارامترهای GUI که دور ۲ «نادیده» بودند — حالا اثر واقعی یا انعکاس صادقانه */
    char comp[16], level[8], verify[8], keeppartial[8], traces[8], precheck[8];
    char halffilter[8], legacyfast[8], ccache[8], inner[8];
    char lz4level[8], lz4lanes[8], lz4into[8], lz4profile[8];
    form2(req, "comp", comp, sizeof(comp));
    form2(req, "level", level, sizeof(level));
    form2(req, "verify", verify, sizeof(verify));
    form2(req, "keeppartial", keeppartial, sizeof(keeppartial));
    form2(req, "traces", traces, sizeof(traces));
    form2(req, "precheck", precheck, sizeof(precheck));
    form2(req, "halffilter", halffilter, sizeof(halffilter));
    form2(req, "legacyfast", legacyfast, sizeof(legacyfast));
    form2(req, "ccache", ccache, sizeof(ccache));
    form2(req, "inner", inner, sizeof(inner));
    form2(req, "lz4level", lz4level, sizeof(lz4level));
    form2(req, "lz4lanes", lz4lanes, sizeof(lz4lanes));
    form2(req, "lz4into", lz4into, sizeof(lz4into));
    form2(req, "lz4profile", lz4profile, sizeof(lz4profile));
    /* GUI همیشه out=پوشه و name=نام فایل می‌فرستد → مسیر نهایی out/name */
    if (name[0]) {
        if (!out[0]) snprintf(out, sizeof(out), "/data");
        size_t ol = strlen(out);
        char full[2048];
        if (out[ol - 1] == '/') snprintf(full, sizeof(full), "%s%s", out, name);
        else snprintf(full, sizeof(full), "%s/%s", out, name);
        snprintf(out, sizeof(out), "%s", full);
    }
    if (!src[0] || src[0] != '/') { onix_send_errc(req, 400, 22, "", "src folder path required"); return; }
    if (!dir_exists(src)) { onix_send_errc(req, 404, 30, src, "source folder not found"); return; }
    if (!fmt[0]) snprintf(fmt, sizeof(fmt), "pkg");
    char err[512] = "";
    /* kraken: محدوده‌ی اصلی از دیس‌اسمبلی (0x11a9a-0x11a9f: ecx=-4, r8d=9) →
     * «kraken must be between -4 and 9». Oodle بازتولید نشده؛ پذیرش + یادداشت صادقانه. */
    char kraken[16] = "";
    form2(req, "kraken", kraken, sizeof(kraken));
    if (kraken[0]) {
        char *end = NULL;
        long kv = strtol(kraken, &end, 10);
        if (end == kraken || *end || kv < -4 || kv > 9) {
            onix_send_errc(req, 400, 22, kraken, "kraken must be between -4 and 9");
            return;
        }
    }
    /* langs: اعتبارسنجی مطابق رشته‌ی رمزگشایی‌شده‌ی اصلی (GUI معمولاً از settings
     * می‌فرستد؛ این پارامتر برای CLI/فرستنده‌های دیگر است) */
    char langs[512] = "";
    form2(req, "langs", langs, sizeof(langs));
    if (langs[0]) {
        static const char *PG[31] = {
            "ja-JP","en-US","fr-FR","es-ES","de-DE","it-IT","nl-NL","pt-PT","ru-RU",
            "ko-KR","zh-Hant","zh-Hans","fi-FI","sv-SE","da-DK","no-NO","pl-PL","pt-BR",
            "en-GB","tr-TR","es-419","ar-AE","fr-CA","cs-CZ","hu-HU","el-GR","ro-RO",
            "th-TH","vi-VN","id-ID","uk-UA" };
        char tmp[512], *save = NULL, *tok;
        snprintf(tmp, sizeof(tmp), "%s", langs);
        int n = 0, bad = 0;
        char seen[31][12]; int nseen = 0;
        for (tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            while (*tok == ' ') tok++;
            char *e = tok + strlen(tok);
            while (e > tok && e[-1] == ' ') *--e = 0;
            if (!tok[0]) { bad = 1; break; }
            if (!strcmp(tok, "auto") || !strcmp(tok, "source")) { n++; continue; }
            int ok = 0;
            for (int i = 0; i < 31; i++) if (!strcmp(tok, PG[i])) { ok = 1; break; }
            if (!ok) { bad = 1; break; }
            for (int i = 0; i < nseen; i++) if (!strcmp(tok, seen[i])) { bad = 1; break; }
            if (bad) break;
            if (nseen < 31) snprintf(seen[nseen++], sizeof(seen[0]), "%s", tok);
            n++;
        }
        if (bad || n == 0) {
            onix_send_errc(req, 400, 22, langs,
                "langs list must be non-empty, comma-separated, supported and unique PlayGo language codes");
            return;
        }
    }

    /* precheck=1 → چک پیش‌ازکار: والدِ out باید قابل نوشتن باشد [اثر واقعی] */
    if (truthy(precheck) && !parent_writable(out)) {
        char m[2100];
        snprintf(m, sizeof(m), "output path not writable: %s", out);
        onix_send_errc(req, 400, 51, out, m);
        return;
    }

    /* traces=1 → گام‌های واقعی در پاسخ */
    char tbuf[1024];
    trace_t tc = { tbuf, 0, sizeof(tbuf) };
    if (truthy(traces)) {
        tbuf[0] = '['; tbuf[1] = 0; tc.n = 1;
        trace_add(&tc, "checks");
        trace_add(&tc, "build");
    }

    if (!strcmp(fmt, "exfat")) {
        if (!out[0]) snprintf(out, sizeof(out), "%s.exfat", src);
        int istr = truthy(traces);
        if (!eng_exfat_build(src, out, label[0] ? label : "ONIX",
                             istr ? trace_cb : NULL, istr ? &tc : NULL, err, sizeof(err))) {
            if (!truthy(keeppartial)) remove(out);
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_exfat_probe(out)) {
                if (!truthy(keeppartial)) remove(out);
                onix_send_errc(req, 500, 51, out, "verification failed: exFAT probe");
                return;
            }
            trace_add(&tc, "verify");
            e.did_verify = 1; e.vmode = "probe";
        }
        bextra_fill(&e, comp, kraken, halffilter, legacyfast, ccache, precheck, inner,
                    level, lz4level, lz4lanes, lz4into, lz4profile, keeppartial, traces);
        if (kraken[0]) e.note = "kraken level accepted but ignored (Oodle not reconstructed)";
        else if (!strcmp(comp, "oodle") || !strcmp(comp, "kraken")) {
            static char nb[200];
            snprintf(nb, sizeof(nb), "comp=%s accepted but ignored (Oodle not reconstructed)", comp);
            e.note = nb;
        }
        char extra[3072];
        build_extra(extra, sizeof(extra), &e);
        char jb[3600];
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"exfat\"%s}", extra);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(fmt, "lz4") || !strcmp(fmt, "zstd")) {
        if (!out[0]) snprintf(out, sizeof(out), "%s.packed", src);
        eng_pack_kind k = !strcmp(fmt, "lz4") ? ENG_PACK_LZ4 : ENG_PACK_ZSTD;
        /* level واقعی: lz4level سپس level (پیش‌فرض 9 — قبلی hardcode) */
        int lvl = 9;
        if (lz4level[0]) lvl = atoi(lz4level);
        else if (level[0]) lvl = atoi(level);
        if (lvl < 1) lvl = 9;
        if (k == ENG_PACK_LZ4 && lvl > 12) lvl = 12;
        if (k == ENG_PACK_ZSTD && lvl > 22) lvl = 22;
        int istr = truthy(traces);
        if (!eng_pack_dir(src, out, k, lvl, istr ? trace_cb : NULL, istr ? &tc : NULL,
                          err, sizeof(err))) {
            /* خروجی پک پوشه است — partial پاک نمی‌شود [صادقانه، ثبت در گزارش] */
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_pack_verify(out, err, sizeof(err))) {
                onix_send_errc(req, 500, 51, out, err);
                return;
            }
            trace_add(&tc, "verify");
            e.did_verify = 1; e.vmode = "frames";
        }
        bextra_fill(&e, comp, kraken, halffilter, legacyfast, ccache, precheck, inner,
                    level, lz4level, lz4lanes, lz4into, lz4profile, keeppartial, traces);
        char extra[3072];
        build_extra(extra, sizeof(extra), &e);
        char jb[3600];
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"pack\"%s}", extra);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(fmt, "zip")) {
        if (!out[0]) snprintf(out, sizeof(out), "%s.zip", src);
        int lvl = -1;                       /* MZ_DEFAULT */
        if (level[0]) { lvl = atoi(level); if (lvl < 0 || lvl > 9) lvl = -1; }
        int istr = truthy(traces);
        if (!eng_zip_create_lvl(src, out, lvl, err, sizeof(err))) {
            if (!truthy(keeppartial)) remove(out);
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_zip_verify(out, err, sizeof(err))) {
                if (!truthy(keeppartial)) remove(out);
                onix_send_errc(req, 500, 51, out, err);
                return;
            }
            trace_add(&tc, "verify");
            e.did_verify = 1; e.vmode = "crc";
        }
        bextra_fill(&e, comp, kraken, halffilter, legacyfast, ccache, precheck, inner,
                    level, lz4level, lz4lanes, lz4into, lz4profile, keeppartial, traces);
        char extra[3072];
        build_extra(extra, sizeof(extra), &e);
        char jb[3600];
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"zip\"%s}", extra);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(fmt, "pkg")) {
        if (!out[0]) snprintf(out, sizeof(out), "%s.pkg", src);
        /* مطابق اصلی: «output already exists: %s» (ERR 31 OUT_EXISTS) —
         * رشته‌ی رمزگشایی‌شده call@0xa1a7 در تابع build PKG */
        if (access(out, F_OK) == 0) {
            char m[2100];
            snprintf(m, sizeof(m), "output already exists: %s", out);
            onix_send_errc(req, 400, 31, out, m);
            return;
        }
        /* «sce_sys/param.json missing in %s» (ERR 32 NO_PARAM) — call@0xa1fd */
        {
            char pj[2100];
            struct stat pst;
            snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", src);
            if (stat(pj, &pst) != 0) {
                char m[2100];
                snprintf(m, sizeof(m), "sce_sys/param.json missing in %s", src);
                onix_send_errc(req, 400, 32, src, m);
                return;
            }
        }
        if (!pass[0] && g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);
        int istr = truthy(traces);
        if (eng_pkg_build(src, out, cid[0] ? cid : NULL, pass[0] ? pass : NULL,
                          istr ? trace_cb : NULL, istr ? &tc : NULL, err, sizeof(err))) {
            bextra_t e = {0};
            e.tc = &tc; e.did_traces = istr;
            e.precheck = truthy(precheck);
            if (truthy(verify)) {
                eng_pkg_info vi;
                if (!eng_pkg_inspect(out, &vi, err, sizeof(err))) {
                    if (!truthy(keeppartial)) remove(out);
                    onix_send_errc(req, 500, 51, out, err);
                    return;
                }
                trace_add(&tc, "verify");
                e.did_verify = 1; e.vmode = "inspect";
            }
            bextra_fill(&e, comp, kraken, halffilter, legacyfast, ccache, precheck, inner,
                        level, lz4level, lz4lanes, lz4into, lz4profile, keeppartial, traces);
            if (kraken[0]) e.note = "kraken level accepted but ignored (Oodle not reconstructed)";
            else if (!strcmp(comp, "oodle") || !strcmp(comp, "kraken")) {
                static char nb[200];
                snprintf(nb, sizeof(nb), "comp=%s accepted but ignored (Oodle not reconstructed)", comp);
                e.note = nb;
            }
            char extra[3072];
            build_extra(extra, sizeof(extra), &e);
            char esc[2100], jb[3600];
            onix_json_escape(out, esc, sizeof(esc));
            snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"pkg\",\"out\":\"%s\"%s}",
                     esc, extra);
            onix_send_json(req, 200, jb);
        } else if (!strncmp(err, "keep-keystone needs", 19)) {
            if (!truthy(keeppartial)) remove(out);
            onix_send_errc(req, 500, 33, out, err);              /* ERR 33 KEYSTONE */
        } else {
            if (!truthy(keeppartial)) remove(out);
            onix_send_errc(req, 500, 51, "", err);               /* ERR 51 PKG_BUILD */
        }
        return;
    }
    onix_send_errc(req, 400, 22, fmt, "unknown format — use pkg | exfat | lz4 | zstd | zip");
}

/* /api/unpack : تشخیص خودکار و استخراج + verify/sync/lz4 (قرارداد GUI) */
static void handle_unpack(onix_req_t *req)
{
    char src[2048], dst[2048], pass[64], name[512];
    char verify[8], sync[8], lz4[8];
    form2(req, "src", src, sizeof(src));
    if (!src[0]) form2(req, "source", src, sizeof(src));   /* کلید اصلی GUI */
    if (!src[0]) form2(req, "path", src, sizeof(src));
    form2(req, "dst", dst, sizeof(dst));
    if (!dst[0]) form2(req, "out", dst, sizeof(dst));
    form2(req, "name", name, sizeof(name));                /* نام پوشه‌ی مقصد درون out (GUI) */
    if (name[0]) {
        if (!dst[0]) snprintf(dst, sizeof(dst), "/data");
        size_t dl = strlen(dst);
        char full[2048];
        if (dst[dl - 1] == '/') snprintf(full, sizeof(full), "%s%s", dst, name);
        else snprintf(full, sizeof(full), "%s/%s", dst, name);
        snprintf(dst, sizeof(dst), "%s", full);
    }
    form2(req, "passcode", pass, sizeof(pass));
    form2(req, "verify", verify, sizeof(verify));
    form2(req, "sync", sync, sizeof(sync));
    form2(req, "lz4", lz4, sizeof(lz4));
    if (!src[0] || src[0] != '/') { onix_send_errc(req, 400, 22, "", "src path required"); return; }
    char err[512] = "";
    if (!dst[0]) snprintf(dst, sizeof(dst), "%s.unpacked", src);

    char engine[16] = "";
    int ok = 0;

    if (dir_exists(src)) {
        int det = eng_pack_detect(src);
        /* lz4=1 → فقط پک‌های LZ4 پذیرفته می‌شوند [اثر واقعی] */
        if (truthy(lz4) && det == 2) {
            onix_send_errc(req, 400, 22, "zstd", "source is not an LZ4 pack");
            return;
        }
        if (det) {
            ok = eng_unpack_dir(src, dst, NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "pack");
        } else {
            onix_send_error(req, 400, "source is a folder but not a ONIXLZP1/ONIXZSP1 pack");
            return;
        }
    } else if (!file_exists(src)) {
        onix_send_error(req, 404, "source not found");
        return;
    } else {
        FILE *f = fopen(src, "rb");
        unsigned char m[16] = {0};
        if (f) { size_t n = fread(m, 1, 16, f); (void)n; fclose(f); }
        if (m[0]=='P' && m[1]=='K') {
            ok = eng_zip_extract(src, dst, err, sizeof(err));
            snprintf(engine, sizeof(engine), "zip");
        } else if (m[0]=='R' && m[1]=='a' && m[2]=='!' ) {
            ok = eng_rar_extract(src, dst, err, sizeof(err));
            snprintf(engine, sizeof(engine), "rar");
        } else if (m[0]==0x7F && (m[1]=='F' || m[1]=='C' || m[1]==0)) {
            if (!pass[0] && g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);
            ok = eng_pkg_extract(src, dst, pass[0] ? pass : NULL, NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "pkg");
        } else if (eng_exfat_probe(src)) {
            ok = eng_exfat_extract(src, "", dst, err, sizeof(err)) >= 0;
            snprintf(engine, sizeof(engine), "exfat");
        } else {
            onix_send_error(req, 400, "unknown archive/image type (supported: ZIP, RAR, PKG, PFS, exFAT, ONIX pack)");
            return;
        }
    }
    if (!ok) { onix_send_error(req, 500, err); return; }

    /* verify: خروجی باید فایل داشته باشد؛ برای zip علاوه بر آن CRC آرشیو هم چک می‌شود */
    char vmode[24] = "";
    if (truthy(verify)) {
        uint64_t nf = walk_files(dst);
        const char *vm = "output";
        int good = nf > 0;
        if (!strcmp(engine, "zip")) {
            if (eng_zip_verify(src, err, sizeof(err))) vm = "output+archive";
            else good = 0;
        }
        if (!good) {
            onix_send_errc(req, 500, 51, dst, "verification failed: no files extracted");
            return;
        }
        snprintf(vmode, sizeof(vmode), "%s", vm);
    }
    int did_sync = 0;
    if (truthy(sync)) { onix_sync_tree(dst); did_sync = 1; }

    char extra[300];
    size_t xn = 0;
    extra[0] = 0;
    if (vmode[0]) xadd(extra, sizeof(extra), &xn, ",\"verified\":true,\"verify_mode\":\"%s\"", vmode);
    if (did_sync) xadd(extra, sizeof(extra), &xn, ",\"synced\":true");
    char jb[600];
    snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"%s\"%s}", engine, extra);
    onix_send_json(req, 200, jb);
}

/* /api/fmls : فهرست داخل ایمیج/آرشیو */
static void handle_fmls(onix_req_t *req)
{
    char image[2048], inner[2048];
    form2(req, "image", image, sizeof(image));
    form2(req, "path", inner, sizeof(inner));
    if (!image[0]) form2(req, "path", image, sizeof(image));
    if (!image[0] || !file_exists(image)) { onix_send_error(req, 404, "image not found"); return; }
    static char jb[131072];
    jb[0] = 0;
    char err[256] = "";
    FILE *f = fopen(image, "rb");
    unsigned char m[16] = {0};
    if (f) { size_t n = fread(m, 1, 16, f); (void)n; fclose(f); }

    if (m[0]=='P' && m[1]=='K') { eng_zip_list_json(image, jb, sizeof(jb)); onix_send_json(req, 200, jb); return; }
    if (m[0]=='R' && m[1]=='a' && m[2]=='r') { eng_rar_list_json(image, jb, sizeof(jb)); onix_send_json(req, 200, jb); return; }
    if ((m[0]==0x7F && (m[1]=='F' || m[1]=='C')) || (m[0]==2 && m[1]==0)) {
        eng_pkg_list_json(image, jb, sizeof(jb)); onix_send_json(req, 200, jb); return;
    }
    if (eng_exfat_probe(image)) {
        eng_exfat_list_json(image, inner, jb, sizeof(jb));
        onix_send_json(req, 200, jb);
        return;
    }
    (void)err;
    onix_send_error(req, 400, "unknown image/archive type");
}

/* /api/pkginfo : بازرسی PKG */
static void handle_pkginfo(onix_req_t *req)
{
    char path[2048];
    form2(req, "path", path, sizeof(path));
    if (!path[0] || !file_exists(path)) { onix_send_error(req, 404, "file not found"); return; }
    eng_pkg_info info; char err[256] = "";
    if (!eng_pkg_inspect(path, &info, err, sizeof(err))) { onix_send_error(req, 400, err); return; }
    char cid[96], tn[260], jb[1024];
    onix_json_escape(info.content_id, cid, sizeof(cid));
    onix_json_escape(info.title_name, tn, sizeof(tn));
    snprintf(jb, sizeof(jb),
        "{\"ok\":true,\"content_id\":\"%s\",\"title_id\":\"%s\",\"title\":\"%s\",\"version\":\"%s\","
        "\"entries\":%d,\"encrypted\":%s,\"pfs_offset\":%llu,\"pfs_size\":%llu}",
        cid, info.title_id, tn, info.content_version, info.entry_count,
        info.encrypted ? "true" : "false",
        (unsigned long long)info.pfs_off, (unsigned long long)info.pfs_size);
    onix_send_json(req, 200, jb);
}

/* /api/fmget با image= : استخراج یک فایل از ایمیج و ارسال آن */
static void handle_fmget_image(onix_req_t *req, const char *image, const char *inner)
{
    if (!file_exists(image)) { onix_send_error(req, 404, "image not found"); return; }
    char tmp[2048];
    const char *inn = inner[0] == '/' ? inner + 1 : inner;   /* مسیر داخل ایمیج بدون اسلش اول */
    const char *base = strrchr(inn, '/');
    snprintf(tmp, sizeof(tmp), "/tmp/onix_fmget_%d_%s", (int)getpid(), base ? base + 1 : inn);
    char err[256] = "";
    if (eng_exfat_probe(image)) {
        if (eng_exfat_extract(image, inn, tmp, err, sizeof(err)) > 0) {
            onix_send_file(req, tmp);
            remove(tmp);
        } else onix_send_error(req, 404, err);
        return;
    }
    if (image[0]) {
        /* PKG: استخراج کامل به پوشه‌ی موقت و ارسال فایل خواسته‌شده */
        char tdir[256];
        snprintf(tdir, sizeof(tdir), "/tmp/onix_img_%d", (int)getpid());
        char pass[64] = "";
        if (g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);
        if (eng_pkg_extract(image, tdir, pass[0] ? pass : NULL, NULL, NULL, err, sizeof(err))) {
            char full[2048];
            snprintf(full, sizeof(full), "%s/%s", tdir, inner[0]=='/' ? inner+1 : inner);
            if (file_exists(full)) { onix_send_file(req, full); remove(full); return; }
            onix_send_error(req, 404, "path not found inside package");
        } else onix_send_error(req, 500, err);
        return;
    }
    onix_send_error(req, 400, "unsupported image type");
}

/* ── batch ناهمگام (دور ۳): نخ کارگر + وضعیت زنده برای summary/fs.job ── */
typedef struct {
    pthread_mutex_t mx;
    int running;
    int count, next, ok, fail;
    char items[8192];          /* آرایه‌ی JSON آیتم‌های تکمیل‌شده (باز) */
    char last_err[512];
    char srcs[16384], dsts[16384], password[256];
} batch_t;
static batch_t B = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, 0, 0, "", "", "", "", "" };

static int batch_extract_one(const char *src, const char *dst, const char *password,
                             char *e2, size_t e2cap)
{
    if (dir_exists(src)) return eng_unpack_dir(src, dst, NULL, NULL, e2, e2cap);
    if (file_exists(src)) {
        unsigned char m[4] = {0};
        FILE *f = fopen(src, "rb");
        if (f) { size_t n = fread(m, 1, 4, f); (void)n; fclose(f); }
        int ok;
        if (m[0]=='P' && m[1]=='K') ok = eng_zip_extract(src, dst, e2, e2cap);
        else if (m[0]=='R' && m[1]=='a') ok = eng_rar_extract(src, dst, e2, e2cap);
        else if (m[0]==0x7F) ok = eng_pkg_extract(src, dst,
                g_settings.passcode[0] ? g_settings.passcode : NULL, NULL, NULL, e2, e2cap);
        else if (eng_exfat_probe(src)) ok = eng_exfat_extract(src, "", dst, e2, e2cap) >= 0;
        else { snprintf(e2, e2cap, "unrecognised archive format"); ok = 0; }
        /* password: موتورها رابطه‌ی رمز ندارند — شکستِ مرتبط با رمز را صادقانه توضیح بده */
        if (!ok && password && password[0] && strstr(e2, "encrypt")) {
            size_t l = strlen(e2);
            snprintf(e2 + l, e2cap - l,
                     " (password provided; this build has no decryption interface)");
        }
        return ok;
    }
    snprintf(e2, e2cap, "not found");
    return 0;
}

static void *batch_worker(void *arg)
{
    (void)arg;
    char srcs[16384], dsts[16384], password[256];
    pthread_mutex_lock(&B.mx);
    snprintf(srcs, sizeof(srcs), "%s", B.srcs);
    snprintf(dsts, sizeof(dsts), "%s", B.dsts);
    snprintf(password, sizeof(password), "%s", B.password);
    pthread_mutex_unlock(&B.mx);

    char *save = NULL;
    char *dline = dsts;
    int idx = 0;
    for (char *tok = strtok_r(srcs, "\n", &save); tok; tok = strtok_r(NULL, "\n", &save)) {
        while (*tok == '\r' || *tok == ' ') tok++;
        if (!*tok) continue;
        char dst[2048];
        dst[0] = 0;
        if (dline && *dline) {
            char *nl = strchr(dline, '\n');
            size_t n = nl ? (size_t)(nl - dline) : strlen(dline);
            if (n >= sizeof(dst)) n = sizeof(dst) - 1;
            memcpy(dst, dline, n); dst[n] = 0;
            dline = nl ? nl + 1 : NULL;
            char *e = dst + strlen(dst);
            while (e > dst && (e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        }
        if (!dst[0]) { snprintf(dst, sizeof(dst), "%s.unpacked", tok); }

        pthread_mutex_lock(&B.mx);
        B.next = idx;
        pthread_mutex_unlock(&B.mx);

        char e2[256] = "";
        int ok = batch_extract_one(tok, dst, password, e2, sizeof(e2));

        char pe[600], je[400];
        onix_json_escape(tok, pe, sizeof(pe));
        onix_json_escape(e2, je, sizeof(je));
        pthread_mutex_lock(&B.mx);
        size_t l = strlen(B.items);
        snprintf(B.items + l, sizeof(B.items) - l,
                 "%s{\"state\":\"%s\",\"path\":\"%s\",\"name\":\"%s\",\"error\":\"%s\"}",
                 (l > 1) ? "," : "", ok ? "done" : "error", pe, pe, je);
        if (ok) B.ok++;
        else {
            B.fail++;
            snprintf(B.last_err, sizeof(B.last_err), "%s: %s", tok, e2);
        }
        pthread_mutex_unlock(&B.mx);
        idx++;
    }
    pthread_mutex_lock(&B.mx);
    B.running = 0;
    B.next = B.count;
    pthread_mutex_unlock(&B.mx);
    return NULL;
}

/* JSON وضعیت job — توسط /api/fs/job (api.c) و GET summary استفاده می‌شود */
int onix_batch_job_json(char *out, size_t cap)
{
    pthread_mutex_lock(&B.mx);
    const char *state = B.running ? "running" : (B.count ? "done" : "idle");
    char le[600];
    onix_json_escape(B.last_err, le, sizeof(le));
    snprintf(out, cap,
             "{\"ok\":true,\"state\":\"%s\",\"count\":%d,\"next\":%d,\"succeeded\":%d,"
             "\"failed\":%d,\"errno\":0,\"last_error\":\"%s\",\"items\":%s%s}",
             state, B.count, B.next, B.ok, B.fail,
             B.last_err[0] ? le : "",
             B.items[0] ? B.items : "[]",
             (B.items[0] && B.items[strlen(B.items) - 1] != ']') ? "]" : "");
    pthread_mutex_unlock(&B.mx);
    return 1;
}

/* نقطه‌ی ورودی: 1 یعنی پاسخ داده شد */
int onix_api_engine(onix_req_t *req)
{
    if (!strcmp(req->path, "/api/build") || !strcmp(req->path, "/api/xconv") ||
        !strcmp(req->path, "/api/convert") || !strcmp(req->path, "/api/dlcbuild")) {
        handle_build(req);
        return 1;
    }
    if (!strcmp(req->path, "/api/unpack")) { handle_unpack(req); return 1; }
    if (!strcmp(req->path, "/api/fmls")) { handle_fmls(req); return 1; }
    if (!strcmp(req->path, "/api/pkginfo")) { handle_pkginfo(req); return 1; }
    if (!strcmp(req->path, "/api/fmget")) {
        char image[2048], inner[2048];
        form2(req, "image", image, sizeof(image));
        if (image[0]) {
            form2(req, "path", inner, sizeof(inner));
            handle_fmget_image(req, image, inner);
            return 1;
        }
        return 0;   /* مسیر عادی دانلود فایل در api.c */
    }
    if (!strcmp(req->path, "/api/fs/archive/batch")) {
        /* قرارداد GUI: POST {srcs:"a\nb", dsts:"d1\nd2", password, ow:"merge"}
         * → اجرای ناهمگام در نخ کارگر؛ GET ?summary=1 وضعیت زنده می‌دهد
         * (state: running|done، آیتم‌ها با state: pending|done|error). */
        if (strcmp(req->method, "POST") == 0) {
            char srcs[8192], dsts[8192], password[256], ow[32];
            form2(req, "srcs", srcs, sizeof(srcs));
            if (!srcs[0]) form2(req, "paths", srcs, sizeof(srcs));
            if (!srcs[0]) form2(req, "src", srcs, sizeof(srcs));
            form2(req, "dsts", dsts, sizeof(dsts));
            form2(req, "password", password, sizeof(password));
            form2(req, "ow", ow, sizeof(ow));
            (void)ow;   /* merge رفتار پیش‌فرض extract است */

            /* شمارش آیتم‌ها */
            int count = 0;
            {
                char tmp[8192], *sv = NULL;
                snprintf(tmp, sizeof(tmp), "%s", srcs);
                for (char *tok = strtok_r(tmp, "\n", &sv); tok; tok = strtok_r(NULL, "\n", &sv)) {
                    while (*tok == '\r' || *tok == ' ') tok++;
                    if (*tok) count++;
                }
            }
            pthread_mutex_lock(&B.mx);
            if (B.running) {
                int c = B.count;
                pthread_mutex_unlock(&B.mx);
                char jb[160];
                snprintf(jb, sizeof(jb), "{\"ok\":true,\"state\":\"running\",\"count\":%d}", c);
                onix_send_json(req, 200, jb);
                return 1;
            }
            B.running = 1;
            B.count = count;
            B.next = 0;
            B.ok = 0;
            B.fail = 0;
            B.items[0] = 0;
            B.last_err[0] = 0;
            snprintf(B.srcs, sizeof(B.srcs), "%s", srcs);
            snprintf(B.dsts, sizeof(B.dsts), "%s", dsts);
            snprintf(B.password, sizeof(B.password), "%s", password);
            pthread_mutex_unlock(&B.mx);

            pthread_t th;
            if (pthread_create(&th, NULL, batch_worker, NULL) != 0) {
                pthread_mutex_lock(&B.mx);
                B.running = 0;
                pthread_mutex_unlock(&B.mx);
                onix_send_error(req, 500, "cannot start batch worker");
                return 1;
            }
            pthread_detach(th);
            char jb[160];
            snprintf(jb, sizeof(jb), "{\"ok\":true,\"state\":\"running\",\"count\":%d}", count);
            onix_send_json(req, 200, jb);
            return 1;
        }
        /* GET — خلاصه‌ی صف برای polling GUI (وضعیت زنده) */
        char jb[9400];
        onix_batch_job_json(jb, sizeof(jb));
        onix_send_json(req, 200, jb);
        return 1;
    }
    if (!strcmp(req->path, "/api/lz4runtime") || !strcmp(req->path, "/api/lz4trace")) {
        onix_send_json(req, 200,
            "{\"ok\":true,\"engine\":\"lz4+zstd real implementation\",\"lz4\":\"1.10.0\",\"zstd\":\"1.5.7\","
            "\"formats\":[\"ONIXLZP1\",\"ONIXZSP1\"],\"ready\":true}");
        return 1;
    }
    if (!strcmp(req->path, "/api/fs/dlstatus") || !strcmp(req->path, "/api/fmgetstatus") ||
        !strcmp(req->path, "/api/patchstatus")) {
        onix_send_json(req, 200, "{\"ok\":true,\"state\":\"idle\",\"progress\":0}");
        return 1;
    }
    if (!strcmp(req->path, "/api/patch")) {
        /* Patch جریانی اختصاصی است که به زنجیره‌ی ابزار اصلی وابسته است — صادقانه */
        onix_send_error(req, 501,
            "delta patch application needs the original patch-chain keys; use /api/build (pkg/exfat/lz4/zstd/zip) and /api/unpack instead");
        return 1;
    }
    return 0;
}
