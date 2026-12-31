/*
 * cli.c — بازسازی parse کننده‌ی argv اصلی (ناحیه‌ی VA 0x10300..0x11c50)
 *
 * قرارداد اثبات‌شده از ۵۲ رشته‌ی رمزگشایی‌شده‌ی این ناحیه (۸۲/۸۲ کل مرجع):
 *   پرچم‌ها (هم شکل bare و هم --): keystone-raw, no-keystone-raw, wide-elf-scope,
 *     ref-extras, deterministic, no-deterministic, playgo-lang-files, faithful,
 *     no-prefilter, half-filter, legacy-fast
 *   key=value: comp=(auto|oodle|kraken), sdk=(1..11|auto), langs=, chunks=,
 *     kraken=(-4..9), contentid=, drm=(free|standard|upgradable),
 *     hdr=(auto|on|off), passcode=(دقیقاً ۳۲)
 *   پیام‌های اعتبارسنجی عین اصلی (فایل‌های رمزگشایی‌شده):
 *     "Choose an SDK major version from 1 to 11 (or auto)"
 *     "langs list must be non-empty, comma-separated, supported and unique PlayGo language codes"
 *     "kraken must be between %d and %d"  → (-4, 9) [مرز از ecx=-4/r8d=9 @0x11a9a]
 *     "passcode must be exactly 32 characters"
 *     "unexpected argument: %s"
 *
 * [INFERRED] positional: اولین توکنِ نه پرچم و نه key=value → src، دومی → out؛
 *   سومی به بالا → "unexpected argument". (هیچ کلید src=/out= در رشته‌ها نیست؛
 *   eboot پیام‌رسان Payloads.send با request ≤4KiB را به loader پورت 9020/9021
 *   می‌فرستد — argv همین رشته است.)
 * [INFERRED] کدهای خروج: 0 موفق، 22 خطای آرگومان (کلاس ARGS)، 31/32/51 همان
 *   کلاس‌های خطای API، 1 خطای کلی — آرگومان‌های exit مرجع قابل اثبات نیستند.
 * [INFERRED] ساخت: با پسوند out → format (.zip→zip، .exfat→exfat،
 *   .kraken→kraken (تک‌فایل، سطح از kraken=)، وگرنه pkg).
 *
 * رفتار: بدون آرگومان → ادامه‌ی راه‌اندازی عادی (سرور). فقط settings → اعمال+ذخیره
 *   و ادامه‌ی سرو. با src → حالت build (مرحله‌های مرجع چاپ می‌شوند) و خروج.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* پیام‌های عین اصلی (رمزنگاری‌شده در مرجع، رمزگشایی‌شده در ممیزی) */
#define MSG_SDK   "Choose an SDK major version from 1 to 11 (or auto)"
#define MSG_LANGS "langs list must be non-empty, comma-separated, supported and unique PlayGo language codes"
#define MSG_KRAKEN_A "kraken must be between %d and %d"     /* (-4, 9) */
#define MSG_PASS  "passcode must be exactly 32 characters"
#define MSG_UNK   "unexpected argument: %s"
#define MSG_CHUNKS "PlayGo chunks must be between 1 and 255"  /* کلاس 24 — از settings API */

/*۳۱ کد PlayGo (همان فهرست API) */
static const char *PG[31] = {
    "ja-JP","en-US","fr-FR","es-ES","de-DE","it-IT","nl-NL","pt-PT","ru-RU",
    "ko-KR","zh-Hant","zh-Hans","fi-FI","sv-SE","da-DK","no-NO","pl-PL","pt-BR",
    "en-GB","tr-TR","es-419","ar-AE","fr-CA","cs-CZ","hu-HU","el-GR","ro-RO",
    "th-TH","vi-VN","id-ID","uk-UA" };

