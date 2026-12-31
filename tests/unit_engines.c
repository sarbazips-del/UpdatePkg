/* تست واحد موتورهای فایل (§11B.1/§11B.3) — بدون نیاز به HTTP.
 * هش‌ها با بردارهای FIPS 180-4 / FIPS 202 (تأییدشده با hashlib)؛
 * AES-128 با بردار رسمی FIPS-197 و بردار کلید-صفر؛ AES-XTS با خروجی
 * ترکیب دستی IEEE 1619 روی همان AES تأییدشده (بردار حفظی 2894fafa…
 * متعلق به ورودی دیگری بود — موتور با اوراکل لایه‌ای اثبات شد درست).
 * قرارداد بازگشتی موتورهای eng_*:‏ ۱=موفق، ۰=خطا (مطابق همه‌ی call-siteهای API). */
#include "engine/engine.h"
#include "onix.h"   /* سیستم دیباگ (debuglog.c) */
#include "lz4/lz4.h"
#include "zstd/zstd.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>   /* audit دور۷: stat برای پین اندازه .1 */

static int PASS, FAIL;
#define CHK(name, cond) do { \
    if (cond) { PASS++; printf("ok   %s\n", name); } \
    else      { FAIL++; printf("FAIL %s (line %d)\n", name, __LINE__); } \
} while (0)

static void tohex(const uint8_t *p, size_t n, char *out)
{
    static const char *h = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[i*2] = h[p[i] >> 4]; out[i*2+1] = h[p[i] & 15]; }
    out[n*2] = 0;
}

static void *dbg_rep_thread(void *arg) { (void)arg; onix_debug_write_report(NULL); return NULL; }

static int file_eq(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    if (!fa || !fb) { if (fa) fclose(fa); if (fb) fclose(fb); return 0; }
    int eq = 1;
    for (;;) {
        uint8_t ba[8192], bb[8192];
        size_t ra = fread(ba, 1, sizeof(ba), fa), rb = fread(bb, 1, sizeof(bb), fb);
        if (ra != rb || memcmp(ba, bb, ra)) { eq = 0; break; }
        if (ra < sizeof(ba)) break;
    }
    fclose(fa); fclose(fb);
    return eq;
}

static int file_sha256(const char *path, uint8_t out[32])
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t buf[65536]; size_t n;
    /* sha256_hash یک‌شات است؛ برای فایل‌های تست (کمتر از چند مگ) در حافظه */
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > (64L << 20)) { fclose(f); return 0; }
    uint8_t *data = malloc(sz ? (size_t)sz : 1);
    if (!data) { fclose(f); return 0; }
    n = fread(data, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) { free(data); return 0; }
    sha256_hash(data, n, out);
    free(data);
    return 1;
}

/* کمکی تست AMPR: همان زنجیره‌ی CRC-32 IEEE بازتابیده (برای ساختن
 * هدرهای AMPRZDT1 سازگار با اعتبارسنج). */
static uint32_t ampr_ttab[256]; static int ampr_tready = 0;
static uint32_t ampr_tstep(uint32_t c, uint8_t d)
{
    if (!ampr_tready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = (v & 1) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
            ampr_ttab[i] = v;
        }
        ampr_tready = 1;
    }
    return ampr_ttab[(c ^ d) & 0xff] ^ (c >> 8);
}

