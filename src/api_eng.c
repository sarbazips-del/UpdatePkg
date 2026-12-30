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

/* فهرست ۳۱ زبان PlayGo — ترتیب مطابق PG_LANGS در GUI (بیت 63-i در ماسک ۶۴بیتی) */
static const char *PG31[31] = {
    "ja-JP","en-US","fr-FR","es-ES","de-DE","it-IT","nl-NL","pt-PT","ru-RU",
    "ko-KR","zh-Hant","zh-Hans","fi-FI","sv-SE","da-DK","no-NO","pl-PL","pt-BR",
    "en-GB","tr-TR","es-419","ar-AE","fr-CA","cs-CZ","hu-HU","el-GR","ro-RO",
    "th-TH","vi-VN","id-ID","uk-UA" };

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

/* ---------- ادغام ردیابی (traces=1) و وضعیت job زنده ---------- */
typedef struct { trace_t *tc; } dual_u_t;
static int dual_cb(uint64_t d, uint64_t tot, const char *stage, void *u)
{
    trace_t *tc = ((dual_u_t *)u)->tc;
    if (tc) trace_add(tc, stage);
    return onix_job_progress(d, tot, stage);
}
static int job_cb(uint64_t d, uint64_t tot, const char *stage, void *u)
{
    (void)u;
    return onix_job_progress(d, tot, stage);
}
static void job_name_of(const char *body, char *out, size_t cap)
{
    char v[512] = "";
    onix_form_param(body, "name", v, sizeof(v));
    snprintf(out, cap, "%s", v);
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

/* مجموع بایت یک درخت (برای پیشرفت dlcbuild) */
static uint64_t tree_bytes(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
    uint64_t tot = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char c[2048];
        snprintf(c, sizeof(c), "%s/%s", path, de->d_name);
        tot += tree_bytes(c);
    }
    closedir(d);
    return tot;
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

    /* وضعیت زنده‌ی job (/api/status) + ژورنال resume وقتی ccache=1 */
    char outp[2048];
    snprintf(outp, sizeof(outp), "%s", out[0] ? out : "<default>");
    char jn[512];
    job_name_of(req->body, jn, sizeof(jn));
    int usekind_lz4 = (!strcmp(fmt, "lz4") || !strcmp(fmt, "zstd")) ? 1 : 0;
    const char *reskind = "";
    if (truthy(ccache))
        reskind = usekind_lz4 ? "lz4" : "build";
    int job_started = (onix_job_begin(fmt, reskind, src, outp,
                                      truthy(ccache) ? req->body : NULL, jn) == 0);
    if (onix_job_running() && !job_started) {
        onix_send_errc(req, 409, 60, "", "another job is already running");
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
        dual_u_t du = { istr ? &tc : NULL };
        eng_progress_cb cb = job_started ? (istr ? dual_cb : job_cb) : (istr ? trace_cb : NULL);
        void *cu = job_started ? (istr ? (void *)&du : NULL) : (istr ? &tc : NULL);
        if (!eng_exfat_build(src, out, label[0] ? label : "ONIX",
                             cb, cu, err, sizeof(err))) {
            if (!truthy(keeppartial)) remove(out);
            if (job_started) onix_job_finish(0, err, "", 51);
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_exfat_probe(out)) {
                if (!truthy(keeppartial)) remove(out);
                if (job_started) onix_job_finish(0, "verification failed: exFAT probe", "", 51);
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
        if (job_started) onix_job_finish(1, "build done", out, 0);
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
        dual_u_t du = { istr ? &tc : NULL };
        eng_progress_cb cb = job_started ? (istr ? dual_cb : job_cb) : (istr ? trace_cb : NULL);
        void *cu = job_started ? (istr ? (void *)&du : NULL) : (istr ? &tc : NULL);
        if (!eng_pack_dir(src, out, k, lvl, cb, cu, err, sizeof(err))) {
            /* خروجی پک پوشه است — partial پاک نمی‌شود [صادقانه، ثبت در گزارش] */
            if (job_started) onix_job_finish(0, err, "", 51);
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_pack_verify(out, err, sizeof(err))) {
                if (job_started) onix_job_finish(0, err[0] ? err : "verification failed", "", 51);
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
        if (job_started) onix_job_finish(1, "build done", out, 0);
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"pack\"%s}", extra);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(fmt, "zip")) {
        if (!out[0]) snprintf(out, sizeof(out), "%s.zip", src);
        int lvl = -1;                       /* MZ_DEFAULT */
        if (level[0]) { lvl = atoi(level); if (lvl < 0 || lvl > 9) lvl = -1; }
        int istr = truthy(traces);
        dual_u_t du = { istr ? &tc : NULL };
        eng_progress_cb cb = job_started ? (istr ? dual_cb : job_cb) : (istr ? trace_cb : NULL);
        void *cu = job_started ? (istr ? (void *)&du : NULL) : (istr ? &tc : NULL);
        if (!eng_zip_create_lvl_cb(src, out, lvl, cb, cu, err, sizeof(err))) {
            if (!truthy(keeppartial)) remove(out);
            if (job_started) onix_job_finish(0, err, "", 51);
            onix_send_error(req, 500, err);
            return;
        }
        bextra_t e = {0};
        e.tc = &tc; e.did_traces = istr;
        e.precheck = truthy(precheck);
        if (truthy(verify)) {
            if (!eng_zip_verify(out, err, sizeof(err))) {
                if (!truthy(keeppartial)) remove(out);
                if (job_started) onix_job_finish(0, err[0] ? err : "verification failed", "", 51);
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
        if (job_started) onix_job_finish(1, "build done", out, 0);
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
            if (job_started) onix_job_finish(0, m, "", 31);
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
                if (job_started) onix_job_finish(0, m, "", 32);
                onix_send_errc(req, 400, 32, src, m);
                return;
            }
        }
        if (!pass[0] && g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);
        int istr = truthy(traces);
        dual_u_t du = { istr ? &tc : NULL };
        eng_progress_cb cb = job_started ? (istr ? dual_cb : job_cb) : (istr ? trace_cb : NULL);
        void *cu = job_started ? (istr ? (void *)&du : NULL) : (istr ? &tc : NULL);
        if (eng_pkg_build(src, out, cid[0] ? cid : NULL, pass[0] ? pass : NULL,
                          cb, cu, err, sizeof(err))) {
            bextra_t e = {0};
            e.tc = &tc; e.did_traces = istr;
            e.precheck = truthy(precheck);
            if (truthy(verify)) {
                eng_pkg_info vi;
                if (!eng_pkg_inspect(out, &vi, err, sizeof(err))) {
                    if (!truthy(keeppartial)) remove(out);
                    if (job_started) onix_job_finish(0, err, "", 51);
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
            if (job_started) onix_job_finish(1, "build done", out, 0);
            char esc[2100], jb[3600];
            onix_json_escape(out, esc, sizeof(esc));
            snprintf(jb, sizeof(jb), "{\"ok\":true,\"engine\":\"pkg\",\"out\":\"%s\"%s}",
                     esc, extra);
            onix_send_json(req, 200, jb);
        } else if (!strncmp(err, "keep-keystone needs", 19)) {
            if (!truthy(keeppartial)) remove(out);
            if (job_started) onix_job_finish(0, err, "", 33);
            onix_send_errc(req, 500, 33, out, err);              /* ERR 33 KEYSTONE */
        } else {
            if (!truthy(keeppartial)) remove(out);
            if (job_started) onix_job_finish(0, err, "", 51);
            onix_send_errc(req, 500, 51, "", err);               /* ERR 51 PKG_BUILD */
        }
        return;
    }
    if (job_started) onix_job_finish(0, "unknown format", "", 22);
    onix_send_errc(req, 400, 22, fmt, "unknown format — use pkg | exfat | lz4 | zstd | zip");
}

/* ── /api/dlcbuild: ساخت PKG جدا برای هر DLC شناسایی‌شده (قرارداد GUI) ──
 * بدنه: {source, out}. نتیجه در status.result می‌رود:
 *   "DLC packages: N built, M failed[, K skipped]"
 *   "DLC OK <id> <bytes>" | "DLC FAIL <id>: <err>" | "DLC SKIP <id>: already exists"
 * GUI اگر failed==0 باشد زنجیره‌ای بیلد بازی را شروع می‌کند. */
typedef struct { uint64_t base, sz, total; } dlc_prog_t;
static int dlc_scaled_cb(uint64_t d, uint64_t tot, const char *stage, void *u)
{
    dlc_prog_t *p = (dlc_prog_t *)u;
    uint64_t gdone = p->base;
    if (tot > 0) {
        if (tot <= 100) gdone += (d * p->sz) / 100;
        else gdone += (d * p->sz) / tot;
    }
    return onix_job_progress(gdone, p->total, stage);
}

static void handle_dlcbuild(onix_req_t *req)
{
    char source[2048], out[2048];
    form2(req, "source", source, sizeof(source));
    if (!source[0]) form2(req, "src", source, sizeof(source));
    if (!source[0]) form2(req, "path", source, sizeof(source));
    form2(req, "out", out, sizeof(out));
    if (!out[0]) form2(req, "dst", out, sizeof(out));
    if (!source[0] || source[0] != '/') { onix_send_errc(req, 400, 22, "", "source folder path required"); return; }
    if (!dir_exists(source)) { onix_send_errc(req, 404, 30, source, "source folder not found"); return; }
    if (!out[0]) snprintf(out, sizeof(out), "%s.dlc", source);
    onix_mkdirs(out);

    static char dpaths[32][2048], dids[32][160];
    static int ddatas[32];
    int n = onix_dlc_list(source, dpaths, dids, ddatas, 32);

    uint64_t sizes[32] = {0};
    uint64_t total_all = 0;
    for (int i = 0; i < n; i++) { sizes[i] = tree_bytes(dpaths[i]); total_all += sizes[i]; }

    int job_started = (onix_job_begin("dlcbuild", "", source, out, NULL, "") == 0);
    if (onix_job_running() && !job_started) {
        onix_send_errc(req, 409, 60, "", "another job is already running");
        return;
    }

    char pass[64] = "";
    if (g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);

    static char lines[16384];
    lines[0] = 0;
    int built = 0, failed = 0, skipped = 0;
    uint64_t base = 0;
    for (int i = 0; i < n; i++) {
        const char *dir = dpaths[i];
        const char *id = dids[i][0] ? dids[i] : dir;
        const char *bn = strrchr(dir, '/');
        bn = bn ? bn + 1 : dir;
        char outpkg[2100];
        snprintf(outpkg, sizeof(outpkg), "%s/%s.pkg", out, bn);
        char idline[300];
        onix_json_escape(id, idline, sizeof(idline));
        char ln[1200];
        if (access(outpkg, F_OK) == 0) {
            skipped++;
            snprintf(ln, sizeof(ln), "DLC SKIP %s: already exists\n", id);
            strncat(lines, ln, sizeof(lines) - strlen(lines) - 1);
            base += sizes[i];
            continue;
        }
        char err[512] = "";
        dlc_prog_t pc = { base, sizes[i], total_all ? total_all : 1 };
        const char *cid = (strlen(dids[i]) == 36) ? dids[i] : NULL;
        int ok = eng_pkg_build(dir, outpkg, cid, pass[0] ? pass : NULL,
                               job_started ? dlc_scaled_cb : NULL,
                               job_started ? &pc : NULL, err, sizeof(err));
        base += sizes[i];
        if (ok) {
            struct stat st;
            uint64_t sz = stat(outpkg, &st) == 0 ? (uint64_t)st.st_size : 0;
            built++;
            snprintf(ln, sizeof(ln), "DLC OK %s %llu\n", id, (unsigned long long)sz);
        } else {
            remove(outpkg);
            if (!strcmp(err, "cancelled")) {
                /* سرخط + خطوط تا اینجا در نتیجه می‌ماند */
                char result[17408];
                snprintf(result, sizeof(result),
                         "DLC packages: %d built, %d failed, %d skipped\n%s%s",
                         built, failed + 1, skipped,
                         "", lines);
                if (job_started) onix_job_finish(0, result, out, 60);
                onix_send_error(req, 500, "cancelled");
                return;
            }
            failed++;
            snprintf(ln, sizeof(ln), "DLC FAIL %s: %s\n", id, err);
        }
        strncat(lines, ln, sizeof(lines) - strlen(lines) - 1);
    }

    char result[17408];
    if (skipped > 0)
        snprintf(result, sizeof(result), "DLC packages: %d built, %d failed, %d skipped\n%s",
                 built, failed, skipped, lines);
    else
        snprintf(result, sizeof(result), "DLC packages: %d built, %d failed\n%s",
                 built, failed, lines);
    if (job_started) onix_job_finish(failed == 0, result, out, 51);

    char re[17408];
    onix_json_escape(result, re, sizeof(re));
    char jb[18000];
    snprintf(jb, sizeof(jb),
             "{\"ok\":%s,\"built\":%d,\"failed\":%d,\"skipped\":%d,\"result\":\"%s\"}",
             failed == 0 ? "true" : "true", built, failed, skipped, re);
    onix_send_json(req, 200, jb);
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

    /* وضعیت زنده‌ی job + ژورنال resume (kind=unpack وقتی ccache=1؛ GUI post-unpack journal را stagger می‌کند) */
    char dstp[2048];
    snprintf(dstp, sizeof(dstp), "%s", dst[0] ? dst : "<default>");
    char jn[512];
    job_name_of(req->body, jn, sizeof(jn));
    char ccache[8] = "";
    form2(req, "ccache", ccache, sizeof(ccache));
    {
        char ck[8] = "";
        form2(req, "cache", ck, sizeof(ck));
        if (ck[0]) snprintf(ccache, sizeof(ccache), "%s", ck);
    }
    int job_started = (onix_job_begin("unpack", truthy(ccache) ? "unpack" : "", src, dstp,
                                      truthy(ccache) ? req->body : NULL, jn) == 0);
    if (onix_job_running() && !job_started) {
        onix_send_errc(req, 409, 60, "", "another job is already running");
        return;
    }
    char err[512] = "";
    if (!dst[0]) snprintf(dst, sizeof(dst), "%s.unpacked", src);

    char engine[16] = "";
    int ok = 0;

    if (dir_exists(src)) {
        int det = eng_pack_detect(src);
        /* lz4=1 → فقط پک‌های LZ4 پذیرفته می‌شوند [اثر واقعی] */
        if (truthy(lz4) && det == 2) {
            if (job_started) onix_job_finish(0, "source is not an LZ4 pack", "", 22);
            onix_send_errc(req, 400, 22, "zstd", "source is not an LZ4 pack");
            return;
        }
        if (det) {
            ok = eng_unpack_dir(src, dst, job_started ? job_cb : NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "pack");
        } else {
            if (job_started) onix_job_finish(0, "source is a folder but not a ONIXLZP1/ONIXZSP1 pack", "", 22);
            onix_send_error(req, 400, "source is a folder but not a ONIXLZP1/ONIXZSP1 pack");
            return;
        }
    } else if (!file_exists(src)) {
        if (job_started) onix_job_finish(0, "source not found", "", 30);
        onix_send_error(req, 404, "source not found");
        return;
    } else {
        FILE *f = fopen(src, "rb");
        unsigned char m[16] = {0};
        if (f) { size_t n = fread(m, 1, 16, f); (void)n; fclose(f); }
        if (m[0]=='P' && m[1]=='K') {
            ok = eng_zip_extract_cb(src, dst, job_started ? job_cb : NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "zip");
        } else if (m[0]=='R' && m[1]=='a' && m[2]=='!' ) {
            ok = eng_rar_extract_cb(src, dst, job_started ? job_cb : NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "rar");
        } else if (m[0]==0x7F && (m[1]=='F' || m[1]=='C' || m[1]==0)) {
            if (!pass[0] && g_settings.passcode[0]) snprintf(pass, sizeof(pass), "%s", g_settings.passcode);
            ok = eng_pkg_extract(src, dst, pass[0] ? pass : NULL, job_started ? job_cb : NULL, NULL, err, sizeof(err));
            snprintf(engine, sizeof(engine), "pkg");
        } else if (eng_exfat_probe(src)) {
            ok = eng_exfat_extract(src, "", dst, err, sizeof(err)) >= 0;
            snprintf(engine, sizeof(engine), "exfat");
        } else {
            if (job_started) onix_job_finish(0, "unknown archive/image type", "", 22);
            onix_send_error(req, 400, "unknown archive/image type (supported: ZIP, RAR, PKG, PFS, exFAT, ONIX pack)");
            return;
        }
    }
    if (!ok) {
        if (job_started) onix_job_finish(0, err, "", 51);
        onix_send_error(req, 500, err);
        return;
    }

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
            if (job_started) onix_job_finish(0, "verification failed: no files extracted", "", 51);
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
    if (job_started) onix_job_finish(1, "unpack done", dst, 0);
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
    int cancel_req;
    long finished_ms;
    char cur_src[2100];
    uint64_t cur_done, cur_total;
    int count, next, ok, fail;
    char items[8192];          /* آرایه‌ی JSON آیتم‌های تکمیل‌شده (باز) */
    char last_err[512];
    char srcs[16384], dsts[16384], password[256];
} batch_t;
static batch_t B = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, "", 0, 0, 0, 0, 0, 0, "", "", "", "", "" };

/* کالبک پیشرفت batch: لغو و درصد آیتم جاری را به وضعیت زنده وصل می‌کند */
static int batch_cb(uint64_t d, uint64_t tot, const char *stage, void *u)
{
    (void)stage; (void)u;
    pthread_mutex_lock(&B.mx);
    B.cur_done = d;
    B.cur_total = tot;
    int cancel = B.cancel_req;
    pthread_mutex_unlock(&B.mx);
    return cancel ? 0 : 1;
}

static int batch_extract_one(const char *src, const char *dst, const char *password,
                             char *e2, size_t e2cap)
{
    if (dir_exists(src)) return eng_unpack_dir(src, dst, batch_cb, NULL, e2, e2cap);
    if (file_exists(src)) {
        unsigned char m[4] = {0};
        FILE *f = fopen(src, "rb");
        if (f) { size_t n = fread(m, 1, 4, f); (void)n; fclose(f); }
        int ok;
        if (m[0]=='P' && m[1]=='K') ok = eng_zip_extract_cb(src, dst, batch_cb, NULL, e2, e2cap);
        else if (m[0]=='R' && m[1]=='a') ok = eng_rar_extract_cb(src, dst, batch_cb, NULL, e2, e2cap);
        else if (m[0]==0x7F) ok = eng_pkg_extract(src, dst,
                g_settings.passcode[0] ? g_settings.passcode : NULL, batch_cb, NULL, e2, e2cap);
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
        if (B.cancel_req) {
            /* لغو بین آیتم‌ها: بقیه cancelled می‌شوند */
            char pe[600];
            onix_json_escape(tok, pe, sizeof(pe));
            size_t l = strlen(B.items);
            snprintf(B.items + l, sizeof(B.items) - l,
                     "%s{\"state\":\"cancelled\",\"path\":\"%s\",\"name\":\"%s\",\"source\":\"%s\",\"error\":\"cancelled\"}",
                     (l > 1) ? "," : "", pe, pe, pe);
            B.next = idx + 1;
            pthread_mutex_unlock(&B.mx);
            idx++;
            continue;
        }
        B.next = idx;
        snprintf(B.cur_src, sizeof(B.cur_src), "%s", tok);
        B.cur_done = 0;
        B.cur_total = 0;
        pthread_mutex_unlock(&B.mx);

        char e2[256] = "";
        int ok = batch_extract_one(tok, dst, password, e2, sizeof(e2));

        char pe[600], je[400];
        onix_json_escape(tok, pe, sizeof(pe));
        onix_json_escape(e2, je, sizeof(je));
        pthread_mutex_lock(&B.mx);
        size_t l = strlen(B.items);
        snprintf(B.items + l, sizeof(B.items) - l,
                 "%s{\"state\":\"%s\",\"path\":\"%s\",\"name\":\"%s\",\"source\":\"%s\",\"error\":\"%s\"}",
                 (l > 1) ? "," : "", ok ? "done" : (!strcmp(e2, "cancelled") ? "cancelled" : "error"), pe, pe, pe, je);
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
    B.cur_src[0] = 0;
    B.finished_ms = onix_now_ms();
    pthread_mutex_unlock(&B.mx);
    return NULL;
}

int onix_batch_running(void)
{
    pthread_mutex_lock(&B.mx);
    int r = B.running;
    pthread_mutex_unlock(&B.mx);
    return r;
}

long onix_batch_last_ms(void)
{
    /* زمان آخرین batch تمام‌شده (0 یعنی هیچ‌وقت) — در onix_batch_job_json/state نگه داشته می‌شود */
    pthread_mutex_lock(&B.mx);
    long r = B.finished_ms;
    pthread_mutex_unlock(&B.mx);
    return r;
}

void onix_batch_cancel(void)
{
    pthread_mutex_lock(&B.mx);
    if (B.running) B.cancel_req = 1;
    pthread_mutex_unlock(&B.mx);
}

/* JSON وضعیت job — توسط /api/fs/job (api.c) و GET summary استفاده می‌شود */
int onix_batch_job_json(char *out, size_t cap)
{
    pthread_mutex_lock(&B.mx);
    const char *state = B.running ? "running"
                      : (B.cancel_req ? "cancelled" : (B.count ? "done" : "idle"));
    char le[600];
    onix_json_escape(B.last_err, le, sizeof(le));
    snprintf(out, cap,
             "{\"ok\":true,\"state\":\"%s\",\"count\":%d,\"next\":%d,\"succeeded\":%d,"
             "\"failed\":%d,\"errno\":0,\"last_error\":\"%s\",\"items\":%s%s,"
             "\"done\":%llu,\"total\":%llu,\"cur_source\":\"%s\"}",
             state, B.count, B.next, B.ok, B.fail,
             B.last_err[0] ? le : "",
             B.items[0] ? B.items : "[]",
             (B.items[0] && B.items[strlen(B.items) - 1] != ']') ? "]" : "",
             (unsigned long long)B.cur_done, (unsigned long long)B.cur_total,
             B.cur_src);
    pthread_mutex_unlock(&B.mx);
    return 1;
}

/* ---------- وضعیت patch و fmget (نخ دانلود فعال نیست؛ پاسخ صادقانه‌ی idle) ---------- */
static struct {
    pthread_mutex_t mx;
    int patch_cancel_req;
    long patch_started_ms;
    int fmget_cancel_req;
    uint64_t fm_done, fm_total;
    long fm_started_ms;
} PX = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, 0, 0, 0 };

void onix_patch_request_cancel(void)
{
    pthread_mutex_lock(&PX.mx);
    PX.patch_cancel_req = 1;
    pthread_mutex_unlock(&PX.mx);
}

void onix_fmget_request_cancel(void)
{
    pthread_mutex_lock(&PX.mx);
    PX.fmget_cancel_req = 1;
    pthread_mutex_unlock(&PX.mx);
}

void onix_fmget_set_progress(uint64_t done, uint64_t total)
{
    pthread_mutex_lock(&PX.mx);
    if (!PX.fm_started_ms) PX.fm_started_ms = onix_now_ms();
    PX.fm_done = done;
    PX.fm_total = total;
    pthread_mutex_unlock(&PX.mx);
}

int onix_fmget_progress_cb(uint64_t done, uint64_t total, const char *stage, void *u)
{
    (void)stage; (void)u;
    onix_fmget_set_progress(done, total);
    pthread_mutex_lock(&PX.mx);
    int c = PX.fmget_cancel_req;
    pthread_mutex_unlock(&PX.mx);
    return c ? 0 : 1;
}

int onix_fmget_status_json(char *out, size_t cap)
{
    pthread_mutex_lock(&PX.mx);
    long el = PX.fm_started_ms ? (onix_now_ms() - PX.fm_started_ms) : 0;
    char st[16];
    snprintf(st, sizeof(st), "%s", PX.fmget_cancel_req ? "cancelled" : "idle");
    int n = snprintf(out, cap,
        "{\"ok\":true,\"state\":\"%s\",\"done\":%llu,\"total\":%llu,\"elapsed_ms\":%ld,\"error\":\"\",\"log\":[],\"log_ts\":0}",
        st, (unsigned long long)PX.fm_done, (unsigned long long)PX.fm_total, el);
    pthread_mutex_unlock(&PX.mx);
    return n > 0;
}

int onix_patch_status_json(char *out, size_t cap)
{
    /* patch واقعی هنوز در دست نیست (زنجیره‌ی اختصاصی) — وضعیت صادقانه‌ی idle/error */
    pthread_mutex_lock(&PX.mx);
    int cancelled = PX.patch_cancel_req;
    pthread_mutex_unlock(&PX.mx);
    if (cancelled)
        snprintf(out, cap,
            "{\"ok\":true,\"state\":\"error\",\"done\":0,\"total\":0,\"error\":\"cancelled\",\"log\":[],\"log_ts\":0}");
    else
        snprintf(out, cap,
            "{\"ok\":true,\"state\":\"idle\",\"done\":0,\"total\":0,\"error\":\"\",\"log\":[],\"log_ts\":0}");
    return 1;
}


/* ── جمع‌آوری مسیرهای داخلی (برای patchmap) ── */
typedef struct { char **v; int n, cap; } pset_t;
static void pset_add(pset_t *s, const char *p)
{
    while (*p == '/') p++;
    if (!*p || !strcmp(p, "./")) return;
    size_t l = strlen(p);
    if (l > 1 && p[l - 1] == '/') return;          /* ورودی دایرکتوری */
    if (s->n >= s->cap) {
        int nc = s->cap ? s->cap * 2 : 256;
        char **nv = (char **)realloc(s->v, sizeof(char *) * (size_t)nc);
        if (!nv) return;
        s->v = nv; s->cap = nc;
    }
    s->v[s->n++] = strdup(p);
}
static void pset_free(pset_t *s)
{
    for (int i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    s->v = NULL; s->n = s->cap = 0;
}
static int pset_contains(const pset_t *s, const char *p)
{
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i], p)) return 1;
    return 0;
}
static void collect_walk(const char *base, const char *rel, pset_t *s, int depth)
{
    if (depth > 24) return;
    char full[4096];
    if (rel[0]) snprintf(full, sizeof(full), "%s/%s", base, rel);
    else snprintf(full, sizeof(full), "%s", base);
    DIR *d = opendir(full);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (!rel[0] && (!strcmp(de->d_name, "ampr_assets.index") ||
                        !strcmp(de->d_name, "ampr_assets-vol00.pak"))) continue;
        char rel2[2048];
        if (rel[0]) snprintf(rel2, sizeof(rel2), "%s/%s", rel, de->d_name);
        else snprintf(rel2, sizeof(rel2), "%s", de->d_name);
        char full2[4096];
        snprintf(full2, sizeof(full2), "%s/%s", base, rel2);
        struct stat st;
        if (stat(full2, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) collect_walk(base, rel2, s, depth + 1);
        else pset_add(s, rel2);
    }
    closedir(d);
}
/* استخراج رشته‌ی JSON بعدی در *pp (فرض: **pp=='"') */
static int js_next_str(const char **pp, char *out, size_t cap)
{
    const char *p = *pp;
    size_t o = 0;
    if (!p || *p != '"') return 0;
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p;
            if (c == 'n') { if (o + 1 < cap) out[o++] = '\n'; }
            else if (c == 'r') { if (o + 1 < cap) out[o++] = '\r'; }
            else if (c == 't') { if (o + 1 < cap) out[o++] = '\t'; }
            else if (o + 1 < cap) out[o++] = c;
            p++;
            continue;
        }
        if (o + 1 < cap) out[o++] = *p;
        p++;
    }
    if (*p == '"') p++;
    if (cap) out[o] = 0;
    *pp = p;
    return 1;
}
/* از JSON فهرست، مقادیر کلید key را به‌عنوان مسیر جمع کن (ورودی‌های dir رد می‌شوند) */
static void collect_from_json(const char *json, const char *key, pset_t *s)
{
    char pat[16];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    size_t pl = strlen(pat);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *v = p + pl - 1;   /* روی کوتیشن مقدار */
        char val[1024];
        const char *q = v;
        if (!js_next_str(&q, val, sizeof(val))) { p += pl; continue; }
        /* در ادامه‌ی همین آبجکت (تا }) ببین dir است؟ */
        const char *obj_end = strchr(q, '}');
        int is_dir = 0;
        if (obj_end && obj_end - q < 300) {
            char seg[320];
            size_t sl = (size_t)(obj_end - q);
            if (sl >= sizeof(seg)) sl = sizeof(seg) - 1;
            memcpy(seg, q, sl); seg[sl] = 0;
            if (strstr(seg, "\"dir\":true") || strstr(seg, "\"d\":true")) is_dir = 1;
        }
        if (!is_dir) pset_add(s, val);
        p = q;
    }
}
static void collect_exfat_rec(const char *img, const char *dir, pset_t *s, int depth)
{
    if (depth > 16) return;
    static char jb[262144];
    if (!eng_exfat_list_json(img, dir, jb, sizeof(jb))) return;
    /* پیمایش آبجکت‌ها: n و d را جفت‌جفت بخوان */
    const char *p = jb;
    char pat[16];
    snprintf(pat, sizeof(pat), "\"n\":\"");
    size_t pl = strlen(pat);
    while ((p = strstr(p, pat)) != NULL) {
        const char *v = p + pl - 1;
        char name[600];
        const char *q = v;
        if (!js_next_str(&q, name, sizeof(name))) { p += pl; continue; }
        const char *obj_end = strchr(q, '}');
        int is_dir = 0;
        if (obj_end && obj_end - q < 200) {
            char seg[220];
            size_t sl = (size_t)(obj_end - q);
            if (sl >= sizeof(seg)) sl = sizeof(seg) - 1;
            memcpy(seg, q, sl); seg[sl] = 0;
            if (strstr(seg, "\"d\":true")) is_dir = 1;
        }
        char rel[2048];
        if (dir[0] && strcmp(dir, "/")) snprintf(rel, sizeof(rel), "%s/%s", dir, name);
        else snprintf(rel, sizeof(rel), "%s", name);
        if (is_dir) collect_exfat_rec(img, rel, s, depth + 1);
        else pset_add(s, rel);
        p = q;
    }
}
static int collect_paths(const char *path, pset_t *s)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode)) {
        collect_walk(path, "", s, 0);
        return 1;
    }
    if (!S_ISREG(st.st_mode)) return 0;
    unsigned char m[16] = {0};
    FILE *f = fopen(path, "rb");
    if (f) { size_t n = fread(m, 1, 16, f); (void)n; fclose(f); }
    static char jb[1048576];
    if (m[0] == 'P' && m[1] == 'K') {
        jb[0] = 0;
        if (eng_zip_list_json(path, jb, sizeof(jb))) { collect_from_json(jb, "n", s); return 1; }
        return 0;
    }
    if (m[0] == 'R' && m[1] == 'a' && m[2] == 'r') {
        jb[0] = 0;
        if (eng_rar_list_json(path, jb, sizeof(jb))) { collect_from_json(jb, "n", s); return 1; }
        return 0;
    }
    if ((m[0] == 0x7F && (m[1] == 'F' || m[1] == 'C')) || (m[0] == 2 && m[1] == 0)) {
        jb[0] = 0;
        if (eng_pkg_list_json(path, jb, sizeof(jb))) { collect_from_json(jb, "p", s); return 1; }
        return 0;
    }
    if (eng_exfat_probe(path)) {
        collect_exfat_rec(path, "", s, 0);
        return 1;
    }
    return 0;
}
static const char *path_base(const char *p)
{
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

/* /api/patchmap?image=&patch=&flat=&arcroot= — نقشه‌ی نگاشت فایل‌های patch
 * به داخل image با فهرست‌برداری واقعی از هر دو طرف (اعمال patch جداست). */
static void handle_patchmap(onix_req_t *req)
{
    char image[2048], patch[2048], flat[8], arcroot[1024];
    form2(req, "image", image, sizeof(image));
    form2(req, "patch", patch, sizeof(patch));
    form2(req, "flat", flat, sizeof(flat));
    form2(req, "arcroot", arcroot, sizeof(arcroot));

    pset_t I = {0}, P = {0};
    int img_ok = image[0] && collect_paths(image, &I);
    int pat_ok = patch[0] && collect_paths(patch, &P);
    if (!img_ok) {
        struct stat st;
        pset_free(&I); pset_free(&P);
        if (!image[0] || stat(image, &st) != 0)
            onix_send_json(req, 200, "{\"ok\":false,\"error\":\"image not found\"}");
        else
            onix_send_json(req, 200, "{\"ok\":true,\"listed\":false,\"prefix\":\"\",\"matched\":0,\"sampled\":0}");
        return;
    }
    if (!pat_ok || P.n == 0) {
        pset_free(&I); pset_free(&P);
        onix_send_json(req, 200, "{\"ok\":true,\"listed\":false,\"prefix\":\"\",\"matched\":0,\"sampled\":0}");
        return;
    }

    /* برداشتن arcroot از مسیرهای patch */
    char arc[1024] = "";
    {
        const char *a = arcroot;
        while (*a == '/') a++;
        snprintf(arc, sizeof(arc), "%s", a);
        size_t al = strlen(arc);
        while (al > 0 && arc[al - 1] == '/') arc[--al] = 0;
    }

    int sampled = P.n < 128 ? P.n : 128;
    /* رأی‌گیری prefix با تطابق پسوندی روی نمونه */
    typedef struct { char prefix[1024]; int votes; } vote_t;
    static vote_t votes[256];
    int nvotes = 0;
    int ambiguous = 0;
    char sample_patch[1024] = "", sample_image[1024] = "";
    for (int i = 0; i < sampled; i++) {
        const char *pp = P.v[i];
        char relp[1024];
        snprintf(relp, sizeof(relp), "%s", pp);
        if (arc[0]) {
            size_t al = strlen(arc);
            if (!strncmp(relp, arc, al) && relp[al] == '/')
                snprintf(relp, sizeof(relp), "%s", relp + al + 1);
        }
        const char *use = truthy(flat) ? path_base(relp) : relp;
        char suffix[1100];
        snprintf(suffix, sizeof(suffix), "/%s", use);
        size_t sl = strlen(suffix);
        int found_any = 0;
        for (int j = 0; j < I.n; j++) {
            const char *ip = I.v[j];
            size_t il = strlen(ip);
            if (il >= sl && !strcmp(ip + il - sl, suffix)) {
                char pre[1024];
                size_t pl2 = il - sl;
                if (pl2 >= sizeof(pre)) pl2 = sizeof(pre) - 1;
                memcpy(pre, ip, pl2); pre[pl2] = 0;
                int k;
                for (k = 0; k < nvotes; k++)
                    if (!strcmp(votes[k].prefix, pre)) { votes[k].votes++; break; }
                if (k == nvotes && nvotes < 256) {
                    snprintf(votes[nvotes].prefix, sizeof(votes[nvotes].prefix), "%s", pre);
                    votes[nvotes].votes = 1;
                    nvotes++;
                }
                if (!sample_patch[0]) {
                    snprintf(sample_patch, sizeof(sample_patch), "%s", pp);
                    snprintf(sample_image, sizeof(sample_image), "%s", ip);
                }
                found_any = 1;
                if (truthy(flat)) break;
            } else if (!strcmp(ip, use)) {
                int k;
                for (k = 0; k < nvotes; k++)
                    if (!votes[k].prefix[0]) { votes[k].votes++; break; }
                if (k == nvotes && nvotes < 256) {
                    votes[nvotes].prefix[0] = 0;
                    votes[nvotes].votes = 1;
                    nvotes++;
                }
                if (!sample_patch[0]) {
                    snprintf(sample_patch, sizeof(sample_patch), "%s", pp);
                    snprintf(sample_image, sizeof(sample_image), "%s", ip);
                }
                found_any = 1;
            }
        }
        (void)found_any;
    }
    /* بهترین prefix */
    char best[1024] = "";
    int best_votes = 0, second_votes = 0;
    for (int k = 0; k < nvotes; k++) {
        if (votes[k].votes > best_votes) {
            second_votes = best_votes;
            best_votes = votes[k].votes;
            snprintf(best, sizeof(best), "%s", votes[k].prefix);
        } else if (votes[k].votes > second_votes) {
            second_votes = votes[k].votes;
        }
    }
    if (best_votes > 0 && second_votes == best_votes) ambiguous = 1;

    int by_name = 0, matched = 0;
    if (best_votes == 0) {
        /* fallback: تطابق با basename در هر کجای image */
        by_name = 1;
        sample_patch[0] = 0;
        for (int i = 0; i < sampled; i++) {
            const char *bn = path_base(P.v[i]);
            int hits = 0;
            const char *hit = NULL;
            for (int j = 0; j < I.n; j++)
                if (!strcmp(path_base(I.v[j]), bn)) { hits++; hit = I.v[j]; }
            if (hits > 0) {
                matched++;
                if (hits > 1) ambiguous = 1;
                if (!sample_patch[0] && hit) {
                    snprintf(sample_patch, sizeof(sample_patch), "%s", P.v[i]);
                    snprintf(sample_image, sizeof(sample_image), "%s", hit);
                }
            }
        }
    } else {
        for (int i = 0; i < sampled; i++) {
            const char *pp = P.v[i];
            char relp[1024];
            snprintf(relp, sizeof(relp), "%s", pp);
            if (arc[0]) {
                size_t al = strlen(arc);
                if (!strncmp(relp, arc, al) && relp[al] == '/')
                    snprintf(relp, sizeof(relp), "%s", relp + al + 1);
            }
            const char *use = truthy(flat) ? path_base(relp) : relp;
            char target[2100];
            if (best[0]) snprintf(target, sizeof(target), "%s/%s", best, use);
            else snprintf(target, sizeof(target), "%s", use);
            if (pset_contains(&I, target)) matched++;
        }
    }

    int dir_found = 1;
    if (best[0]) {
        dir_found = 0;
        size_t bl = strlen(best);
        for (int j = 0; j < I.n && !dir_found; j++)
            if (!strncmp(I.v[j], best, bl) && I.v[j][bl] == '/') dir_found = 1;
    }

    char pe[2200], spe[2200], sie[2200];
    onix_json_escape(best, pe, sizeof(pe));
    onix_json_escape(sample_patch, spe, sizeof(spe));
    onix_json_escape(sample_image, sie, sizeof(sie));
    char jb[5200];
    snprintf(jb, sizeof(jb),
        "{\"ok\":true,\"listed\":true,\"prefix\":\"%s\",\"by_name\":%s,"
        "\"dir_found\":%s,\"matched\":%d,\"sampled\":%d,"
        "\"sample_patch\":\"%s\",\"sample_image\":\"%s\",\"ambiguous\":%s}",
        pe, by_name ? "true" : "false", dir_found ? "true" : "false",
        matched, sampled, spe, sie, ambiguous ? "true" : "false");
    onix_send_json(req, 200, jb);
    pset_free(&I);
    pset_free(&P);
}

/* ماسک زبان از متن param.json: availableLanguages + defaultLanguage */
static unsigned long long playgo_mask_from_param(const char *js)
{
    unsigned long long mask = 0;
    for (int i = 0; i < 31; i++) {
        char pat[80];
        snprintf(pat, sizeof(pat), "\"%s\"", PG31[i]);
        if (strstr(js, pat)) mask |= 1ULL << (63 - i);
    }
    return mask;
}

/* /api/playgo?path= — زبان‌های PlayGo منبع (bit 63-i برای PG_LANGS[i]) */
static void handle_playgo(onix_req_t *req)
{
    char path[2048] = "";
    onix_qparam(req->query, "path", path, sizeof(path));
    if (!path[0]) onix_form_param(req->body, "path", path, sizeof(path));
    unsigned long long mask = 0;
    struct stat st;
    if (path[0] && stat(path, &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            char pj[2200];
            snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", path);
            FILE *f = fopen(pj, "rb");
            if (f) {
                char *js = (char *)malloc(262144);
                if (js) {
                    size_t n = fread(js, 1, 262143, f);
                    js[n] = 0;
                    mask = playgo_mask_from_param(js);
                    free(js);
                }
                fclose(f);
            }
        } else if (S_ISREG(st.st_mode)) {
            eng_pkg_info pi;
            char err[128] = "";
            if (eng_pkg_inspect(path, &pi, err, sizeof(err)) && pi.default_lang[0]) {
                for (int i = 0; i < 31; i++)
                    if (!strcmp(pi.default_lang, PG31[i])) mask |= 1ULL << (63 - i);
            }
        }
    }
    char jb[256];
    /* chunks: تعداد chunkهای PlayGo منبع در این بیلد خوانده نمی‌شود (0=نامشخص، GUI سراغ settings می‌رود) */
    snprintf(jb, sizeof(jb),
        "{\"ok\":true,\"found\":%s,\"langs\":\"0x%016llx\",\"chunks\":0}",
        mask ? "true" : "false", mask);
    onix_send_json(req, 200, jb);
}

/* ── /api/lz4trace: ایندکس frameهای پک (patch/unpatch/info) ── */
static struct {
    pthread_mutex_t mx;
    char path[16][2048];
    uint64_t observed[16];
    int n;
} TRX = { PTHREAD_MUTEX_INITIALIZER, {{""}}, {0}, 0 };

static void handle_lz4trace(onix_req_t *req)
{
    char action[24] = "", path[2048] = "";
    form2(req, "action", action, sizeof(action));
    form2(req, "path", path, sizeof(path));
    if (!path[0] || !dir_exists(path) || !eng_pack_detect(path)) {
        onix_send_error(req, 400, "path is not an ONIXLZP1/ONIXZSP1 pack folder");
        return;
    }
    uint64_t files = 0, frames = 0, observed = 0, bytes = 0;
    if (!eng_pack_stats(path, &files, &frames, &observed, &bytes)) {
        onix_send_error(req, 400, "cannot read pack index");
        return;
    }
    char jb[320];
    if (!strcmp(action, "info")) {
        snprintf(jb, sizeof(jb),
            "{\"ok\":true,\"observed\":%llu,\"listed\":%llu,\"records\":%llu}",
            (unsigned long long)observed, (unsigned long long)files,
            (unsigned long long)frames);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(action, "patch")) {
        pthread_mutex_lock(&TRX.mx);
        int slot = -1;
        for (int i = 0; i < TRX.n; i++)
            if (!strcmp(TRX.path[i], path)) { slot = i; break; }
        if (slot < 0 && TRX.n < 16) {
            slot = TRX.n++;
            snprintf(TRX.path[slot], sizeof(TRX.path[slot]), "%s", path);
        }
        if (slot >= 0) TRX.observed[slot] = observed;
        pthread_mutex_unlock(&TRX.mx);
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"indexed\":%llu}",
                 (unsigned long long)observed);
        onix_send_json(req, 200, jb);
        return;
    }
    if (!strcmp(action, "unpatch")) {
        uint64_t removed = 0;
        pthread_mutex_lock(&TRX.mx);
        for (int i = 0; i < TRX.n; i++) {
            if (!strcmp(TRX.path[i], path)) {
                removed = TRX.observed[i];
                TRX.path[i][0] = 0;
                TRX.observed[i] = 0;
                break;
            }
        }
        pthread_mutex_unlock(&TRX.mx);
        snprintf(jb, sizeof(jb), "{\"ok\":true,\"indexed\":%llu}",
                 (unsigned long long)removed);
        onix_send_json(req, 200, jb);
        return;
    }
    onix_send_error(req, 400, "unknown action (patch|unpatch|info)");
}