typedef struct {
    int keystone_raw, no_keystone_raw, wide_elf_scope, ref_extras;
    int deterministic, no_deterministic, playgo_lang_files, faithful;
    int no_prefilter, half_filter, legacy_fast;
    char comp[16], sdk[8], langs[512], kraken[16], contentid[64];
    char drm[16], hdr[8], passcode[40];
    int chunks;                 /* 0 = داده نشده */
    int n_settings;             /* چند کلید settings دیده شد */
    char src[2048], out[2048];
    int npos;
    int debug_report;                 /* --debug-report: گزارش خودتشخیصی و خروج */
    char debug_report_path[1024];     /* مسیر اختیاری خروجی گزارش */
} cli_cfg;

static int arg_err(const char *msg)
{
    fprintf(stderr, "[onix] %s\n", msg);
    onix_debug_write("WARN", "cli", "%s", msg);   /* audit دور۹: خطای آرگومان هم در لاگ دیسک بماند */
    return 22;
}

static int set_kv(cli_cfg *c, const char *tok)
{
    const char *eq = strchr(tok, '=');
    if (!eq) return -1;
    size_t klen = (size_t)(eq - tok);
    const char *v = eq + 1;

    if (klen == 4 && !strncmp(tok, "comp", 4)) {
        if (strcmp(v, "auto") && strcmp(v, "oodle") && strcmp(v, "kraken")) {
            char m[512]; snprintf(m, sizeof(m), MSG_UNK, tok); return arg_err(m);
        }
        snprintf(c->comp, sizeof(c->comp), "%s", v); return 0;
    }
    if (klen == 3 && !strncmp(tok, "sdk", 3)) {
        if (strcmp(v, "auto")) {
            char *end = NULL; long n = strtol(v, &end, 10);
            if (end == v || *end || n < 1 || n > 11) return arg_err(MSG_SDK);
            snprintf(c->sdk, sizeof(c->sdk), "%ld", n);
        } else snprintf(c->sdk, sizeof(c->sdk), "auto");
        c->n_settings++; return 0;
    }
    if (klen == 5 && !strncmp(tok, "langs", 5)) {
        char tmp[512], *save = NULL, *tok2; int n = 0, bad = 0;
        char seen[31][12]; int nseen = 0;
        snprintf(tmp, sizeof(tmp), "%s", v);
        if (!v[0]) bad = 1;
        for (tok2 = strtok_r(tmp, ",", &save); !bad && tok2; tok2 = strtok_r(NULL, ",", &save)) {
            while (*tok2 == ' ') tok2++;
            char *e = tok2 + strlen(tok2);
            while (e > tok2 && e[-1] == ' ') *--e = 0;
            if (!tok2[0]) { bad = 1; break; }
            if (!strcmp(tok2, "auto") || !strcmp(tok2, "source")) { n++; continue; }
            int ok = 0;
            for (int i = 0; i < 31; i++) if (!strcmp(tok2, PG[i])) { ok = 1; break; }
            if (!ok) { bad = 1; break; }
            for (int i = 0; i < nseen; i++) if (!strcmp(tok2, seen[i])) { bad = 1; break; }
            if (bad) break;
            if (nseen < 31) snprintf(seen[nseen++], sizeof(seen[0]), "%s", tok2);
            n++;
        }
        if (bad || n == 0) { char m[600]; snprintf(m, sizeof(m), MSG_LANGS); return arg_err(m); }
        snprintf(c->langs, sizeof(c->langs), "%s", v); c->n_settings++; return 0;
    }
    if (klen == 6 && !strncmp(tok, "chunks", 6)) {
        char *end = NULL; long n = strtol(v, &end, 10);
        if (end == v || *end || n < 1 || n > 255) return arg_err(MSG_CHUNKS);
        c->chunks = (int)n; c->n_settings++; return 0;
    }
    if (klen == 6 && !strncmp(tok, "kraken", 6)) {
        char *end = NULL; long n = strtol(v, &end, 10);
        if (end == v || *end || n < -4 || n > 9) {
            char m[128]; snprintf(m, sizeof(m), MSG_KRAKEN_A, -4, 9); return arg_err(m);
        }
        snprintf(c->kraken, sizeof(c->kraken), "%s", v); return 0;
    }
    if (klen == 9 && !strncmp(tok, "contentid", 9)) {
        snprintf(c->contentid, sizeof(c->contentid), "%s", v); return 0;
    }
    if (klen == 3 && !strncmp(tok, "drm", 3)) {
        if (strcmp(v, "free") && strcmp(v, "standard") && strcmp(v, "upgradable")) {
            char m[512]; snprintf(m, sizeof(m), MSG_UNK, tok); return arg_err(m);
        }
        snprintf(c->drm, sizeof(c->drm), "%s", v); c->n_settings++; return 0;
    }
    if (klen == 3 && !strncmp(tok, "hdr", 3)) {
        if (strcmp(v, "auto") && strcmp(v, "on") && strcmp(v, "off")) {
            char m[512]; snprintf(m, sizeof(m), MSG_UNK, tok); return arg_err(m);
        }
        snprintf(c->hdr, sizeof(c->hdr), "%s", v); return 0;
    }
    if ((klen == 12 && !strncmp(tok, "debug-report", 12)) ||
        (klen == 14 && !strncmp(tok, "--debug-report", 14))) {   /* audit دور۴: فرم --key=path هم قبول شود */
        snprintf(c->debug_report_path, sizeof(c->debug_report_path), "%s", v);
        c->debug_report = 1; return 0;
    }
    if (klen == 8 && !strncmp(tok, "passcode", 8)) {
        if (strlen(v) != 32) return arg_err(MSG_PASS);
        snprintf(c->passcode, sizeof(c->passcode), "%s", v); c->n_settings++; return 0;
    }
    return -1;   /* نه key=value شناخته‌شده */
}