int main(void)
{
    /* ── SHA-256 (FIPS 180-4) ── */
    uint8_t dg[32]; char hx[65];
    sha256_hash("", 0, dg); tohex(dg, 32, hx);
    CHK("sha256 empty", !strcmp(hx, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256_hash("abc", 3, dg); tohex(dg, 32, hx);
    CHK("sha256 'abc'", !strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    {
        char big[200];
        memset(big, 'a', sizeof(big));
        sha256_hash(big, 200, dg); tohex(dg, 32, hx);   /* بردار چندبلوکی */
        CHK("sha256 200x'a'", !strcmp(hx,
            "c2a908d98f5df987ade41b5fce213067efbcc21ef2240212a41e54b5e7c28ae5" /* hashlib */));
    }

    /* ── SHA3-256 (FIPS 202) ── */
    sha3_256("", 0, dg); tohex(dg, 32, hx);
    CHK("sha3 empty", !strcmp(hx, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a" /* hashlib */));
    sha3_256("abc", 3, dg); tohex(dg, 32, hx);
    CHK("sha3 'abc'", !strcmp(hx, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"));
    {
        sha3_ctx c; uint8_t acc[32];
        sha3_init(&c); sha3_update(&c, "a", 1); sha3_update(&c, "bc", 2); sha3_final(&c, acc);
        uint8_t one[32]; sha3_256("abc", 3, one);
        CHK("sha3 streaming == one-shot", !memcmp(acc, one, 32));
    }

    /* ── AES-128 بلوکی: بردار رسمی FIPS-197 + بردار کلید صفر ── */
    {
        extern void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]);
        extern void aes128_expand_key(const uint8_t key[16], uint8_t rk[176]);
        uint8_t key[16], pt[16], ct[16], rk[176]; char hx2[33];
        for (int i = 0; i < 16; i++) { key[i] = (uint8_t)i; pt[i] = (uint8_t)(i * 0x11); }
        aes128_expand_key(key, rk); aes128_encrypt_block(rk, pt, ct);
        tohex(ct, 16, hx2);
        CHK("aes128 FIPS-197", !strcmp(hx2, "69c4e0d86a7b0430d8cdb78070b4c55a"));
        memset(key, 0, 16); memset(pt, 0, 16);
        aes128_expand_key(key, rk); aes128_encrypt_block(rk, pt, ct);
        tohex(ct, 16, hx2);
        CHK("aes128 zero-key zero-block", !strcmp(hx2, "66e94bd4ef8a2c3b884cfa59ca342b2e"));
    }

    /* ── AES-XTS (کلید 0xff×32، tweak صفر، PT صفر؛ انتظاری از ترکیب دستی:
     *    T=E_ff(0)=a1f6258c877d5fcd8964484538bfc92c، روی AES تأییدشده‌ی بالا) ── */
    {
        uint8_t k1[16], k2[16], pt[32], ct[32], back[32];
        memset(k1, 0xff, 16); memset(k2, 0xff, 16);
        memset(pt, 0, 32); memcpy(ct, pt, 32); memcpy(back, pt, 32);
        aes_xts_encrypt(k1, k2, 0, ct, 32);
        uint8_t want[32] = {0xa7,0xba,0x98,0x18,0xc9,0xe0,0x00,0xa3,0xa8,0xaa,0xe3,0xca,0x0c,0x48,0x87,0x11,
                            0xd5,0x19,0x93,0xff,0x8c,0xa7,0xd0,0x6d,0xbd,0x87,0x7b,0xc6,0x92,0xa1,0x88,0xbf};
        CHK("aes-xts IEEE1619 composed (2 blocks)", !memcmp(ct, want, 32));
        aes_xts_decrypt(k1, k2, 0, ct, 32);
        CHK("aes-xts roundtrip", !memcmp(ct, back, 32));
        memcpy(ct, pt, 32);
        aes_xts_encrypt(k1, k2, 5, ct, 16);
        CHK("aes-xts sector-dependent", memcmp(ct, want, 16) != 0);
    }

    /* ── LZ4 راندتریپ (داده‌ی الگودار) ── */
    {
        size_t n = 100001;
        uint8_t *src = malloc(n), *cmp = malloc(LZ4_compressBound((int)n)), *out = malloc(n);
        CHK("alloc lz4", src && cmp && out);
        if (src && cmp && out) {
            for (size_t i = 0; i < n; i++) src[i] = (uint8_t)((i >> 3) ^ (i * 31));
            int bound = LZ4_compressBound((int)n);
            int cs = LZ4_compress_default((const char *)src, (char *)cmp, (int)n, bound);
            CHK("lz4 compress ok", cs > 0);
            int ds = LZ4_decompress_safe((const char *)cmp, (char *)out, cs, (int)n);
            CHK("lz4 roundtrip exact", ds == (int)n && !memcmp(src, out, n));
            uint8_t junk[32]; memset(junk, 0xab, 32);
            CHK("lz4 garbage rejected", LZ4_decompress_safe((const char *)junk, (char *)out, 32, (int)n) < 0);
        }
        free(src); free(cmp); free(out);
    }

    /* ── ZSTD راندتریپ ── */
    {
        size_t n = 99991;
        uint8_t *src = malloc(n), *cmp = malloc(ZSTD_compressBound(n)), *out = malloc(n);
        CHK("alloc zstd", src && cmp && out);
        if (src && cmp && out) {
            const char *pat = "onix-hub-unit-test!";
            for (size_t i = 0; i < n; i++) src[i] = (uint8_t)pat[i % 19]; /* 19 = len("onix-hub-unit-test!") */
            size_t cs = ZSTD_compress(cmp, ZSTD_compressBound(n), src, n, 3);
            CHK("zstd compress ok", !ZSTD_isError(cs));
            size_t ds = ZSTD_decompress(out, n, cmp, cs);
            CHK("zstd roundtrip exact", ds == n && !memcmp(src, out, n));
            uint8_t junk[64]; memset(junk, 0x5a, 64);
            CHK("zstd garbage rejected", ZSTD_isError(ZSTD_decompress(out, n, junk, 64)) != 0);
        }
        free(src); free(cmp); free(out);
    }

    /* ── ZIP واقعی با miniz: ساخت + list + verify + extract ── */
    {
        char err[256] = "";
        system("rm -rf /tmp/ut-zip-src /tmp/ut-zip-out /tmp/ut.zip && mkdir -p /tmp/ut-zip-src/sub && printf 'hello unit' > /tmp/ut-zip-src/a.txt && printf 'nested-bytes' > /tmp/ut-zip-src/sub/b.bin");
        CHK("zip create", eng_zip_create("/tmp/ut-zip-src", "/tmp/ut.zip", err, sizeof err) == 1);
        CHK("zip verify (CRC)", eng_zip_verify("/tmp/ut.zip", err, sizeof err) == 1);
        char jb[4096] = "";
        int lr = eng_zip_list_json("/tmp/ut.zip", jb, sizeof jb);
        CHK("zip list json", lr > 0 && strstr(jb, "a.txt") && strstr(jb, "sub/b.bin"));
        CHK("zip extract tree", eng_zip_extract("/tmp/ut.zip", "/tmp/ut-zip-out", err, sizeof err) == 1);
        FILE *f = fopen("/tmp/ut-zip-out/sub/b.bin", "r");
        char content[32] = "";
        if (f) { size_t r = fread(content, 1, sizeof(content) - 1, f); content[r] = 0; fclose(f); }
        CHK("zip extracted bytes exact", !strcmp(content, "nested-bytes"));
        system("printf 'PK\\x03\\x04garbagegarbagegarbage' > /tmp/ut-bad.zip");
        CHK("zip corrupt rejected", eng_zip_verify("/tmp/ut-bad.zip", err, sizeof err) == 0);
        /* dst فایل معمولی است: موفقیت دروغین ممنوع (باگ واقعی iter7) */
        system("printf 'KEEPME' > /tmp/ut-dstfile.bin && printf 'KEEPME' > /tmp/ut-keepme.ref");
        CHK("zip extract dst-is-file rejected", eng_zip_extract("/tmp/ut.zip", "/tmp/ut-dstfile.bin", err, sizeof err) == 0);
        CHK("zip extract dst-is-file untouched", file_eq("/tmp/ut-dstfile.bin", "/tmp/ut-keepme.ref"));
    }

    /* ── RAR5 store create + extract round-trip (C) ── */
    {
        char rerr[256] = "";
        char rb[4096] = "";
        system("rm -rf /tmp/ut-rar-src /tmp/ut-rar-out && mkdir -p /tmp/ut-rar-src/sub");
        system("printf 'hello rar store' > /tmp/ut-rar-src/a.txt");
        system("python3 -c \"open('/tmp/ut-rar-src/sub/b.bin','wb').write(bytes((i*31)%256 for i in range(100000)))\"");
        system(": > /tmp/ut-rar-src/sub/empty");
        CHK("rar store create",
            eng_rar_create_store("/tmp/ut-rar-src", "/tmp/ut.rar", rerr, sizeof rerr) == 1);
        CHK("rar list json has entries",
            eng_rar_list_json("/tmp/ut.rar", rb, sizeof rb) > 0 &&
            strstr(rb, "a.txt") && strstr(rb, "sub/b.bin"));
        CHK("rar extract round-trip",
            eng_rar_extract("/tmp/ut.rar", "/tmp/ut-rar-out", rerr, sizeof rerr) == 1 &&
            file_eq("/tmp/ut-rar-src/a.txt", "/tmp/ut-rar-out/a.txt") &&
            file_eq("/tmp/ut-rar-src/sub/b.bin", "/tmp/ut-rar-out/sub/b.bin") &&
            file_eq("/tmp/ut-rar-src/sub/empty", "/tmp/ut-rar-out/sub/empty"));
        CHK("rar store bad src dir rejected",
            eng_rar_create_store("/tmp/ut-nope-dir", "/tmp/ut2.rar", rerr, sizeof rerr) == 0);
        CHK("rar extract dst-is-file rejected (cleanup path)",
            eng_rar_extract("/tmp/ut.rar", "/tmp/ut-rar-src/a.txt", rerr, sizeof rerr) == 0);
    }

    /* ── سیستم دیباگ: لاگ خطا روی دیسک + گزارش خودتشخیصی + چرخش ── */
    {
        char db[65536] = "";
        FILE *f;
        size_t r;
        setenv("ONIX_DATA_DIR", "/tmp/ut-debugdir", 1);
        system("rm -rf /tmp/ut-debugdir && mkdir -p /tmp/ut-debugdir");
        onix_debug_init();
        onix_debug_set_max_bytes(1048576);
        onix_debug_error("ut", "boom %d", 42);
        onix_debug_warn("ut", "careful %s", "now");
        onix_log("hello %s", "logline");
        f = fopen(onix_debug_log_path(), "r");
        if (f) { r = fread(db, 1, sizeof(db) - 1, f); db[r] = 0; fclose(f); }
        CHK("debug log ERR+WARN+INFO on disk",
            strstr(db, "[ERROR] [ut] boom 42") && strstr(db, "[WARN] [ut] careful now") &&
            strstr(db, "hello logline") && strstr(db, "session start"));
        CHK("debug error counter", onix_debug_error_count() >= 1);
        {
            int rn = onix_debug_write_report(NULL);
            char rb2[65536] = "";
            f = fopen(onix_debug_report_path(), "r");
            if (f) { r = fread(rb2, 1, sizeof(rb2) - 1, f); rb2[r] = 0; fclose(f); }
            CHK("debug report sections + outstanding list",
                rn > 1000 && strstr(rb2, "DEBUG REPORT") &&
                strstr(rb2, "برای تکمیل ۱۰۰٪") && strstr(rb2, "onix-debug.txt") &&
                strstr(rb2, "compiled-in"));
        }
        onix_debug_set_max_bytes(2048);
        for (int i = 0; i < 40; i++)
            onix_debug_error("rot", "line %d padding padding padding padding padding", i);
        {
            char bak[1300];
            char tb[4096] = "";
            int tn = onix_debug_read_tail(tb, sizeof(tb));
            snprintf(bak, sizeof(bak), "%s.1", onix_debug_log_path());
            f = fopen(bak, "r");
            CHK("debug log rotated (.1 backup)", f != NULL);
            if (f) fclose(f);
            CHK("debug tail read", tn > 100 && strstr(tb, "[rot]") != NULL);
        }
        CHK("debug log path uses env data dir",
            strstr(onix_debug_log_path(), "/tmp/ut-debugdir") != NULL);
        CHK("debug report onto log path rejected",
            onix_debug_write_report(onix_debug_log_path()) == -1);
        {
            /* probe نباید symlink کاشته‌شده در مسیر probe را دنبال کند */
            char pl[1300], victim[64] = "", rb3[65536] = "";
            const char *vpath = "/tmp/ut-debugdir/victim.txt";
            snprintf(pl, sizeof(pl), "/tmp/ut-debugdir/.debug_probe_%ld_0", (long)getpid());
            system("printf 'VICTIM-DATA' > /tmp/ut-debugdir/victim.txt");
            unlink(pl);
            int sr = symlink(vpath, pl);
            int rn2 = onix_debug_write_report(NULL);
            FILE *vf = fopen(vpath, "r");
            if (vf) { size_t r = fread(victim, 1, sizeof(victim) - 1, vf); victim[r] = 0; fclose(vf); }
            FILE *f2 = fopen(onix_debug_report_path(), "r");
            if (f2) { size_t r = fread(rb3, 1, sizeof(rb3) - 1, f2); rb3[r] = 0; fclose(f2); }
            CHK("debug probe never follows planted symlink",
                sr == 0 && rn2 > 1000 && !strcmp(victim, "VICTIM-DATA") &&
                strstr(rb3, "data dir writable : OK") != NULL);
        }
        {
            /* تولید هم‌زمان گزارش: خروجی واحد و بدون اینترلیو */
            pthread_t th[4];
            int created = 0, i;
            for (i = 0; i < 4; i++)
                if (pthread_create(&th[i], NULL, dbg_rep_thread, NULL) == 0) created++;
            for (i = 0; i < created; i++) pthread_join(th[i], NULL);
            char rb4[65536] = "";
            FILE *f3 = fopen(onix_debug_report_path(), "r");
            if (f3) { size_t r = fread(rb4, 1, sizeof(rb4) - 1, f3); rb4[r] = 0; fclose(f3); }
            const char *p1 = strstr(rb4, "DEBUG REPORT");
            CHK("concurrent debug reports serialized",
                created == 4 && p1 && !strstr(p1 + 1, "DEBUG REPORT") &&
                strstr(rb4, "--- پایان گزارش ---") != NULL);
        }
        {
            /* یکپارچگی چرخش: هیچ خطی گم/تکراری نشود (backup + فایل جاری) */
            onix_debug_set_max_bytes(16 * 1024 * 1024);
            for (int i = 0; i < 60; i++)
                onix_debug_error("seq", "seq %d padding padding padding padding padding", i);
            long cursz = 0;
            FILE *sf = fopen(onix_debug_log_path(), "r");
            if (sf) { fseek(sf, 0, SEEK_END); cursz = ftell(sf); fclose(sf); }
            onix_debug_set_max_bytes(cursz - 10);
            onix_debug_error("seq", "seq final-marker padding");
            char bakp[1300];
            snprintf(bakp, sizeof(bakp), "%s.1", onix_debug_log_path());
            char *all = (char *)malloc(262144);
            size_t ao = 0;
            FILE *bf = fopen(bakp, "r");
            if (bf && all) { size_t r = fread(all, 1, 131000, bf); ao += r; fclose(bf); }
            FILE *mf = fopen(onix_debug_log_path(), "r");
            if (mf && all) { size_t r = fread(all + ao, 1, 131000, mf); ao += r; fclose(mf); }
            int seqok = (bf != NULL && all != NULL);
            if (all) {
                all[ao] = 0;
                for (int i = 0; i < 60 && seqok; i++) {
                    char pat[64];
                    snprintf(pat, sizeof(pat), "seq %d padding", i);
                    int cnt = 0;
                    const char *p = all;
                    while ((p = strstr(p, pat)) != NULL) { cnt++; p += strlen(pat); }
                    if (cnt != 1) seqok = 0;
                }
            }
            CHK("debug rotation keeps every line exactly once", seqok);
            free(all);
        }
        {
            char tiny[4] = "xyz";
            CHK("debug read_tail cap guards",
                onix_debug_read_tail(NULL, 100) == -1 &&
                onix_debug_read_tail(tiny, 1) == -1 &&
                onix_debug_read_tail(tiny, 0) == -1 &&
                onix_debug_read_tail(tiny, sizeof(tiny)) >= 0);
        }
        {
            /* خط بسیار بلند: برش امن، خط بعدی سالم */
            char big[10001];
            memset(big, 'A', sizeof(big) - 1);
            big[sizeof(big) - 1] = 0;
            onix_log("LONG %s", big);
            onix_debug_error("afterlong", "still intact");
            char *lb = (char *)malloc(262144);
            size_t lr = 0;
            FILE *lf = fopen(onix_debug_log_path(), "r");
            if (lf && lb) { lr = fread(lb, 1, 262143, lf); fclose(lf); }
            int longok = 0;
            if (lb) {
                lb[lr] = 0;
                const char *lp = strstr(lb, "LONG AAAA");
                if (lp) {
                    const char *le = strchr(lp, '\n');
                    longok = le && (le - lp) < 3400 && strstr(lb, "still intact") != NULL;
                }
            }
            CHK("debug long line truncated safely, next line intact", longok);
            free(lb);
        }
        {
            /* حذف خارجی فایل لاگ وسط اجرا: خط بعدی باید فایل را بازسازی کند */
            char rb5[8192] = "";
            unlink(onix_debug_log_path());
            onix_debug_error("recreate", "back again after unlink");
            FILE *f4 = fopen(onix_debug_log_path(), "r");
            if (f4) { size_t r = fread(rb5, 1, sizeof(rb5) - 1, f4); rb5[r] = 0; fclose(f4); }
            CHK("debug log recreated after external unlink",
                strstr(rb5, "back again after unlink") != NULL);
        }
        {
            /* دقت زمانی (دور۶): timestamp با میلی‌ثانیه — قالب YYYY-MM-DD HH:MM:SS.mmm */
            char rb6[65536] = "";
            onix_debug_error("msprobe", "msprobe987");
            f = fopen(onix_debug_log_path(), "r");
            if (f) { r = fread(rb6, 1, sizeof(rb6) - 1, f); rb6[r] = 0; fclose(f); }
            char *mp = strstr(rb6, "msprobe987");
            int msok = 0;
            if (mp) {
                char *ls = mp;
                while (ls > rb6 && ls[-1] != '\n') ls--;
                msok = (mp - ls) > 23 && ls[4] == '-' && ls[7] == '-' && ls[10] == ' ' &&
                       ls[13] == ':' && ls[16] == ':' && ls[19] == '.' &&
                       ls[20] >= '0' && ls[20] <= '9' && ls[21] >= '0' && ls[21] <= '9' &&
                       ls[22] >= '0' && ls[22] <= '9' && ls[23] == ' ';
            }
            CHK("debug timestamp has millisecond precision", msok);
        }
        {
            /* دقت/یکپارچگی (دور۶): newline داخل پیام یک خط فیزیکی می‌ماند و
             * خط جعلی نمی‌سازد */
            char rb7[65536] = "";
            onix_debug_error("nltest", "first-part\nsecond-part forged-tail");
            f = fopen(onix_debug_log_path(), "r");
            if (f) { r = fread(rb7, 1, sizeof(rb7) - 1, f); rb7[r] = 0; fclose(f); }
            CHK("debug newline in message cannot forge a log line",
                strstr(rb7, "first-part?second-part forged-tail") != NULL &&
                strstr(rb7, "\nsecond-part forged-tail") == NULL);
        }
        {
            /* شمارش دقیق (دور۶): تابع جدید، گزارش و محتوای واقعی فایل یک عدد */
            char bakp2[1300];
            char *all2 = (char *)malloc(262144);
            size_t ao2 = 0;
            snprintf(bakp2, sizeof(bakp2), "%s.1", onix_debug_log_path());
            {
                /* دور۸: انتظار تست هم همه‌ی نسل‌ها (.1/.2/.3) را می‌شمارد */
                int gen2;
                for (gen2 = 1; gen2 <= 3 && all2; gen2++) {
                    char gp2[1300];
                    FILE *gf2;
                    snprintf(gp2, sizeof(gp2), "%s.%d", onix_debug_log_path(), gen2);
                    gf2 = fopen(gp2, "r");
                    if (gf2) {
                        size_t room = 262143 - ao2;
                        if (room) ao2 += fread(all2 + ao2, 1, room, gf2);
                        fclose(gf2);
                    }
                }
            }
            FILE *mf2 = fopen(onix_debug_log_path(), "r");
            if (mf2 && all2) { size_t room = 262143 - ao2; if (room) ao2 += fread(all2 + ao2, 1, room, mf2); fclose(mf2); }
            long expect_err = -1;
            if (all2) {
                const char *p;
                all2[ao2] = 0;
                expect_err = 0;
                p = all2;
                while ((p = strstr(p, " [ERROR] [")) != NULL) { expect_err++; p += 10; }
            }
            int rn3 = onix_debug_write_report(NULL);
            char rb8[65536] = "";
            FILE *rf = fopen(onix_debug_report_path(), "r");
            if (rf) { size_t rr = fread(rb8, 1, sizeof(rb8) - 1, rf); rb8[rr] = 0; fclose(rf); }
            char pat[96];
            snprintf(pat, sizeof(pat), "error lines (log file)   : %ld", expect_err);
            CHK("debug report error count matches log file exactly",
                rn3 > 0 && expect_err >= 0 &&
                onix_debug_error_count_in_log() == expect_err &&
                strstr(rb8, pat) != NULL);
            {
                /* اندازه‌ی فایل چرخش در گزارش با stat واقعی دقیقاً یکی است (دور۷) */
                const char *b1 = strstr(rb8, "onix-debug.txt.1");
                long b1sz = -1;
                struct stat bst;
                int b1ok = 0;
                if (b1 && sscanf(b1, "onix-debug.txt.1 : %ld bytes", &b1sz) == 1 &&
                    stat(bakp2, &bst) == 0)
                    b1ok = (b1sz == (long)bst.st_size);
                CHK("debug report .1 size matches file exactly", b1ok);
            }
            free(all2);
        }
        {
            /* دقت دم لاگ (دور۶): آخرین خط تنها و بلند — دم خالی برنگردد */
            char bigm[256];
            char tb2[128] = "";
            memset(bigm, 'B', 200);
            memcpy(bigm + 200, "TAILENDMARKER", 14);
            onix_debug_error("tailprobe", "%s", bigm);
            int tn2 = onix_debug_read_tail(tb2, 64);
            CHK("debug tail of single long last line not empty",
                tn2 > 0 && strstr(tb2, "TAILENDMARKER") != NULL);
        }
        {
            /* دور۷: onix_log بلند هم نشان برش می‌گیرد (در stderr و فایل یکی) */
            char big2[5001];
            char rb9[65536] = "";
            memset(big2, 'C', 5000);
            big2[5000] = 0;
            onix_log("LOGTRUNC %s", big2);
            f = fopen(onix_debug_log_path(), "r");
            if (f) { r = fread(rb9, 1, sizeof(rb9) - 1, f); rb9[r] = 0; fclose(f); }
            const char *lp2 = strstr(rb9, "LOGTRUNC CCCC");
            int tok2 = 0;
            if (lp2) {
                const char *le2 = strchr(lp2, '\n');
                tok2 = le2 && (le2 - lp2) < 3400 && (le2 - lp2) > 13 &&
                       !strncmp(le2 - 11, "[truncated]", 11);
            }
            CHK("debug onix_log truncation marker", tok2);
        }
        {
            /* دور۸: اگر rename چرخش شکست بخورد (هر سه نسل دایرکتوریِ پر)، لاگ
             * بی‌نهایت رشد نمی‌کند — truncate با خط نشان و ادامه‌ی سالم */
            char bakp8[1300], inner8[1400], rb10[65536] = "";
            struct stat st8;
            int gen8;
            for (gen8 = 1; gen8 <= 3; gen8++) {
                char gp8[1300], ip8[1400];
                snprintf(gp8, sizeof(gp8), "%s.%d", onix_debug_log_path(), gen8);
                unlink(gp8);
                mkdir(gp8, 0755);
                snprintf(ip8, sizeof(ip8), "%s/blocker", gp8);
                { FILE *bf8 = fopen(ip8, "w"); if (bf8) { fputs("x", bf8); fclose(bf8); } }
            }
            snprintf(bakp8, sizeof(bakp8), "%s.1", onix_debug_log_path());
            snprintf(inner8, sizeof(inner8), "%s/blocker", bakp8);
            onix_debug_set_max_bytes(2048);
            for (int i = 0; i < 40; i++)
                onix_debug_error("rotfail", "fill line %d padding padding padding padding", i);
            onix_debug_error("rotfail", "after-truncate-marker-check");
            f = fopen(onix_debug_log_path(), "r");
            if (f) { r = fread(rb10, 1, sizeof(rb10) - 1, f); rb10[r] = 0; fclose(f); }
            int tok8 = stat(onix_debug_log_path(), &st8) == 0 && st8.st_size < 65536 &&
                       strstr(rb10, "log truncated: rotation failed") != NULL &&
                       strstr(rb10, "after-truncate-marker-check") != NULL;
            CHK("debug rotation failure truncates instead of growing forever", tok8);
            for (gen8 = 1; gen8 <= 3; gen8++) {
                char gp8[1300], ip8[1400];
                snprintf(gp8, sizeof(gp8), "%s.%d", onix_debug_log_path(), gen8);
                snprintf(ip8, sizeof(ip8), "%s/blocker", gp8);
                unlink(ip8);
                rmdir(gp8);
            }
            onix_debug_set_max_bytes(512 * 1024);
        }
        CHK("debug dropped-lines counter = 0 on healthy disk",
            onix_debug_dropped_count() == 0);
        onix_debug_set_max_bytes(512 * 1024);
    }

    /* ── exFAT مرزها ── */
    {
        CHK("exfat probe garbage = 0", eng_exfat_probe("/tmp/ut-nope.bin") == 0);
        system("printf '\\x00%.0s' $(seq 1 1024) > /tmp/ut-zeros.bin");
        CHK("exfat probe zeros = 0", eng_exfat_probe("/tmp/ut-zeros.bin") == 0);
        system("rm -rf /tmp/ut-exfat-src && mkdir -p /tmp/ut-exfat-src");
        char err[256] = "";
        int br = eng_exfat_build("/tmp/ut-exfat-src", "/tmp/ut-empty.img", "UT", NULL, NULL, err, sizeof err);
        CHK("exfat build empty dir", br == 1 && eng_exfat_probe("/tmp/ut-empty.img") == 1);
    }

    /* ── PKG مرزها ── */
    {
        eng_pkg_info info; char err[256] = "";
        system("printf 'short' > /tmp/ut-short.pkg");
        CHK("pkg inspect short rejected", eng_pkg_inspect("/tmp/ut-short.pkg", &info, err, sizeof err) == 0);
        CHK("pkg inspect missing rejected", eng_pkg_inspect("/tmp/ut-definitely-missing.pkg", &info, err, sizeof err) == 0);
    }

    /* ── PKG کامل (§11B.1/§11D): build → inspect → extract byte-exact، و determinism ── */
    {
        eng_pkg_info info; char err[256] = "";
        system("rm -rf /tmp/ut-pkg-src /tmp/ut-pkg-out && mkdir -p /tmp/ut-pkg-src/sce_sys && "
               "printf '{\"titleName\":\"Unit App\",\"contentVersion\":\"01.000.000\"}' > /tmp/ut-pkg-src/sce_sys/param.json && "
               "printf 'unit-eboot-bytes' > /tmp/ut-pkg-src/eboot.bin && "
               "head -c 300000 /dev/urandom > /tmp/ut-pkg-src/data.bin");
        CHK("pkg build", eng_pkg_build("/tmp/ut-pkg-src", "/tmp/ut1.pkg", NULL, NULL, NULL, NULL, err, sizeof err) == 1);
        CHK("pkg inspect built valid", eng_pkg_inspect("/tmp/ut1.pkg", &info, err, sizeof err) == 1 && info.valid);
        CHK("pkg inspect title from param.json", strstr(info.title_name, "Unit App") != NULL);
        CHK("pkg extract", eng_pkg_extract("/tmp/ut1.pkg", "/tmp/ut-pkg-out", NULL, NULL, NULL, err, sizeof err) == 1);
        CHK("pkg roundtrip byte-exact",
            file_eq("/tmp/ut-pkg-src/eboot.bin", "/tmp/ut-pkg-out/eboot.bin") &&
            file_eq("/tmp/ut-pkg-src/data.bin", "/tmp/ut-pkg-out/data.bin") &&
            file_eq("/tmp/ut-pkg-src/sce_sys/param.json", "/tmp/ut-pkg-out/sce_sys/param.json"));
        CHK("pkg build 2nd", eng_pkg_build("/tmp/ut-pkg-src", "/tmp/ut2.pkg", NULL, NULL, NULL, NULL, err, sizeof err) == 1);
        uint8_t h1[32], h2[32];
        CHK("pkg build deterministic (sha256 identical)",
            file_sha256("/tmp/ut1.pkg", h1) && file_sha256("/tmp/ut2.pkg", h2) && !memcmp(h1, h2, 32));
        CHK("pkg extract dst-is-file rejected", eng_pkg_extract("/tmp/ut1.pkg", "/tmp/ut-dstfile.bin", NULL, NULL, NULL, err, sizeof err) == 0);
        CHK("pkg extract dst-is-file untouched", file_eq("/tmp/ut-dstfile.bin", "/tmp/ut-keepme.ref"));
        {   /* kraken decoder: garbage/empty/undersized inputs rejected cleanly */
            uint8_t kjunk[64]; char kerr[128];
            memset(kjunk, 0xA5, sizeof kjunk);
            CHK("kraken garbage rejected",
                eng_kraken_decompress(kjunk, sizeof kjunk, kjunk, sizeof kjunk, sizeof kjunk, kerr, sizeof kerr) == 0);
            CHK("kraken empty rejected",
                eng_kraken_decompress(NULL, 0, kjunk, sizeof kjunk, 0, kerr, sizeof kerr) == 0);
            CHK("kraken small dst rejected",
                eng_kraken_decompress(kjunk, sizeof kjunk, kjunk, 8, 4096, kerr, sizeof kerr) == 0);
            CHK("kraken error describes itself", strstr(kerr, "kraken") != NULL);
            {   /* checksum quanta (b1 bit7): BE24 want precedes the
                 * payload; want == crc32(payload)&0xFFFFFF (IEEE).
                 * Model from Update 10 (ooz DecodeStep + ELF handler
                 * study; ref encoder never emits checksums, so these
                 * pin the assumed semantics against regression). */
                static const uint8_t kc_ok[] = {
                    0x0C, 0x86,             /* block hdr: checksums ON */
                    0x00, 0x00, 0x04,       /* quantum hdr: comp-1 = 4 */
                    0x44, 0x64, 0x36,       /* want=crc32("HELLO")&0xFFFFFF */
                    'H','E','L','L','O' };
                static const uint8_t kc_bad[] = {
                    0x0C, 0x86,
                    0x00, 0x00, 0x04,
                    0x44, 0x64, 0x37,       /* want ^ 1 */
                    'H','E','L','L','O' };
                static const uint8_t kc_off[] = {
                    0x0C, 0x06,             /* checksums OFF: no want */
                    0x00, 0x00, 0x04,
                    'H','E','L','L','O' };
                uint8_t kout[16];
                CHK("kraken checksum quantum ok",
                    eng_kraken_decompress(kc_ok, sizeof kc_ok, kout, sizeof kout, 5, kerr, sizeof kerr) == 1 &&
                    memcmp(kout, "HELLO", 5) == 0);
                CHK("kraken checksum mismatch rejected",
                    eng_kraken_decompress(kc_bad, sizeof kc_bad, kout, sizeof kout, 5, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: quantum checksum mismatch") == 0);
                CHK("kraken checksums-off quantum ok",
                    eng_kraken_decompress(kc_off, sizeof kc_off, kout, sizeof kout, 5, kerr, sizeof kerr) == 1 &&
                    memcmp(kout, "HELLO", 5) == 0);
            {   /* unsupported substream chunk types 6/7 rejected
                 * (valid types 0-5 all implemented; smoke fixtures
                 * cover tANS/Type12-type2/RLE/scaled paths). */
                static const uint8_t kt6[] = {
                    0x0C, 0x06, 0x00, 0x00, 0x04,
                    0x60, 0x00, 0x00, 0x00, 0x00 };
                static const uint8_t kt7[] = {
                    0x0C, 0x06, 0x00, 0x00, 0x04,
                    0x70, 0x00, 0x00, 0x00, 0x00 };
                uint8_t kout2[16];
                CHK("kraken substream type 6 rejected",
                    eng_kraken_decompress(kt6, sizeof kt6, kout2, sizeof kout2, 16, kerr, sizeof kerr) == 0 &&
                    strstr(kerr, "substream type") != NULL);
                CHK("kraken substream type 7 rejected",
                    eng_kraken_decompress(kt7, sizeof kt7, kout2, sizeof kout2, 16, kerr, sizeof kerr) == 0 &&
                    strstr(kerr, "substream type") != NULL);
            }
            }
            {   /* deterministic mutation fuzz (R9): encoder-seeded
                 * stream mutated in-memory (fixed xorshift seed);
                 * contract = clean accept/reject, never a crash. */
                static uint64_t fs = 0x2545F4914F6CDD1Dull;
                uint8_t fsrc[4096], fenc[8192], fmut[8192], fout[4096];
                size_t flen = 0; int fok = 0, fi;
                for (fi = 0; fi < 4096; fi++) fsrc[fi] = (uint8_t)(fi * 7 + (fi >> 3));
                if (eng_kraken_compress(fsrc, sizeof fsrc, fenc, sizeof fenc,
                                        &flen, 0, kerr, sizeof kerr)) {
                    for (fi = 0; fi < 4000; fi++) {
                        uint64_t r = fs; size_t mlen = flen, k;
                        r ^= r << 13; r ^= r >> 7; r ^= r << 17; fs = r;
                        memcpy(fmut, fenc, flen);
                        for (k = 0; k < 1 + (r % 8); k++) {
                            uint64_t u = fs;
                            u ^= u << 13; u ^= u >> 7; u ^= u << 17; fs = u;
                            if (mlen) fmut[u % mlen] ^= (uint8_t)(1u << ((u >> 8) % 8));
                            if (((u >> 16) % 4) == 0 && mlen > 1) mlen = 1 + (u % mlen);
                        }
                        if (eng_kraken_decompress(fmut, mlen, fout, sizeof fout,
                                                  sizeof fsrc, kerr, sizeof kerr)) fok++;
                    }
                }
                CHK("mutation fuzz: encoder seed built", flen > 0);
                CHK("mutation fuzz: 4000 cases clean, some decode", fok > 0);
            }
        }
        {   /* Onix Kraken framing — every vector/rule transcribed from the
             * reference decoder (docs/EMBEDDED_MODULES.md, mod-b VAs) */
            char kerr[128]; size_t half;
            /* classifier (ref 0x75d00): dst_len must be 1..0x40000 */
            CHK("onix classify: dst 0 rejected",
                eng_kraken_onix_classify(0, 0, 0, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block of this length is not a Kraken block") == 0);
            CHK("onix classify: dst 0x40001 rejected",
                eng_kraken_onix_classify(0x40001, 0x80000, 0x40000, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block of this length is not a Kraken block") == 0);
            CHK("onix classify: dst 0x40000 ok, half=0x20000",
                eng_kraken_onix_classify(0x40000, 0x20000, 0x20000, 0, &half, kerr, sizeof kerr) == 1 &&
                half == 0x20000);
            CHK("onix classify: short single half ok",
                eng_kraken_onix_classify(0x1234, 0x1000, 0x1000, 0, &half, kerr, sizeof kerr) == 1 &&
                half == 0x1234);
            CHK("onix classify: span 0 with half-span rejected",
                eng_kraken_onix_classify(0x40000, 0, 0x1000, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block stored in no bytes is not a sparse block") == 0);
            CHK("onix classify: sparse zero half ok",
                eng_kraken_onix_classify(0x40000, 0, 0, 0, &half, kerr, sizeof kerr) == 1 && half == 0);
            CHK("onix classify: sparse with flags rejected (ref 0x75d74)",
                eng_kraken_onix_classify(0x40000, 0, 0, 1, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block stored in no bytes is not a sparse block") == 0);
            CHK("onix classify: span > 0x80000 rejected",
                eng_kraken_onix_classify(0x40000, 0x80001, 0x80001, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
            CHK("onix classify: chunk < half span rejected",
                eng_kraken_onix_classify(0x40000, 0x100, 0x2000, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
            CHK("onix classify: odd half rejected",
                eng_kraken_onix_classify(0x20000, 0x2000, 0x1000, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "kraken: unexpected odd half") == 0);
            /* half-payload header (ref 0x75ed0) */
            {
                uint8_t blk[64]; eng_kraken_onix_hdr h;
                memset(blk, 0, sizeof blk);
                memcpy(blk, "SEED1234", 8);
                blk[8] = 0x8c;                    /* excess = 0x0c, 1-byte form */
                CHK("onix blockhdr: 1-byte excess ok",
                    eng_kraken_onix_blockhdr(blk, 64, 1, &h, kerr, sizeof kerr) == 1 &&
                    h.hdr_len == 9 && h.excess_len == 12 && !memcmp(h.seed, "SEED1234", 8));
                blk[8] = 0xad; blk[9] = 0x00;     /* excess = 0x2d (+0<<5), 2-byte form */
                CHK("onix blockhdr: 2-byte excess ok",
                    eng_kraken_onix_blockhdr(blk, 64, 1, &h, kerr, sizeof kerr) == 1 &&
                    h.hdr_len == 10 && h.excess_len == 0x2d);
                blk[8] = 0xc0;                    /* H0 > 0xBF */
                CHK("onix blockhdr: H0>0xBF -> excess framing",
                    eng_kraken_onix_blockhdr(blk, 64, 1, &h, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: expected the excess framing") == 0);
                blk[8] = 0xb0;                    /* excess = 0x30 > 21-9 */
                CHK("onix blockhdr: excess overrun",
                    eng_kraken_onix_blockhdr(blk, 21, 1, &h, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: excess overruns the chunk") == 0);
                CHK("onix blockhdr: span<8 -> truncated seed",
                    eng_kraken_onix_blockhdr(blk, 7, 1, &h, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: truncated seed") == 0);
                CHK("onix blockhdr: span<0x15 -> chunk too short",
                    eng_kraken_onix_blockhdr(blk, 0x14, 1, &h, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: chunk too short") == 0);
            }
            /* array header (ref 0x77d30) */
            {
                uint8_t arr[32]; size_t used, sz; int ent;
                memset(arr, 0xAB, sizeof arr);
                arr[0] = 0x00; arr[1] = 0x00; arr[2] = 0x10;   /* type 0, 3-byte size=0x10 */
                CHK("onix arrayhdr: type0 3-byte ok",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 1 &&
                    used == 3 + 0x10 && sz == 0x10 && ent == 0);
                arr[0] = 0x80; arr[1] = 0x08;                   /* type 0, bit7 form size=8 */
                CHK("onix arrayhdr: type0 2-byte ok",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 1 &&
                    used == 2 + 8 && sz == 8);
                arr[0] = 0x05;                                  /* type 0, b0 in [4,0xF] band -> bad array size */
                CHK("onix arrayhdr: b0=5 -> bad array size",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: bad array size") == 0);
                arr[0] = 0x05;
                CHK("onix arrayhdr: type0 avail=2 b0=5 -> truncated (precedence)",
                    eng_kraken_onix_arrayhdr(arr, 2, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: truncated array") == 0);
                arr[0] = 0x00; arr[1] = 0x00; arr[2] = 0x10;
                CHK("onix arrayhdr: type0 size>half rejected",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x8, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: array overruns its chunk") == 0);
                arr[0] = 0x10;                                  /* type 1 */
                CHK("onix arrayhdr: type 1 unsupported",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: unsupported array type") == 0);
                CHK("onix arrayhdr: avail<2 -> truncated array",
                    eng_kraken_onix_arrayhdr(arr, 32, 31, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: truncated array") == 0);
                /* type 2, 5-byte form (ref 0x77dc9): b0=0x20, W=BE32(00 3C 00 09)
                 * -> v_lo=9 (payload), v_hi=15 (out_len-1); valid pairs payload */
                static const uint8_t pairfull[] = {0x00, 0x8a, 0x09, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00};
                arr[0] = 0x20; arr[1] = 0x00; arr[2] = 0x3C; arr[3] = 0x00; arr[4] = 0x09;
                memcpy(arr + 5, pairfull, sizeof pairfull);
                CHK("onix arrayhdr: type2 5-byte valid payload",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 1 &&
                    used == 14 && sz == 16 && ent == 1);
                arr[5] = 0x80;   /* payload bit7 set -> builder error propagates */
                CHK("onix arrayhdr: type2 builder error propagates",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: unsupported Huffman table form") == 0);
                arr[1] = 0x00; arr[2] = 0xC8; arr[3] = 0x00; arr[4] = 0x64;  /* v_lo=100 > v_hi=50 */
                CHK("onix arrayhdr: type2 v_lo>v_hi -> bad Huffman array size",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: bad Huffman array size") == 0);
                arr[0] = 0x2F; arr[4] = 0x00;                   /* v_hi=0x3C000 >= half 0x20000 */
                CHK("onix arrayhdr: type2 v_hi>=half -> bad Huffman array size",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: bad Huffman array size") == 0);
                arr[0] = 0x20; arr[1] = 0x03; arr[2] = 0x20; arr[3] = 0x00; arr[4] = 0x64;  /* v_lo=100 > avail-5 */
                CHK("onix arrayhdr: type2 table overrun -> bad Huffman array size",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: bad Huffman array size") == 0);
                /* type 2, compact 3-byte form (ref 0x77e81): b0=0xA0,B1=0x18,B2=9
                 * -> q=9 (payload), pv=15 (out_len-1); valid pairs payload */
                arr[0] = 0xA0; arr[1] = 0x18; arr[2] = 0x09;
                memcpy(arr + 3, pairfull, sizeof pairfull);
                CHK("onix arrayhdr: type2 compact valid payload",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 1 &&
                    used == 12 && sz == 16 && ent == 1);
                arr[30] = 0xA1;
                CHK("onix arrayhdr: type2 compact avail<3 -> truncated array",
                    eng_kraken_onix_arrayhdr(arr, 32, 30, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: truncated array") == 0);
                arr[0] = 0xAF; arr[1] = 0xFF; arr[2] = 0xFF;   /* q=1023, pv=2046 >= half 0x400 */
                CHK("onix arrayhdr: type2 compact pv>=half -> bad Huffman array size",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x400, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: bad Huffman array size") == 0);
                CHK("onix huffbuild: len 0 -> empty table",
                    eng_kraken_onix_huffbuild(arr, 0, 8, NULL, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: empty Huffman table") == 0);
                {
                    static const uint8_t v_bit7[] = {0x80, 0x00};
                    static const uint8_t v_empty[] = {0x00, 0x00};
                    static const uint8_t v_single2[] = {0x00, 0x50};
                    static const uint8_t v_f3[] = {0x00, 0xa8, 0x00, 0x00};
                    static const uint8_t v_code11[] = {0x00, 0xa2, 0x0d, 0xa1, 0x00, 0x00, 0x00};
                    static const uint8_t v_incomp[] = {0x00, 0x92, 0x08, 0x84, 0x80, 0x00, 0x00};
                    static const uint8_t v_over[] = {0x00, 0xca, 0x09, 0x08, 0x86, 0x00, 0x00};
                    static const uint8_t v_badrun[] = {0x48, 0x00};
                    static const uint8_t v_badsplit[] = {0x00, 0x8a, 0x09, 0x08, 0xff, 0xff, 0x00, 0x00};
                    static const uint8_t v_trunc[] = {0x00, 0x8a, 0x09, 0x08, 0x01};
                    static const uint8_t v_meet[] = {0x00, 0x8a, 0x09, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
                    static const uint8_t v_single_v[] = {0x00, 0x50, 0x40};
                    static const uint8_t v_runs_v[] = {0x48, 0x1f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xd2, 0x01, 0x00, 0x40, 0x20, 0xc0};
                    uint8_t hdst[16]; int hall, hi;
                    CHK("onix huffbuild: bit7 -> unsupported form",
                        eng_kraken_onix_huffbuild(v_bit7, sizeof v_bit7, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: unsupported Huffman table form") == 0);
                    CHK("onix huffbuild: count8=0 pairs -> empty table",
                        eng_kraken_onix_huffbuild(v_empty, sizeof v_empty, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: empty Huffman table") == 0);
                    CHK("onix huffbuild: single-symbol len 2 -> wrong size",
                        eng_kraken_onix_huffbuild(v_single2, sizeof v_single2, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: single-symbol Huffman table has the wrong size") == 0);
                    memset(hdst, 0, sizeof hdst);
                    {
                        /* PAIRS count=2, f3=0, only one record present:
                         * second record reads past the 3-byte table.
                         * Ref traps; port must reject as overrun (R13;
                         * pre-fix zero-fill completed the Kraft sum). */
                        static const uint8_t htrunc[] = { 0x00, 0x82, 0x08 };
                        uint8_t hdst2[16];
                        CHK("onix huffbuild: truncated pairs -> overruns",
                            eng_kraken_onix_huffbuild(htrunc, sizeof htrunc, 16, hdst2, kerr, sizeof kerr) == 0 &&
                            strcmp(kerr, "kraken: Huffman table overruns") == 0);
                    }
                    CHK("onix huffbuild: single-symbol len 3 fills dst",
                        eng_kraken_onix_huffbuild(v_single_v, sizeof v_single_v, 16, hdst, kerr, sizeof kerr) == 1);
                    hall = 1;
                    for (hi = 0; hi < 16; hi++) if (hdst[hi] != 0x41) hall = 0;
                    CHK("onix huffbuild: single-symbol bytes are 0x41", hall == 1);
                    CHK("onix huffbuild: f3=5 -> bad Huffman table",
                        eng_kraken_onix_huffbuild(v_f3, sizeof v_f3, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad Huffman table") == 0);
                    CHK("onix huffbuild: len code 11 -> bad code length",
                        eng_kraken_onix_huffbuild(v_code11, sizeof v_code11, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad Huffman code length") == 0);
                    CHK("onix huffbuild: Kraft 3/4 -> incomplete",
                        eng_kraken_onix_huffbuild(v_incomp, sizeof v_incomp, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: incomplete Huffman code") == 0);
                    CHK("onix huffbuild: 3x len1 -> oversubscribed",
                        eng_kraken_onix_huffbuild(v_over, sizeof v_over, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: oversubscribed Huffman code") == 0);
                    CHK("onix huffbuild: runs z>=8 -> bad table run",
                        eng_kraken_onix_huffbuild(v_badrun, sizeof v_badrun, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad Huffman table run") == 0);
                    CHK("onix huffbuild: nA past end -> bad split",
                        eng_kraken_onix_huffbuild(v_badsplit, sizeof v_badsplit, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad Huffman split") == 0);
                    CHK("onix huffbuild: short split -> truncated array",
                        eng_kraken_onix_huffbuild(v_trunc, sizeof v_trunc, 8, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: truncated Huffman array") == 0);
                    CHK("onix huffbuild: A unconsumed -> streams do not meet",
                        eng_kraken_onix_huffbuild(v_meet, sizeof v_meet, 3, NULL, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: Huffman streams do not meet") == 0);
                    {
                        static const uint8_t v_pairs2[] = {0x00, 0x8a, 0x09, 0x08, 0x01, 0x00, 0x00, 0x00, 0x1f};
                        memset(hdst, 0, sizeof hdst);
                        CHK("onix huffbuild: pairs table + split decodes",
                            eng_kraken_onix_huffbuild(v_pairs2, sizeof v_pairs2, 16, hdst, kerr, sizeof kerr) == 1);
                    }
                    hall = 1;
                    for (hi = 0; hi < 16; hi++) if (hdst[hi] != (uint8_t)((hi % 3 == 1) ? 0x42 : 0x41)) hall = 0;
                    CHK("onix huffbuild: pairs split bytes round-robin", hall == 1);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix huffbuild: runs table + split decodes",
                        eng_kraken_onix_huffbuild(v_runs_v, sizeof v_runs_v, 3, hdst, kerr, sizeof kerr) == 1);
                    CHK("onix huffbuild: runs split bytes [0,1,2]",
                        hdst[0] == 0 && hdst[1] == 1 && hdst[2] == 2);
                }
                {
                    /* lenstream (ref 0x780b0) */
                    static const uint8_t lb[] = {5, 9, 0xFF};
                    static const uint8_t esc_z0[] = {0x80};
                    static const uint8_t esc_ff[] = {0xFF};
                    static const uint8_t esc_z1[] = {0x40, 0x00};
                    static const uint8_t esc_z12[] = {0x00, 0x08, 0x00, 0x00};
                    static const uint8_t esc_zero[] = {0x00, 0x00};
                    eng_kraken_onix_lenctx lc; size_t lv, lp;
                    memset(&lc, 0, sizeof lc);
                    lc.src = lb; lc.len = sizeof lb;
                    CHK("onix lenstream: byte len 5+3",
                        eng_kraken_onix_lenstream(&lc, 0, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 8 && lp == 1);
                    CHK("onix lenstream: byte len 9+3+14 (match base)",
                        eng_kraken_onix_lenstream(&lc, 1, 14, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 26 && lp == 2);
                    CHK("onix lenstream: pos>=len -> length missing",
                        eng_kraken_onix_lenstream(&lc, 3, 0, &lv, &lp, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: length missing") == 0);
                    lc.rd[0].src = esc_z0; lc.rd[0].len = 1;
                    CHK("onix lenstream: escape#1 (rd0) z=0 -> 258",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 258 && lp == 3);
                    lc.rd[1].src = esc_ff; lc.rd[1].len = 1;
                    CHK("onix lenstream: escape#2 (rd1) z=0 info63 -> 321",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 321);
                    memset(&lc, 0, sizeof lc);
                    lc.src = lb; lc.len = sizeof lb;
                    lc.rd[0].src = esc_z1; lc.rd[0].len = 2;
                    CHK("onix lenstream: escape z=1 -> 322",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 322);
                    memset(&lc, 0, sizeof lc);
                    lc.src = lb; lc.len = sizeof lb;
                    lc.rd[0].src = esc_z12; lc.rd[0].len = 4;
                    CHK("onix lenstream: escape z=12 -> 262338",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == (size_t)((1u << 18) + 0xC2u));
                    memset(&lc, 0, sizeof lc);
                    lc.src = lb; lc.len = sizeof lb;
                    lc.rd[0].src = esc_zero; lc.rd[0].len = 2;
                    CHK("onix lenstream: escape z>=13 -> bad length code",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad length code") == 0);
                    memset(&lc, 0, sizeof lc);
                    lc.src = lb; lc.len = sizeof lb;
                    lc.rd[0].src = esc_z0; lc.rd[0].len = 1;
                    lc.rd[0].start = 1; lc.rd[0].dir = 1;
                    CHK("onix lenstream: escape backward reader -> 258",
                        eng_kraken_onix_lenstream(&lc, 2, 0, &lv, &lp, kerr, sizeof kerr) == 1 &&
                        lv == 258);
                }
                {
                    /* offstream (ref 0x78620) */
                    eng_kraken_onix_offctx oc;
                    static const uint8_t cb0[] = {0x00};
                    static const uint8_t cb0f[] = {0x0F};
                    static const uint8_t cbbad[] = {0xD8};
                    static const uint8_t cbhi[] = {0xF0};
                    static const uint8_t rdzero[] = {0x00, 0x00, 0x00, 0x00};
                    static const uint8_t rd80[] = {0x80};
                    static const uint8_t rdf0[] = {0xF0};
                    uint8_t cb100[100];
                    memset(cb100, 0, sizeof cb100);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0; oc.total = 1; oc.dir = 1;
                    oc.rd[0].src = rdzero; oc.rd[0].len = 4;
                    CHK("onix offstream: B byte 0x00 -> offset 0",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 &&
                        oc.offsets[0] == 0 && oc.done == 1 && oc.last_batch == 1);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0f; oc.total = 1; oc.dir = 1;
                    oc.rd[0].src = rdzero; oc.rd[0].len = 4;
                    CHK("onix offstream: B byte 0x0F info0 -> 22",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 && oc.offsets[0] == 22);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0f; oc.total = 1; oc.dir = 1;
                    oc.rd[0].src = rd80; oc.rd[0].len = 1;
                    CHK("onix offstream: B byte 0x0F info1 -> 23",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 && oc.offsets[0] == 23);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0f; oc.total = 1; oc.dir = 1;
                    oc.rd[0].src = rd80; oc.rd[0].len = 1;
                    oc.rd[0].start = 1; oc.rd[0].dir = 1;
                    CHK("onix offstream: B backward reader info1 -> 23",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 && oc.offsets[0] == 23);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cbbad; oc.total = 1; oc.dir = 1;
                    CHK("onix offstream: B byte 0xD8 -> bad offset code",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: bad offset code") == 0 && oc.done == 0);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0; oc.total = 1; oc.dir = 0;
                    oc.rd[0].src = rdzero; oc.rd[0].len = 4;
                    CHK("onix offstream: A byte 0x00 -> offset 8",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 && oc.offsets[0] == 8);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb0f; oc.total = 1; oc.dir = 0;
                    oc.rd[0].src = rdf0; oc.rd[0].len = 1;
                    CHK("onix offstream: A byte 0x0F info15 -> 263",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 && oc.offsets[0] == 263);
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cbhi; oc.total = 1; oc.dir = 0;
                    CHK("onix offstream: A byte 0xF0 -> offset beyond a block",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: offset beyond a block") == 0);
                    memset(&oc, 0, sizeof oc);
                    {
                        static const uint8_t cb2[] = {0x0F, 0x0F};
                        oc.codebuf = cb2; oc.total = 2; oc.dir = 1;
                        oc.rd[0].src = rdzero; oc.rd[0].len = 4;
                        oc.rd[1].src = rd80; oc.rd[1].len = 1;
                        CHK("onix offstream: readers alternate by entry",
                            eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 &&
                            oc.offsets[0] == 22 && oc.offsets[1] == 23);
                    }
                    memset(&oc, 0, sizeof oc);
                    oc.codebuf = cb100; oc.total = 100; oc.dir = 1;
                    oc.rd[0].src = rdzero; oc.rd[0].len = 4;
                    oc.rd[1].src = rdzero; oc.rd[1].len = 4;
                    CHK("onix offstream: batch clamps to 64",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 &&
                        oc.done == 64 && oc.last_batch == 64);
                    CHK("onix offstream: second batch 36",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 &&
                        oc.done == 100 && oc.last_batch == 36);
                    CHK("onix offstream: exhausted -> done state",
                        eng_kraken_onix_offstream(&oc, kerr, sizeof kerr) == 1 &&
                        oc.offsets[0] == 0xFFFFFFFFu && oc.finished == 1 && oc.last_batch == 1);
                    {
                        /* R14: multi-batch parity + mid-batch error
                         * state. dir0, code 0x00 (n=4): rd0 all-ones
                         * -> 248, rd1 all-zero -> 8. Batches start at
                         * global 0/64/128 (even -> rd0), so parity is
                         * batch-invariant. */
                        uint8_t ones[512];
                        uint8_t zeros[512];
                        memset(ones, 0xFF, sizeof ones);
                        memset(zeros, 0, sizeof zeros);
                        uint8_t cb130[130];
                        eng_kraken_onix_offctx oc2;
                        memset(cb130, 0, sizeof cb130);
                        memset(&oc2, 0, sizeof oc2);
                        oc2.rd[0].src = ones; oc2.rd[0].len = 512;
                        oc2.rd[1].src = zeros; oc2.rd[1].len = 512;
                        oc2.codebuf = cb130; oc2.total = 130; oc2.dir = 0;
                        CHK("onix offstream: mb batch1 parity values",
                            eng_kraken_onix_offstream(&oc2, kerr, sizeof kerr) == 1 &&
                            oc2.done == 64 && oc2.last_batch == 64 &&
                            oc2.offsets[0] == 248 && oc2.offsets[1] == 8 &&
                            oc2.offsets[62] == 248 && oc2.offsets[63] == 8 && !oc2.finished);
                        CHK("onix offstream: mb batch2 starts on rd0",
                            eng_kraken_onix_offstream(&oc2, kerr, sizeof kerr) == 1 &&
                            oc2.done == 128 && oc2.last_batch == 64 &&
                            oc2.offsets[0] == 248 && oc2.offsets[1] == 8 && !oc2.finished);
                        CHK("onix offstream: mb partial batch 2",
                            eng_kraken_onix_offstream(&oc2, kerr, sizeof kerr) == 1 &&
                            oc2.done == 130 && oc2.last_batch == 2 &&
                            oc2.offsets[0] == 248 && oc2.offsets[1] == 8 && !oc2.finished);
                        CHK("onix offstream: mb exhausted -> sentinel",
                            eng_kraken_onix_offstream(&oc2, kerr, sizeof kerr) == 1 &&
                            oc2.finished == 1 && oc2.offsets[0] == 0xFFFFFFFFu &&
                            oc2.last_batch == 1 && oc2.done == 130);
                    }
                    {
                        /* R14: error mid-batch-2: done/scratch/
                         * last_batch/finished untouched, ring[0..5]
                         * written, failing entry untouched. */
                        uint8_t cb130[130];
                        eng_kraken_onix_offctx oc3;
                        memset(cb130, 0, sizeof cb130);
                        cb130[70] = 0xD8; /* dir1: > 0xD7 */
                        memset(&oc3, 0, sizeof oc3);
                        oc3.rd[0].src = rdzero; oc3.rd[0].len = 4;
                        oc3.rd[1].src = rdzero; oc3.rd[1].len = 4;
                        oc3.codebuf = cb130; oc3.total = 130; oc3.dir = 1;
                        CHK("onix offstream: err setup batch1",
                            eng_kraken_onix_offstream(&oc3, kerr, sizeof kerr) == 1 &&
                            oc3.done == 64 && oc3.last_batch == 64);
                        oc3.offsets[6] = 0xDEADBEEFu;
                        oc3.scratch = 12345;
                        CHK("onix offstream: mid-batch error state",
                            eng_kraken_onix_offstream(&oc3, kerr, sizeof kerr) == 0 &&
                            strcmp(kerr, "kraken: bad offset code") == 0 &&
                            oc3.done == 64 && oc3.last_batch == 64 &&
                            oc3.scratch == 12345 && !oc3.finished &&
                            oc3.offsets[0] == 0 && oc3.offsets[5] == 0 &&
                            oc3.offsets[6] == 0xDEADBEEFu);
                    }

                }
                {
                    /* halfdecode (ref 0x75ed0) */
                    static uint8_t hdst[0x40000];
                    static uint8_t hscr[0x38000];
                    /* plain literal+match halves, excess=0 */
                    static const uint8_t hs1[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x02,0x02,0x02,
                        0x00,0x00,0x00, 0x80,0x00 };
                    /* delta literals: bytes are target-prev[8-k] deltas */
                    static const uint8_t hs2[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,0x0E,0x1D,0x10,0x1F,
                        0x80,0x02,0x02,0x02,
                        0x00,0x00,0x00, 0x80,0x00 };
                    static const uint8_t hs_trail[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x06,'a','b','c','d','e','f',
                        0x80,0x01,0x02,
                        0x00,0x00,0x00, 0x80,0x00 };
                    static const uint8_t hs_trailbad[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x05,'a','b','c','d','e',
                        0x80,0x01,0x02,
                        0x00,0x00,0x00, 0x80,0x00 };
                    static const uint8_t hs_len1[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x08,'1','2','3','4','5','6','7','8',
                        0x80,0x01,0x03,
                        0x00,0x00,0x00, 0x80,0x01,0x05 };
                    static const uint8_t hs_lenm[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x02,'X','Y',
                        0x80,0x01,0x3C,
                        0x00,0x00,0x00, 0x80,0x01,0x00 };
                    static const uint8_t hs_ring[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x02,0xC2,0x02,
                        0x80, 0x80,0x01,0x08, 0x80,0x00, 0x00 };
                    static const uint8_t hs_seedless[] = {
                        0x00,
                        0x80,0x08,'1','2','3','4','5','6','7','8',
                        0x80,0x01,0x03,
                        0x00,0x00,0x00, 0x80,0x01,0x05 };
                    static const uint8_t hs_frame[] = {
                        'S','E','E','D','S','E','E','D', 0xC0,
                        0,0,0,0, 0,0,0,0, 0,0,0,0 };
                    static const uint8_t hs_short[] = {
                        'S','E','E','D','S','E','E','D', 0,0,0,0 };
                    static const uint8_t hs_over[] = {
                        'S','E','E','D','S','E','E','D', 0x1F,
                        0,0,0,0, 0,0,0,0, 0,0,0,0 };
                    static const uint8_t hs_unsup[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x10,0,0,0,0,0,0,0,0,0,0,0 };
                    static const uint8_t hs_truncarr[] = {
                        'S','E','E','D','S','E','E','D', 0x0B,
                        0,0,0,0, 0,0,0,0, 0,0,0,0 };
                    static const uint8_t hs_overrun[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x64,0,0,0,0,0,0,0,0,0,0 };
                    static const uint8_t hs_litov[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x02,'a','b',
                        0x80,0x01,0x03,
                        0x00,0x00,0x00, 0x80,0x01,0x05 };
                    static const uint8_t hs_moob[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x01,0xC2,
                        0x80, 0x80,0x01,0x00, 0x80,0x00, 0x00 };
                    static const uint8_t hs_omiss[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x01,0xC2,
                        0x00,0x00,0x00, 0x80,0x00 };
                    static const uint8_t hs_unused[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x02,0x02,0x02,
                        0x00,0x00,0x00, 0x80,0x01,0x00 };
                    static const uint8_t hs_offmeet[] = {
                        'S','E','E','D','S','E','E','D', 0x01,
                        0x80,0x03,'a','b','c',
                        0x80,0x01,0x02,
                        0x00,0x00,0x00, 0x80,0x00, 0x00, 0x00 };
                    static const uint8_t hs_excmeet[] = {
                        'S','E','E','D','S','E','E','D', 0x01,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x02,0x02,0x02,
                        0x00,0x00,0x00, 0x80,0x00, 0x00 };
                    static const uint8_t hs_raw[] = {
                        '0','1','2','3','4','5','6','7',
                        '8','9','A','B','C','D','E','F' };
                    static const uint8_t hs_ent[] = {
                        0x20,0x00,0x1C,0x00,0x03, 0x00,0x50,0x40, 0x00 };
                    static uint8_t hespan[279];
                    static uint8_t hexp[268];
                    size_t hi;

                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: plain lit+match",
                        eng_kraken_onix_halfdecode(hs1, sizeof hs1, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "SEEDSEEDabEDcdED", 16) == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: delta literals (flagB)",
                        eng_kraken_onix_halfdecode(hs2, sizeof hs2, hdst, 16, 0, 16, 1, 1, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "SEEDSEEDabEDcdED", 16) == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: trailing literals",
                        eng_kraken_onix_halfdecode(hs_trail, sizeof hs_trail, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "SEEDSEEDabEDcdef", 16) == 0);
                    CHK("onix halfdecode: trailing mismatch",
                        eng_kraken_onix_halfdecode(hs_trailbad, sizeof hs_trailbad, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: trailing literals do not fill the half") == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: arr3 plain literal length",
                        eng_kraken_onix_halfdecode(hs_len1, sizeof hs_len1, hdst, 18, 0, 18, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "SEEDSEED1234567812", 18) == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: arr3 plain match length + trailing",
                        eng_kraken_onix_halfdecode(hs_lenm, sizeof hs_lenm, hdst, 27, 0, 27, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        hdst[25] == 'X' && hdst[26] == 'Y' &&
                        memcmp(hdst, "SEEDSEEDSEEDSEEDSEEDSEED", 24) == 0 &&
                        hdst[24] == 'S');
                    memset(hdst, 0, sizeof hdst);
                    {
                        /* R15: toggle is exact ==0x80 (ref 0x76243
                         * cmp/sete): 0x81 is NOT skipped, parses as
                         * slot2 type0 size 0x180 > cap -> overruns. */
                        uint8_t hs81[sizeof hs_ring];
                        memcpy(hs81, hs_ring, sizeof hs_ring);
                        hs81[19] = 0x81; /* the toggle position */
                        CHK("onix halfdecode: toggle 0x81 not skipped",
                            eng_kraken_onix_halfdecode(hs81, sizeof hs81, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                            strcmp(kerr, "kraken: array overruns its chunk") == 0);
                    }
                    {
                        /* R16 precedence A: litlen escape (arr3=0xFF,
                         * zero trailer bits -> z>=13) errors BEFORE
                         * the offstream refill (slot2 code 0xF0 dir0
                         * would say "offset beyond a block"). Ref:
                         * escape at 0x76cbf precedes refill 0x76838. */
                        static const uint8_t hsescA[] = {
                            'S','E','E','D','S','E','E','D', 0x00,
                            0x00,0x00,0x04,'a','b','c','d',
                            0x00,0x00,0x01,0xC3,
                            0x00,0x00,0x01,0xF0,
                            0x00,0x00,0x01,0xFF };
                        CHK("onix halfdecode: litlen escape beats refill error",
                            eng_kraken_onix_halfdecode(hsescA, sizeof hsescA, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                            strcmp(kerr, "kraken: bad length code") == 0);
                        /* R16 precedence B: matchlen escape (arr3
                         * empty -> lenstream pos==len) errors BEFORE
                         * the offset bounds decision (dir1 code 0x00
                         * -> off 0 would say "match out of bounds").
                         * Ref: 0x7690a je escape precedes 0x76917. */
                        static const uint8_t hsescB[] = {
                            'S','E','E','D','S','E','E','D', 0x00,
                            0x00,0x00,0x04,'a','b','c','d',
                            0x00,0x00,0x01,0xFC,
                            0x80,
                            0x00,0x00,0x01,0x00,
                            0x00,0x00,0x00 };
                        CHK("onix halfdecode: matchlen escape beats bounds",
                            eng_kraken_onix_halfdecode(hsescB, sizeof hsescB, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                            strcmp(kerr, "kraken: length missing") == 0);
                    }
                    CHK("onix halfdecode: mode3 ring (variant B toggle)",
                        eng_kraken_onix_halfdecode(hs_ring, sizeof hs_ring, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "SEEDSEEDabEDcdED", 16) == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: seedless second half",
                        eng_kraken_onix_halfdecode(hs_seedless, sizeof hs_seedless, hdst, 0x2000A, 0x20000, 10, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst + 0x20000, "1234567812", 10) == 0);
                    /* escape literal length: arr3=[0xFF], excess=1,
                     * rd0 bits in trailer byte 0x80 (z=0,info=0 -> 258) */
                    memset(hespan, 0, sizeof hespan);
                    memcpy(hespan, "SEEDSEED", 8);
                    hespan[8] = 0x01;
                    hespan[9] = 0x81; hespan[10] = 0x02;
                    for (hi = 0; hi < 258; hi++) hespan[11 + hi] = (uint8_t)hi;
                    hespan[269] = 0x80; hespan[270] = 0x01; hespan[271] = 0x03;
                    hespan[275] = 0x80; hespan[276] = 0x01; hespan[277] = 0xFF;
                    hespan[278] = 0x80;
                    memset(hexp, 0, sizeof hexp);
                    memcpy(hexp, "SEEDSEED", 8);
                    for (hi = 0; hi < 258; hi++) hexp[8 + hi] = (uint8_t)hi;
                    hexp[266] = 250; hexp[267] = 251;
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: 0xFF escape literal length (258)",
                        eng_kraken_onix_halfdecode(hespan, sizeof hespan, hdst, 268, 0, 268, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, hexp, 268) == 0);
                    CHK("onix halfdecode: half overruns the block",
                        eng_kraken_onix_halfdecode(hs1, sizeof hs1, hdst, 8, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: half overruns the block") == 0);
                    CHK("onix halfdecode: half overruns (excess0; ref traps)",
                        eng_kraken_onix_halfdecode(hs1, sizeof hs1, hdst, 8, 0, 16, 0, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: half overruns the block") == 0);
                    CHK("onix halfdecode: bad excess framing",
                        eng_kraken_onix_halfdecode(hs_frame, sizeof hs_frame, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: expected the excess framing") == 0);
                    CHK("onix halfdecode: truncated seed",
                        eng_kraken_onix_halfdecode(hs_short, 5, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: truncated seed") == 0);
                    CHK("onix halfdecode: chunk too short",
                        eng_kraken_onix_halfdecode(hs_short, sizeof hs_short, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: chunk too short") == 0);
                    CHK("onix halfdecode: excess overruns the chunk",
                        eng_kraken_onix_halfdecode(hs_over, sizeof hs_over, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: excess overruns the chunk") == 0);
                    CHK("onix halfdecode: unsupported array type",
                        eng_kraken_onix_halfdecode(hs_unsup, sizeof hs_unsup, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: unsupported array type") == 0);
                    CHK("onix halfdecode: truncated array",
                        eng_kraken_onix_halfdecode(hs_truncarr, sizeof hs_truncarr, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: truncated array") == 0);
                    CHK("onix halfdecode: array overruns its chunk",
                        eng_kraken_onix_halfdecode(hs_overrun, sizeof hs_overrun, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: array overruns its chunk") == 0);
                    CHK("onix halfdecode: literal run overruns",
                        eng_kraken_onix_halfdecode(hs_litov, sizeof hs_litov, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: literal run overruns") == 0);
                    CHK("onix halfdecode: match out of bounds",
                        eng_kraken_onix_halfdecode(hs_moob, sizeof hs_moob, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: match out of bounds") == 0);
                    CHK("onix halfdecode: offset missing",
                        eng_kraken_onix_halfdecode(hs_omiss, sizeof hs_omiss, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: offset missing") == 0);
                    CHK("onix halfdecode: unused offsets or lengths",
                        eng_kraken_onix_halfdecode(hs_unused, sizeof hs_unused, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: unused offsets or lengths") == 0);
                    CHK("onix halfdecode: offset streams do not meet",
                        eng_kraken_onix_halfdecode(hs_offmeet, sizeof hs_offmeet, hdst, 13, 0, 13, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: offset streams do not meet") == 0);
                    CHK("onix halfdecode: excess streams do not meet",
                        eng_kraken_onix_halfdecode(hs_excmeet, sizeof hs_excmeet, hdst, 16, 0, 16, 1, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: excess streams do not meet") == 0);
                    memset(hdst, 0, sizeof hdst);
                    CHK("onix halfdecode: excess0 raw memcpy",
                        eng_kraken_onix_halfdecode(hs_raw, sizeof hs_raw, hdst, 16, 0, 16, 0, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                        memcmp(hdst, "0123456789ABCDEF", 16) == 0);
                    memset(hdst, 0, sizeof hdst);
                    /* R17: hs_ent has a trailing byte (span 9,
                     * consumed 8): ref compares consumed vs
                     * span_len (0x75fdf) -> rejects. (Pre-fix port
                     * compared vs half_len and accepted.) */
                    CHK("onix halfdecode: excess0 entropy trailing byte rejected",
                        eng_kraken_onix_halfdecode(hs_ent, sizeof hs_ent, hdst, 8, 0, 8, 0, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: entropy half has the wrong length or trailing bytes") == 0);
                    {
                        /* R17: raw type0, span 11 != half 8,
                         * consumed 11 == span -> accept. */
                        static const uint8_t hs_rawx[] = {
                            0x00,0x00,0x08,'1','2','3','4','5','6','7','8' };
                        memset(hdst, 0, sizeof hdst);
                        CHK("onix halfdecode: excess0 raw span>half accepted",
                            eng_kraken_onix_halfdecode(hs_rawx, sizeof hs_rawx, hdst, 8, 0, 8, 0, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 1 &&
                            memcmp(hdst, "12345678", 8) == 0);
                    }
                    CHK("onix halfdecode: excess0 wrong length",
                        eng_kraken_onix_halfdecode(hs_ent, sizeof hs_ent, hdst, 16, 0, 16, 0, 0, hscr, sizeof hscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: entropy half has the wrong length or trailing bytes") == 0);
                }

                {
                    /* blockdecode (ref 0x75d00 flow) */
                    static uint8_t bdst[0x40000];
                    static uint8_t bscr[0x38000];
                    static uint8_t bigspan[131083 + 28];
                    static uint8_t bexp[0x20012];
                    static const uint8_t bs1[] = {
                        'S','E','E','D','S','E','E','D', 0x00,
                        0x80,0x04,'a','b','c','d',
                        0x80,0x02,0x02,0x02,
                        0x00,0x00,0x00, 0x80,0x00 };
                    static const uint8_t bs_frame[] = {
                        'S','E','E','D','S','E','E','D', 0xC0,
                        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0 };
                    size_t bi;
                    int ballzero;

                    memset(bdst, 0xAB, sizeof bdst);
                    CHK("onix blockdecode: single half",
                        eng_kraken_onix_blockdecode(bs1, sizeof bs1, sizeof bs1, 2, bdst, 16, bscr, sizeof bscr, kerr, sizeof kerr) == 1 &&
                        memcmp(bdst, "SEEDSEEDabEDcdED", 16) == 0);
                    CHK("onix chunkword decode: single half",
                        eng_kraken_onix_chunkword_decode(bs1, sizeof bs1, (2u << 19) | (uint32_t)sizeof bs1, 16, bdst, bscr, sizeof bscr, kerr, sizeof kerr) == 1 &&
                        memcmp(bdst, "SEEDSEEDabEDcdED", 16) == 0);
                    /* R26-28: product-level unpack wrapper. */
                    CHK("onix unpack: bs1 via chunkword",
                        eng_kraken_onix_unpack(bs1, sizeof bs1, (2u << 19) | (uint32_t)sizeof bs1, 16, bdst, 16, kerr, sizeof kerr) == 1 &&
                        memcmp(bdst, "SEEDSEEDabEDcdED", 16) == 0);
                    {
                        size_t zi;
                        int uok;
                        memset(bdst, 0xAB, 100);
                        uok = eng_kraken_onix_unpack(NULL, 0, 0, 100, bdst, 100, kerr, sizeof kerr);
                        ballzero = (uok == 1);
                        for (zi = 0; zi < 100; zi++) if (bdst[zi]) ballzero = 0;
                        CHK("onix unpack: sparse zero-fill", ballzero);
                    }
                    CHK("onix unpack: dst_len 0 rejected by classifier",
                        eng_kraken_onix_unpack(bs1, sizeof bs1, (2u << 19) | (uint32_t)sizeof bs1, 0, bdst, 0, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block of this length is not a Kraken block") == 0);
                    CHK("onix unpack: small dst_cap rejected by wrapper",
                        eng_kraken_onix_unpack(bs1, sizeof bs1, (2u << 19) | (uint32_t)sizeof bs1, 16, bdst, 8, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: output buffer too small") == 0);
                    {
                        /* R29: deterministic mutation pin over the
                         * wired entry (external 50k ASan/UBSan run
                         * clean); exact success count for this seed.
                         * Fully sequenced RNG steps (compiler-proof). */
                        uint32_t ur = 0x9E3779B9u;
                        long uok = 0, uit;
                        uint8_t ubuf[64];
                        for (uit = 0; uit < 2000; uit++) {
                            size_t un = sizeof bs1, ui, udl, ucap;
                            uint32_t ucw;
                            unsigned umode, ucnt;
                            memcpy(ubuf, bs1, un);
                            ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                            umode = ur % 4;
                            switch (umode) {
                                case 0:
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    ui = ur % un;
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    ubuf[ui] ^= (uint8_t)(1u << (ur % 8));
                                    break;
                                case 1:
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    un = ur % (sizeof bs1 + 1);
                                    break;
                                case 2:
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    ucnt = ur % 4 + 1;
                                    for (ui = 0; ui < ucnt; ui++) {
                                        ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                        ubuf[ur % sizeof bs1] = (uint8_t)ur;
                                    }
                                    break;
                                default:
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    ui = ur % un;
                                    ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                    ubuf[ui] = (uint8_t)ur;
                                    if (un > 0) {
                                        ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                        un -= ur % 3;
                                    }
                                    break;
                            }
                            ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                            ucw = ur;
                            ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                            if ((ur & 1) && un) {
                                ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                                ucw = ((ur % 32u) << 19) | (uint32_t)(un & 0x7FFFFu);
                            }
                            ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                            udl = (size_t[]){0,1,16,100,0x20000,0x40000,0x40001}[ur % 7];
                            ur ^= ur << 13, ur ^= ur >> 17, ur ^= ur << 5;
                            ucap = udl + (ur % 64);
                            if (ucap > 0x40000) ucap = 0x40000;
                            memset(bdst, 0x5A, sizeof bdst);
                            if (eng_kraken_onix_unpack(ubuf, un, ucw, udl, bdst, ucap, kerr, sizeof kerr))
                                uok++;
                        }
                        CHK("onix unpack: 2000-case mutation pin", uok == 17);
                    }
                    CHK("onix chunkword decode: odd-half propagates",
                        eng_kraken_onix_chunkword_decode(bs1, sizeof bs1 + 1, (2u << 19) | (uint32_t)sizeof bs1, 16, bdst, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: unexpected odd half") == 0);
                    {
                        static const uint8_t cw_raw[16] = {
                            '0','1','2','3','4','5','6','7',
                            '8','9','A','B','C','D','E','F' };
                        CHK("onix chunkword decode: excess0 raw copy",
                            eng_kraken_onix_chunkword_decode(cw_raw, sizeof cw_raw, (uint32_t)sizeof cw_raw, 16, bdst, bscr, sizeof bscr, kerr, sizeof kerr) == 1 &&
                            memcmp(bdst, cw_raw, 16) == 0);
                    }
                    memset(bdst, 0xAB, sizeof bdst);
                    ballzero = 1;
                    CHK("onix blockdecode: sparse zero-fill",
                        eng_kraken_onix_blockdecode(bs1, 0, 0, 0, bdst, 100, bscr, sizeof bscr, kerr, sizeof kerr) == 1);
                    for (bi = 0; bi < 100; bi++) if (bdst[bi] != 0) ballzero = 0;
                    CHK("onix blockdecode: sparse bytes are zero", ballzero == 1);
                    CHK("onix blockdecode: sparse with flags rejected",
                        eng_kraken_onix_blockdecode(bs1, 0, 0, 1, bdst, 100, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block stored in no bytes is not a sparse block") == 0);
                    CHK("onix blockdecode: dst_len 0 rejected",
                        eng_kraken_onix_blockdecode(bs1, sizeof bs1, sizeof bs1, 2, bdst, 0, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block of this length is not a Kraken block") == 0);
                    CHK("onix blockdecode: dst_len 0x40001 rejected",
                        eng_kraken_onix_blockdecode(bs1, sizeof bs1, sizeof bs1, 2, bdst, 0x40001, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block of this length is not a Kraken block") == 0);
                    CHK("onix blockdecode: chunk too big rejected",
                        eng_kraken_onix_blockdecode(bs1, 0x80001, 0, 2, bdst, 16, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
                    CHK("onix blockdecode: chunk<half rejected",
                        eng_kraken_onix_blockdecode(bs1, 10, 20, 2, bdst, 16, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
                    CHK("onix blockdecode: unexpected odd half",
                        eng_kraken_onix_blockdecode(bs1, sizeof bs1 + 1, sizeof bs1, 2, bdst, 16, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: unexpected odd half") == 0);
                    CHK("onix blockdecode: half1 error precedes odd-half check",
                        eng_kraken_onix_blockdecode(bs_frame, sizeof bs_frame, sizeof bs_frame - 1, 2, bdst, 16, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: expected the excess framing") == 0);
                    /* two-half end-to-end: 128KiB trailing-only half#1
                     * + 18-byte half#2 (lit 8 + match 2 + trailing 8) */
                    memset(bigspan, 0, sizeof bigspan);
                    memcpy(bigspan, "SEEDSEED", 8);
                    bigspan[9] = 0x01; bigspan[10] = 0xFF; bigspan[11] = 0xF8;
                    for (bi = 0; bi < 0x1FFF8; bi++) bigspan[12 + bi] = (uint8_t)bi;
                    bigspan[131076] = 0x80;
                    bigspan[131081] = 0x80;
                    bigspan[131084] = 0x80; bigspan[131085] = 0x10;
                    memcpy(bigspan + 131086, "0123456789ABCDEF", 16);
                    bigspan[131102] = 0x80; bigspan[131103] = 0x01;
                    bigspan[131104] = 0x03;
                    bigspan[131108] = 0x80; bigspan[131109] = 0x01;
                    bigspan[131110] = 0x05;
                    memset(bexp, 0, sizeof bexp);
                    memcpy(bexp, "SEEDSEED", 8);
                    for (bi = 0; bi < 0x1FFF8; bi++) bexp[8 + bi] = (uint8_t)bi;
                    memcpy(bexp + 0x20000, "012345670189ABCDEF", 18);
                    memset(bdst, 0, sizeof bdst);
                    CHK("onix blockdecode: two-half end-to-end",
                        eng_kraken_onix_blockdecode(bigspan, sizeof bigspan, 131083, 0x12, bdst, 0x20012, bscr, sizeof bscr, kerr, sizeof kerr) == 1 &&
                        memcmp(bdst, bexp, 0x20012) == 0);
                    bigspan[131083] = 0xC0;
                    CHK("onix blockdecode: half2 error propagates",
                        eng_kraken_onix_blockdecode(bigspan, sizeof bigspan, 131083, 0x12, bdst, 0x20012, bscr, sizeof bscr, kerr, sizeof kerr) == 0 &&
                        strcmp(kerr, "kraken: expected the excess framing") == 0);
                }

                arr[0] = 0x7F; arr[1] = 0xFF;
            }
        }
        {   /* kraken encoder: compress -> decompress byte-exact roundtrips */
            char kerr[128];
            uint8_t *srcb = (uint8_t *)malloc(300000);
            uint8_t *compb = (uint8_t *)malloc(320000);
            uint8_t *decb = (uint8_t *)malloc(300000);
            size_t clen = 0, i;
            uint32_t rng = 0x12345678u;
            CHK("kraken encoder buffers", srcb && compb && decb);
            if (srcb && compb && decb) {
                /* text-like pattern, >256 KiB (multi-block, multi-chunk) */
                const char *pat = "Oodle Kraken streams use quanta, chunks and lanes.\n";
                size_t pn = strlen(pat);
                for (i = 0; i < 300000; i++) srcb[i] = (uint8_t)pat[i % pn];
                kerr[0] = 0;
                CHK("kraken compress text",
                    eng_kraken_compress(srcb, 300000, compb, 320000, &clen, 0, kerr, sizeof kerr) == 1);
                CHK("kraken text shrinks", clen < 300000);
                kerr[0] = 0;
                CHK("kraken roundtrip text",
                    eng_kraken_decompress(compb, clen, decb, 300000, 300000, kerr, sizeof kerr) == 1 &&
                    !memcmp(srcb, decb, 300000));
                /* incompressible (LCG) -> stored blocks */
                for (i = 0; i < 70000; i++) {
                    rng = rng * 1664525u + 1013904223u;
                    srcb[i] = (uint8_t)(rng >> 24);
                }
                kerr[0] = 0;
                CHK("kraken roundtrip random/stored",
                    eng_kraken_compress(srcb, 70000, compb, 320000, &clen, 9, kerr, sizeof kerr) == 1 &&
                    eng_kraken_decompress(compb, clen, decb, 70000, 70000, kerr, sizeof kerr) == 1 &&
                    !memcmp(srcb, decb, 70000));
                /* constant run -> long matches */
                memset(srcb, 0x5A, 200000);
                kerr[0] = 0;
                CHK("kraken roundtrip constant run",
                    eng_kraken_compress(srcb, 200000, compb, 320000, &clen, -4, kerr, sizeof kerr) == 1 &&
                    clen < 20000 &&
                    eng_kraken_decompress(compb, clen, decb, 200000, 200000, kerr, sizeof kerr) == 1 &&
                    !memcmp(srcb, decb, 200000));
                /* tiny inputs */
                srcb[0] = 'A';
                kerr[0] = 0;
                CHK("kraken roundtrip 1 byte",
                    eng_kraken_compress(srcb, 1, compb, 320000, &clen, 0, kerr, sizeof kerr) == 1 &&
                    clen == 3 &&
                    eng_kraken_decompress(compb, clen, decb, 1, 1, kerr, sizeof kerr) == 1 &&
                    decb[0] == 'A');
                /* empty input compresses to an empty stream */
                kerr[0] = 0;
                CHK("kraken compress empty", eng_kraken_compress(srcb, 0, compb, 320000, &clen, 0, kerr, sizeof kerr) == 1 && clen == 0);
                /* out-of-range levels clamp instead of failing */
                memcpy(srcb, "hello hello hello hello hello", 29);
                kerr[0] = 0;
                CHK("kraken level clamps",
                    eng_kraken_compress(srcb, 29, compb, 320000, &clen, 99, kerr, sizeof kerr) == 1 &&
                    eng_kraken_decompress(compb, clen, decb, 29, 29, kerr, sizeof kerr) == 1 &&
                    !memcmp(srcb, decb, 29));
                /* R18: level sweep over window tiers (<0, <3, <6,
                 * >=6) round-trips; out-of-range clamps byte-equal
                 * to the boundary levels. */
                {
                    static const int lvls[] = { -4, -1, 0, 2, 3, 5, 6, 9 };
                    size_t li;
                    uint8_t saved[128];
                    size_t saved_len = 0;
                    for (i = 0; i < 300000; i++) srcb[i] = (uint8_t)pat[i % pn];
                    for (li = 0; li < sizeof lvls / sizeof lvls[0]; li++) {
                        kerr[0] = 0;
                        CHK("kraken level sweep roundtrip",
                            eng_kraken_compress(srcb, 300000, compb, 320000, &clen, lvls[li], kerr, sizeof kerr) == 1 &&
                            eng_kraken_decompress(compb, clen, decb, 300000, 300000, kerr, sizeof kerr) == 1 &&
                            !memcmp(srcb, decb, 300000));
                    }
                    memcpy(srcb, "hello hello hello hello hello", 29);
                    eng_kraken_compress(srcb, 29, compb, 320000, &clen, -100, kerr, sizeof kerr);
                    saved_len = clen; memcpy(saved, compb, clen);
                    eng_kraken_compress(srcb, 29, compb, 320000, &clen, -4, kerr, sizeof kerr);
                    CHK("kraken level -100 == -4 (clamp)",
                        clen == saved_len && !memcmp(saved, compb, clen));
                    eng_kraken_compress(srcb, 29, compb, 320000, &clen, 100, kerr, sizeof kerr);
                    saved_len = clen; memcpy(saved, compb, clen);
                    eng_kraken_compress(srcb, 29, compb, 320000, &clen, 9, kerr, sizeof kerr);
                    CHK("kraken level 100 == 9 (clamp)",
                        clen == saved_len && !memcmp(saved, compb, clen));
                }
            }
            free(srcb); free(compb); free(decb);
        }
    }

    /* ================= AMPR format family (ampr.c) =================
     * طرح‌ها با دیس‌اسمبلی writer و reader مرجع پین شده‌اند
     * (docs/AMPR_FORMATS.md). هر هدرِ «خوب» در خودِ تست ساخته می‌شود. */
    {
        static uint8_t b[512];
        char err[256];
        uint32_t tc; int ti;

        /* --- AMPRCMD1 --- */
        memset(b, 0, sizeof b);
        memcpy(b, "AMPRCMD1", 8);
        b[8]=1; b[0xA]=0x60; b[0xC]=0xC0; b[0xD]=0x00; b[0xE]=0x00; b[0xF]=0x00; /* total=0xC0 */
        CHK("ampr cmd1 ok", eng_ampr_cmd1_validate(b, 0x60, err, sizeof err) == 1);
        b[8] = 2;
        CHK("ampr cmd1 bad version", eng_ampr_cmd1_validate(b, 0x60, err, sizeof err) == 0 &&
            strstr(err, "version"));
        b[8] = 1; b[0xA] = 0x50;
        CHK("ampr cmd1 bad hdrsize", eng_ampr_cmd1_validate(b, 0x60, err, sizeof err) == 0 &&
            strstr(err, "header size"));
        b[0xA] = 0x60; b[0xF] = 0x41; /* total = 0x41000000 > 4 MiB */
        CHK("ampr cmd1 ring too big", eng_ampr_cmd1_validate(b, 0x60, err, sizeof err) == 0 &&
            strstr(err, "ring size"));
        b[0xF] = 0x00;
        CHK("ampr cmd1 truncated", eng_ampr_cmd1_validate(b, 0x20, err, sizeof err) == 0);
        /* رکورد درست: magic + 0x600001 + seq + nsec */
        memcpy(b + 0x60, "AMPRCMD1", 8);
        b[0x60+8]=0x01; b[0x60+9]=0x00; b[0x60+10]=0x60; b[0x60+11]=0x00; /* 0x00600001 */
        CHK("ampr cmd1 with record ok", eng_ampr_cmd1_validate(b, 0xC0, err, sizeof err) == 1);
        b[0x60+11] = 0xFF; /* 0x006000FF */
        CHK("ampr cmd1 bad record tag", eng_ampr_cmd1_validate(b, 0xC0, err, sizeof err) == 0 &&
            strstr(err, "record"));
        b[0x60+11] = 0x00;

        /* --- AMPRPAK4 --- */
        memset(b, 0, sizeof b);
        memcpy(b, "AMPRPAK4", 8);
        b[8]=4; b[0xC]=0x80;
        b[0x14]=0x04; b[0x15]=0x03; b[0x16]=0x02; b[0x17]=0x01; /* 0x01020304 */
        b[0x3C]=0x30; b[0x40]=0x0C; b[0x44]=0x20;
        CHK("ampr pak4 ok", eng_ampr_pak4_validate(b, 0x80, err, sizeof err) == 1);
        b[8] = 5;
        CHK("ampr pak4 bad version", eng_ampr_pak4_validate(b, 0x80, err, sizeof err) == 0);
        b[8] = 4; b[0x14] = 0x99;
        CHK("ampr pak4 bad +0x14", eng_ampr_pak4_validate(b, 0x80, err, sizeof err) == 0);
        b[0x14] = 0x04; b[0x40] = 0x21;
        CHK("ampr pak4 bad +0x40", eng_ampr_pak4_validate(b, 0x80, err, sizeof err) == 0);
        b[0x40] = 0x0C; b[0x78] = 1;
        CHK("ampr pak4 bad +0x78", eng_ampr_pak4_validate(b, 0x80, err, sizeof err) == 0);
        b[0x78] = 0;
        CHK("ampr pak4 truncated", eng_ampr_pak4_validate(b, 0x40, err, sizeof err) == 0);

        /* --- AMPRDAT3 --- */
        memset(b, 0, sizeof b);
        memcpy(b, "AMPRDAT3", 8);
        b[8]=3; b[0xC]=0x40; b[0x14]=2; /* codec 2 */
        CHK("ampr dat3 ok", eng_ampr_dat3_validate(b, 0x40, err, sizeof err) == 1);
        b[0x14] = 4;
        CHK("ampr dat3 bad codec", eng_ampr_dat3_validate(b, 0x40, err, sizeof err) == 0 &&
            strstr(err, "codec"));
        b[0x14] = 2; b[8] = 2;
        CHK("ampr dat3 bad version", eng_ampr_dat3_validate(b, 0x40, err, sizeof err) == 0);
        b[8] = 3; b[0x3C] = 1;
        CHK("ampr dat3 bad +0x3c", eng_ampr_dat3_validate(b, 0x40, err, sizeof err) == 0);

        /* --- AMPRZDT1 (با CRC سازگار: زنجیره‌ی hole-at-slot — پوشش [0..0x3C)
         *     ++ ۴ بایت صفر به‌جای slot؛ همان قرارداد یکپارچه‌ی §8) --- */
        memset(b, 0, sizeof b);
        memcpy(b, "AMPRZDT1", 8);
        b[8]=1; b[0xC]=0x40;
        b[0x10]=3;  /* A */
        b[0x14]=16; /* B */
        b[0x28]=0x56; b[0x29]=0x34; b[0x2A]=0x12; /* volSize = 0x123456 */
        tc = 0xFFFFFFFFu;
        for (ti = 0; ti < 0x3C; ti++) tc = ampr_tstep(tc, b[ti]);
        for (ti = 0; ti < 4; ti++)   tc = ampr_tstep(tc, 0); /* slot صفر */
        b[0x3C] = (uint8_t)(~tc); b[0x3D] = (uint8_t)(~tc >> 8);
        b[0x3E] = (uint8_t)(~tc >> 16); b[0x3F] = (uint8_t)(~tc >> 24);
        CHK("ampr zdt1 ok", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 1);
        b[0x3C] ^= 1;
        CHK("ampr zdt1 bad crc", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0 &&
            strstr(err, "CRC"));
        b[0x3C] ^= 1;
        memcpy(b, "AMPRZST1", 8); /* جادوی اشتباهِ خوانده‌شده در دور قبل */
        {   uint32_t c2 = 0xFFFFFFFFu;
            for (ti = 0; ti < 0x3C; ti++) c2 = ampr_tstep(c2, b[ti]);
            for (ti = 0; ti < 4; ti++)   c2 = ampr_tstep(c2, 0); /* slot صفر */
            b[0x3C] = (uint8_t)(~c2); b[0x3D] = (uint8_t)(~c2 >> 8);
            b[0x3E] = (uint8_t)(~c2 >> 16); b[0x3F] = (uint8_t)(~c2 >> 24);
        }
        CHK("ampr zdt1 rejects AMPRZST1 magic", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        memcpy(b, "AMPRZDT1", 8);
        {   uint32_t c2 = 0xFFFFFFFFu;
            for (ti = 0; ti < 0x3C; ti++) c2 = ampr_tstep(c2, b[ti]);
            for (ti = 0; ti < 4; ti++)   c2 = ampr_tstep(c2, 0); /* slot صفر */
            b[0x3C] = (uint8_t)(~c2); b[0x3D] = (uint8_t)(~c2 >> 8);
            b[0x3E] = (uint8_t)(~c2 >> 16); b[0x3F] = (uint8_t)(~c2 >> 24);
        }
        b[0x10] = 16; /* A == B */
        CHK("ampr zdt1 A>=B", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        b[0x10] = 3; b[0x14] = 0x11; b[0x15] = 0x10; /* B = 0x100011 > 0x1000 */
        CHK("ampr zdt1 B too big", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        b[0x14] = 16; b[0x15] = 0;
        b[0x28]=b[0x29]=b[0x2A]=0; b[0x2B]=b[0x2C]=b[0x2D]=b[0x2E]=b[0x2F]=0;
        CHK("ampr zdt1 volSize zero", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        b[0x2F]=0xFF; b[0x2E]=0xFF; /* 0xFFFF000000000000 > 0xFFFEFFC0 */
        CHK("ampr zdt1 volSize too big", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        b[0x2F]=0x00; b[0x2E]=0x00; b[0x30]=1;
        CHK("ampr zdt1 reserved nonzero", eng_ampr_zdt1_validate(b, 0x40, err, sizeof err) == 0);
        b[0x30] = 0;

        /* --- AMPRIDX3 (فایل کامل: هدر + رکوردها + مسیرها + پد + هش) --- */
        {
            static uint8_t idx[512];
            const char *pa = "data/one.bin", *pb = "data/two.bin";
            size_t la = strlen(pa), lb = strlen(pb);
            uint64_t entries = 2, pathBytes = (la + 1) + (lb + 1);
            uint64_t core = 0x30 + entries * 0x18 + pathBytes;
            uint64_t fileSize = (core + 0xF) & ~(uint64_t)0xF;
            uint32_t slots = 4; /* next_pow2(2*2) */
            uint64_t ha, hb;
            memset(idx, 0, sizeof idx);
            memcpy(idx, "AMPRIDX3", 8);
            idx[8]=3; idx[0xC]=0x18;
            memcpy(idx+0x10, &entries, 8); memcpy(idx+0x18, &pathBytes, 8);
            memcpy(idx+0x20, &fileSize, 8);
            idx[0x28]=0x10; memcpy(idx+0x2C, &slots, 4);
            /* رکوردها */
            { uint32_t o0=0, l0=(uint32_t)la, o1=(uint32_t)(la+1), l1=(uint32_t)lb;
              uint64_t A0=0x1111, B0=0x2222, A1=0x3333, B1=0x4444;
              memcpy(idx+0x30, &o0, 4); memcpy(idx+0x34, &l0, 4);
              memcpy(idx+0x38, &A0, 8); memcpy(idx+0x40, &B0, 8);
              memcpy(idx+0x48, &o1, 4); memcpy(idx+0x4C, &l1, 4);
              memcpy(idx+0x50, &A1, 8); memcpy(idx+0x58, &B1, 8); }
            /* مسیرها */
            memcpy(idx + 0x30 + entries*0x18, pa, la + 1);
            memcpy(idx + 0x30 + entries*0x18 + la + 1, pb, lb + 1);
            /* هش‌ها در جایگاه درج خطی: (hash?hash:1) & (slots-1) */
            ha = eng_ampr_path_hash(pa, 0); hb = eng_ampr_path_hash(pb, 0);
            { uint64_t h1 = ha ? ha : 1, h2 = hb ? hb : 1;
              uint32_t s1 = (uint32_t)(h1 & 3), s2 = (uint32_t)(h2 & 3);
              uint32_t i1 = 1, i2 = 2, f = 0;
              memcpy(idx + fileSize + s1*0x10, &h1, 8); memcpy(idx + fileSize + s1*0x10 + 8, &i1, 4);
              memcpy(idx + fileSize + s2*0x10, &h2, 8); memcpy(idx + fileSize + s2*0x10 + 8, &i2, 4);
              memcpy(idx + fileSize + s1*0x10 + 0xC, &f, 4); }
            size_t total = (size_t)fileSize + slots * 0x10;
            CHK("ampr idx3 ok", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 1);
            CHK("ampr idx3 tolerates trailing bytes",
                eng_ampr_idx3_validate(idx, total + 8, err, sizeof err) == 1);
            idx[0] = 'X';
            CHK("ampr idx3 bad magic", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0 &&
                !strcmp(err, "ampr_emu.index: not a path index (bad magic)"));
            idx[0] = 'A'; idx[8] = 2;
            CHK("ampr idx3 bad version", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0 &&
                !strcmp(err, "ampr_emu.index: unsupported version/record size"));
            idx[8] = 3;
            { uint64_t e0 = 0; memcpy(idx+0x10, &e0, 8); }
            CHK("ampr idx3 zero entries", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0 &&
                !strcmp(err, "ampr_emu.index: bad record count"));
            memcpy(idx+0x10, &entries, 8);
            { uint32_t s3 = 3; memcpy(idx+0x2C, &s3, 4); }
            CHK("ampr idx3 slots not pow2", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0 &&
                !strcmp(err, "ampr_emu.index: damaged (slot table)"));
            memcpy(idx+0x2C, &slots, 4);
            { uint64_t e9 = 9; memcpy(idx+0x10, &e9, 8); } /* 9 > slots=4 */
            CHK("ampr idx3 entries>slots", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0);
            memcpy(idx+0x10, &entries, 8);
            { uint64_t f1 = fileSize + 1; memcpy(idx+0x20, &f1, 8); } /* نه 16-تراز */
            CHK("ampr idx3 fileSize misaligned", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0);
            memcpy(idx+0x20, &fileSize, 8);
            CHK("ampr idx3 truncated file", eng_ampr_idx3_validate(idx, total - 0x10, err, sizeof err) == 0);
            { uint32_t big = 0xFFFFFF00u; memcpy(idx+0x34, &big, 4); } /* pathLen رکورد 0 */
            CHK("ampr idx3 record pathLen oob", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 0 &&
                strstr(err, "record 0"));
            { uint32_t l0 = (uint32_t)la; memcpy(idx+0x34, &l0, 4); }
            CHK("ampr idx3 still ok after restore", eng_ampr_idx3_validate(idx, total, err, sizeof err) == 1);
        }

        /* --- هش مسیر (بردارهای محاسبه‌شده مستقل با پایتون) --- */
        CHK("ampr hash 'A'", eng_ampr_path_hash("A", 0) == UINT64_C(0x44bd8ad473cd9906));
        CHK("ampr hash 'Data/File.BIN'",
            eng_ampr_path_hash("Data/File.BIN", 0) == UINT64_C(0x846370c2f5364905));
        CHK("ampr hash backslash folded (mod-a dialect)",
            eng_ampr_path_hash("Data\\File.bin", 1) == UINT64_C(0x846370c2f5364905));
        CHK("ampr hash backslash NOT folded (outer dialect)",
            eng_ampr_path_hash("Data\\File.bin", 0) == UINT64_C(0xdde62bf8639fb684));
    }

    /* ================= مسیر نصب PKG (platform_ps5.c) =================
     * قواعد عین pkg-installer.elf مرجع (دیس‌اسمبلی 2026-12-31):
     * پسوند، پیمایش، طول، مَجیک \x7fCNT، content_id از آفست 0x40. */
    {
        extern int onix_install_path_ok(const char *path, char content_id[37],
                                        char *err, size_t errcap);
        char err[256]; char cid[37];
        system("rm -rf /tmp/ut-inst && mkdir -p /tmp/ut-inst");
        /* PKG معتبر: ۱۰۰ بایت هدر با مَجیک و content_id واقعی مرجع */
        {
            unsigned char hdr[100];
            memset(hdr, 0, sizeof hdr);
            hdr[0] = 0x7f; hdr[1] = 'C'; hdr[2] = 'N'; hdr[3] = 'T';
            memcpy(hdr + 0x40, "UP9000-PPSA01959_00-ONIXHUB000000000", 36);
            FILE *f = fopen("/tmp/ut-inst/ok.pkg", "wb");
            CHK("install-path fixture created", f != NULL);
            if (f) { fwrite(hdr, 1, sizeof hdr, f); fclose(f); }
        }
        CHK("install path ok + content_id from header",
            onix_install_path_ok("/tmp/ut-inst/ok.pkg", cid, err, sizeof err) == 1 &&
            !strcmp(cid, "UP9000-PPSA01959_00-ONIXHUB000000000"));
        system("cp /tmp/ut-inst/ok.pkg /tmp/ut-inst/ok.fpkg");
        CHK("install path .fpkg suffix ok",
            onix_install_path_ok("/tmp/ut-inst/ok.fpkg", cid, err, sizeof err) == 1);
        system("cp /tmp/ut-inst/ok.pkg /tmp/ut-inst/bad.txt");
        CHK("install path wrong suffix rejected",
            onix_install_path_ok("/tmp/ut-inst/bad.txt", cid, err, sizeof err) == 0 &&
            strstr(err, "not allowed"));
        CHK("install path // rejected",
            onix_install_path_ok("/tmp//ut-inst/ok.pkg", cid, err, sizeof err) == 0 &&
            strstr(err, "not allowed"));
        CHK("install path /../ rejected",
            onix_install_path_ok("/tmp/ut-inst/../ut-inst/ok.pkg", cid, err, sizeof err) == 0 &&
            strstr(err, "not allowed"));
        /* مَجیک خراب */
        {
            unsigned char hdr[100];
            memset(hdr, 0xAB, sizeof hdr);
            FILE *f = fopen("/tmp/ut-inst/nomagic.pkg", "wb");
            if (f) { fwrite(hdr, 1, sizeof hdr, f); fclose(f); }
        }
        CHK("install path bad magic rejected",
            onix_install_path_ok("/tmp/ut-inst/nomagic.pkg", cid, err, sizeof err) == 0 &&
            strstr(err, "not a PKG"));
        CHK("install path missing file rejected",
            onix_install_path_ok("/tmp/ut-inst/definitely-missing.pkg", cid, err, sizeof err) == 0 &&
            strstr(err, "could not be opened"));
        CHK("install path empty rejected",
            onix_install_path_ok("", cid, err, sizeof err) == 0);
    }

    /* ── audit دور۱۰: onix_snfmt saturation — append امن (باگ سرریز واقعی) ──
     * الگوی قدیمی «off += snprintf(buf+off, cap-off, …)» طولِ «قصد» را جمع
     * می‌کرد؛ off از cap رد می‌شد و نوشتن بعدی با اندازه‌ی سرریز‌شده روی
     * هیپ می‌نوشت (PoC ASan: longnames4.zip در eng_zip_list_json).
     * helper جدید off را همیشه ≤ cap-1 نگه می‌دارد. */
    {
        char b[16]; size_t o = 0;
        o = onix_snfmt(b, sizeof(b), o, "abcdefghij");
        CHK("snfmt basic append", o == 10 && !strcmp(b, "abcdefghij"));
        o = onix_snfmt(b, sizeof(b), o, "0123456789ABCDEF");
        CHK("snfmt saturates at cap-1", o == sizeof(b) - 1 && b[sizeof(b) - 1] == '\0'
            && !strncmp(b, "abcdefghij01234", 15));
        /* off فراتر از cap: clamp شود، چیزی بیرون از بافر نوشته نشود */
        b[sizeof(b) - 1] = '\0';
        o = onix_snfmt(b, sizeof(b), 9999, "XX");
        CHK("snfmt off>cap clamped", o == sizeof(b) - 1 && b[sizeof(b) - 1] == '\0');
        /* cap==1: فقط NUL */
        char t[1]; t[0] = 'x';
        CHK("snfmt cap=1 only NUL", onix_snfmt(t, 1, 0, "ab") == 0 && t[0] == '\0');
        /* cap==0 / buf NULL: no-op ایمن */
        CHK("snfmt cap=0 safe", onix_snfmt(b, 0, 0, "ab") == 0);
        CHK("snfmt NULL buf safe", onix_snfmt(NULL, 16, 0, "ab") == 0);
    }

    printf("UNIT PASS=%d FAIL=%d\n", PASS, FAIL);
    return FAIL ? 1 : 0;
}