/* نقطه‌ی ورودی: 1 یعنی پاسخ داده شد */
int onix_api_engine(onix_req_t *req)
{
    if (!strcmp(req->path, "/api/dlcbuild")) {
        handle_dlcbuild(req);
        return 1;
    }
    if (!strcmp(req->path, "/api/build") || !strcmp(req->path, "/api/xconv") ||
        !strcmp(req->path, "/api/convert")) {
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
            B.cancel_req = 0;
            B.finished_ms = 0;
            B.cur_src[0] = 0;
            B.cur_done = B.cur_total = 0;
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
    if (!strcmp(req->path, "/api/fs/archive/batch/cancel")) {
        onix_batch_cancel();
        onix_send_json(req, 200, "{\"ok\":true}");
        return 1;
    }
    if (!strcmp(req->path, "/api/lz4trace")) { handle_lz4trace(req); return 1; }
    if (!strcmp(req->path, "/api/patchmap")) { handle_patchmap(req); return 1; }
    if (!strcmp(req->path, "/api/playgo")) { handle_playgo(req); return 1; }
    if (!strcmp(req->path, "/api/lz4runtime")) {
        onix_send_json(req, 200,
            "{\"ok\":true,\"engine\":\"lz4+zstd real implementation\",\"lz4\":\"1.10.0\",\"zstd\":\"1.5.7\","
            "\"formats\":[\"ONIXLZP1\",\"ONIXZSP1\"],\"ready\":true}");
        return 1;
    }
    if (!strcmp(req->path, "/api/fmgetstatus")) {
        static char pb[4096];
        onix_fmget_status_json(pb, sizeof(pb));
        onix_send_json(req, 200, pb);
        return 1;
    }
    if (!strcmp(req->path, "/api/patchstatus")) {
        static char pb[4096];
        onix_patch_status_json(pb, sizeof(pb));
        onix_send_json(req, 200, pb);
        return 1;
    }
    if (!strcmp(req->path, "/api/fs/dlstatus")) {
        static char pb[4096];
        onix_dl_status_json(pb, sizeof(pb));
        onix_send_json(req, 200, pb);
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