static int set_flag(cli_cfg *c, const char *a)
{
    const char *s = (a[0] == '-' && a[1] == '-') ? a + 2 : a;
    struct { const char *n; int *f; } tab[] = {
        {"keystone-raw", &c->keystone_raw}, {"no-keystone-raw", &c->no_keystone_raw},
        {"wide-elf-scope", &c->wide_elf_scope}, {"ref-extras", &c->ref_extras},
        {"deterministic", &c->deterministic}, {"no-deterministic", &c->no_deterministic},
        {"playgo-lang-files", &c->playgo_lang_files}, {"faithful", &c->faithful},
        {"no-prefilter", &c->no_prefilter}, {"half-filter", &c->half_filter},
        {"legacy-fast", &c->legacy_fast}, {"debug-report", &c->debug_report},
    };
    for (size_t i = 0; i < sizeof(tab)/sizeof(tab[0]); i++)
        if (!strcmp(s, tab[i].n)) { *tab[i].f = 1; return 1; }
    return 0;
}

/* ───────────────── حالت build با پیام‌های مرحله‌ای مرجع ───────────────── */

typedef struct {
    const char *out;
    int stage2_logged, stage3_logged;
} cli_prog;

static int cli_cb(uint64_t done, uint64_t total, const char *stage, void *u)
{
    (void)done; (void)total;
    cli_prog *p = (cli_prog *)u;
    if (!stage) return 1;
    /* نگاشت فازهای موتور به پیام‌های مرحله‌ای مرجع [INFERRED برابری فاز]:
     *  "PKG: building inner PFS image" = تولید نگاشت فایل‌ها (مرحله 2) */
    if (!p->stage2_logged && strstr(stage, "building inner PFS")) {
        onix_log("stage 2/3 GP5 generation");
        p->stage2_logged = 1;
    }
    if (!p->stage3_logged && (strstr(stage, "assembling CNT") || strstr(stage, "writing package"))) {
        onix_log("stage 3/3 PKG container");
        p->stage3_logged = 1;
    }
    return 1;
}

/* kraken تک‌فایل: همان قرارداد pack_kraken_file در api_eng.c — جریان
 * فشرده‌ی eng_kraken_compress پشت wrapper چهاربایتی طول خام LE؛ همیشه
 * قبل از نوشتن یک دور رفت‌وبرگشت در حافظه بررسی می‌شود. */
static int cli_kraken_pack(const char *src, const char *out, int level,
                           char *err, size_t errcap)
{
    FILE *f = fopen(src, "rb");
    long fsz_l;
    size_t fsz, cap, clen = 0;
    uint8_t *inb, *compb;
    int ok = 0;

    if (!f) { snprintf(err, errcap, "kraken: cannot open source"); return 0; }
    if (fseek(f, 0, SEEK_END) != 0 || (fsz_l = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        snprintf(err, errcap, "kraken: cannot size source");
        return 0;
    }
    fsz = (size_t)fsz_l;
    if (fsz > 0x7FFFFFFFu) {
        fclose(f);
        snprintf(err, errcap, "kraken: source too large");
        return 0;
    }
    inb = (uint8_t *)malloc(fsz ? fsz : 1);
    if (!inb) { fclose(f); snprintf(err, errcap, "out of memory"); return 0; }
    if (fsz && fread(inb, 1, fsz, f) != fsz) {
        free(inb); fclose(f);
        snprintf(err, errcap, "kraken: cannot read source");
        return 0;
    }
    fclose(f);

    /* بدترین حالت هر بلاک ۲۵۶ KiB برابر block_size + 4 است (kraken_enc.c) */
    cap = fsz + 8 * ((fsz >> 18) + 1) + 64;
    compb = (uint8_t *)malloc(cap);
    if (!compb) { free(inb); snprintf(err, errcap, "out of memory"); return 0; }
    if (!eng_kraken_compress(inb, fsz, compb, cap, &clen, level, err, errcap))
        goto done;

    if (fsz) {
        uint8_t *decb = (uint8_t *)malloc(fsz);
        int vok;
        if (!decb) { snprintf(err, errcap, "out of memory"); goto done; }
        vok = eng_kraken_decompress(compb, clen, decb, fsz, fsz, err, errcap) &&
              memcmp(decb, inb, fsz) == 0;
        free(decb);
        if (!vok) {
            if (!err[0]) snprintf(err, errcap, "kraken: verification roundtrip mismatch");
            goto done;
        }
    }

    f = fopen(out, "wb");
    if (!f) { snprintf(err, errcap, "kraken: cannot create output"); goto done; }
    {
        uint8_t hdr[4];
        hdr[0] = (uint8_t)fsz;
        hdr[1] = (uint8_t)(fsz >> 8);
        hdr[2] = (uint8_t)(fsz >> 16);
        hdr[3] = (uint8_t)(fsz >> 24);
        if (fwrite(hdr, 1, 4, f) != 4 ||
            (clen && fwrite(compb, 1, clen, f) != clen)) {
            fclose(f);
            snprintf(err, errcap, "kraken: cannot write output");
            goto done;
        }
    }
    if (fclose(f) != 0) {
        snprintf(err, errcap, "kraken: cannot write output");
        goto done;
    }
    ok = 1;
done:
    free(inb);
    free(compb);
    return ok;
}

static int cli_build(const cli_cfg *c)
{
    char out[2100], err[512] = "";
    if (c->out[0]) snprintf(out, sizeof(out), "%s", c->out);
    else {
        /* منبعِ فایلِ معمولی و بدونِ out → خروجی .kraken [INFERRED] */
        struct stat sst;
        if (stat(c->src, &sst) == 0 && S_ISREG(sst.st_mode))
            snprintf(out, sizeof(out), "%s.kraken", c->src);
        else
            snprintf(out, sizeof(out), "%s.pkg", c->src);
    }

    /* format از پسوند out [INFERRED] */
    size_t ol = strlen(out);
    const char *fmt = "pkg";
    if (ol > 4 && !strcasecmp(out + ol - 4, ".zip")) fmt = "zip";
    else if (ol > 6 && !strcasecmp(out + ol - 6, ".exfat")) fmt = "exfat";
    else if (ol > 7 && !strcasecmp(out + ol - 7, ".kraken")) fmt = "kraken";

    if (!strcmp(fmt, "kraken")) {
        struct stat kst, ost;
        long long osz = -1;
        int klvl;
        if (stat(c->src, &kst) != 0 || !S_ISREG(kst.st_mode)) {
            fprintf(stderr, "[onix] source file not found: %s\n", c->src);
            onix_debug_error("cli", "source file not found: %s", c->src);
            return 30;
        }
        klvl = c->kraken[0] ? atoi(c->kraken) : 0;
        if (klvl < -4) klvl = -4;
        if (klvl > 9) klvl = 9;
        onix_log("stage 1/3 checks passed");
        if (!cli_kraken_pack(c->src, out, klvl, err, sizeof(err))) {
            onix_log("PKG build failed (see log)");
            onix_debug_error("cli", "kraken pack failed: %s", err);
            fprintf(stderr, "[onix] %s\n", err);
            return 51;
        }
        if (stat(out, &ost) == 0) osz = (long long)ost.st_size;
        onix_log("KRAKEN OK: %s (%lld -> %lld bytes)", out,
                 (long long)kst.st_size, osz);
        onix_log("KRAKEN written to %s", out);
        return 0;
    }

    /* ── مرحله ۱/۳: چک‌ها (عین رشته‌های مرجع) ── */
    struct stat st;
    if (stat(c->src, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "[onix] source folder not found: %s\n", c->src);
        onix_debug_error("cli", "source folder not found: %s", c->src);
        return 30;
    }
    if (!strcmp(fmt, "pkg")) {
        if (access(out, F_OK) == 0) {
            fprintf(stderr, "[onix] output already exists: %s\n", out);
            onix_debug_error("cli", "output already exists: %s", out);
            return 31;
        }
        char pj[2100];
        snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", c->src);
        if (stat(pj, &st) != 0) {
            fprintf(stderr, "[onix] sce_sys/param.json missing in %s\n", c->src);
            onix_debug_error("cli", "sce_sys/param.json missing in %s", c->src);
            return 32;
        }
    }
    onix_log("stage 1/3 checks passed");

    if (!strcmp(fmt, "zip")) {
        if (eng_zip_create(c->src, out, err, sizeof(err))) {
            onix_log("PKG OK: %s", out);
            if (err[0]) onix_debug_write("WARN", "cli", "zip: %s", err);   /* audit دور۹: یادداشت موفقیتِ ناقص (ردشده‌ها) */
            onix_log("PKG written to %s", out);
            return 0;
        }
        onix_log("PKG build failed (see log)");
        onix_debug_error("cli", "PKG build failed: %s", err);
        fprintf(stderr, "[onix] %s\n", err);
        return 51;
    }
    if (!strcmp(fmt, "exfat")) {
        if (eng_exfat_build(c->src, out, "ONIX", NULL, NULL, err, sizeof(err))) {
            onix_log("PKG OK: %s", out);
            onix_log("PKG written to %s", out);
            return 0;
        }
        onix_log("PKG build failed (see log)");
        onix_debug_error("cli", "PKG build failed: %s", err);
        fprintf(stderr, "[onix] %s\n", err);
        return 51;
    }

    /* ── PKG: سه مرحله مرجع با شمارنده‌های واقعی موتور ── */
    const char *pass = c->passcode[0] ? c->passcode :
                       (g_settings.passcode[0] ? g_settings.passcode : NULL);
    const char *cid = c->contentid[0] ? c->contentid : NULL;
    cli_prog p = { out, 0, 0 };
    if (!eng_pkg_build(c->src, out, cid, pass, cli_cb, &p, err, sizeof(err))) {
        if (!strncmp(err, "keep-keystone needs", 19)) {
            fprintf(stderr, "[onix] %s\n", err);
            onix_debug_error("cli", "%s", err);
            return 33;
        }
        if (p.stage2_logged || strstr(err, "PFS"))
            onix_log("GP5 FAILED: %s", err);
        onix_log("PKG build failed (see log)");
        onix_debug_error("cli", "PKG build failed: %s", err);
        fprintf(stderr, "[onix] %s\n", err);
        return 51;
    }
    /* «GP5 OK: %s (%d file mappings, %d excluded)» — شمارنده‌های واقعی pfs_build
     * (excluded: scan_dir پنهان/استثنا ندارد → 0 [PROVEN از کد]) */
    onix_log("GP5 OK: %s (%llu file mappings, %d excluded)",
             out,
             (unsigned long long)(eng_pkg_last_maps() + eng_pkg_last_dirs()),
             eng_pkg_last_excl());
    onix_log("PKG OK: %s", out);
    onix_log("PKG written to %s", out);
    return 0;
}

/* ───────────────── ورودی اصلی ─────────────────
 * بازگرداندن: -1 = ادامه‌ی راه‌اندازی عادی (سرور)؛ >=0 = کد خروج. */
int onix_cli_try(int argc, char **argv)
{
    if (argc <= 1) return -1;

    cli_cfg c;
    memset(&c, 0, sizeof(c));

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int r = set_kv(&c, a);
        if (r == 0) continue;
        if (r > 0) return r;                    /* خطای آرگومان (پیام چاپ شد) */
        if (set_flag(&c, a)) continue;
        /* توکنِ شروع‌شده با - که پرچم/کلید معتبر نیست → unexpected argument */
        if (a[0] == '-') {
            char m[2200]; snprintf(m, sizeof(m), MSG_UNK, a);
            return arg_err(m);
        }
        /* positional: اول src، دوم out، بقیه → unexpected argument [INFERRED] */
        if (c.npos == 0) { snprintf(c.src, sizeof(c.src), "%s", a); c.npos = 1; }
        else if (c.npos == 1) { snprintf(c.out, sizeof(c.out), "%s", a); c.npos = 2; }
        else {
            char m[2200]; snprintf(m, sizeof(m), MSG_UNK, a);
            return arg_err(m);
        }
    }
    /* توکن‌هایی که نه پرچم بودند نه key=value شناخته‌شده و نه positional سالم:
     * set_kv برای غیر key=value -1 می‌دهد و set_flag هم رد می‌شود → positional
     * شدند. توکنِ شبیه key= با کلید ناشناخته (مثلا foo=1) هم positional می‌شود
     * [INFERRED — مرجع ممکن است همان را unexpected بخواند]. */

    /* اعمال settings (sdk/drm/chunks/passcode/langs) + ذخیره */
    if (c.n_settings) {
        if (c.sdk[0]) snprintf(g_settings.sdk, sizeof(g_settings.sdk), "%s", c.sdk);
        if (c.drm[0]) snprintf(g_settings.drm, sizeof(g_settings.drm), "%s", c.drm);
        if (c.chunks) g_settings.chunks = c.chunks;
        if (c.passcode[0]) snprintf(g_settings.passcode, sizeof(g_settings.passcode), "%s", c.passcode);
        if (c.langs[0]) snprintf(g_settings.playgo_langs, sizeof(g_settings.playgo_langs), "%s", c.langs);
        if (onix_settings_save() != 0) {
            onix_log("warning: cannot save settings");
            onix_debug_write("WARN", "cli", "cannot save settings");
        }
        onix_log("settings applied (sdk=%s drm=%s chunks=%d)",
                 g_settings.sdk, g_settings.drm, g_settings.chunks);
    }

    /* سیستم دیباگ: --debug-report → گزارش خودتشخیصی در فایل و خروج */
    if (c.debug_report) {
        onix_debug_init();
        const char *p = c.debug_report_path[0] ? c.debug_report_path : NULL;
        int n = onix_debug_write_report(p);
        if (n < 0) { onix_log("debug report failed (cannot write)"); return 1; }
        fprintf(stdout, "debug report written: %s (%d bytes)\n",
                p ? p : onix_debug_report_path(), n);
        return 0;
    }

    /* حالت build وقتی positional اول داده شده */
    if (c.src[0]) return cli_build(&c);

    /* فقط پرچم/بدون اثر معنادار → ادامه‌ی سرو */
    return -1;
}
