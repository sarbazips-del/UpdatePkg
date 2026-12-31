/* تست واحد موتورهای فایل (§11B.1/§11B.3) — بدون نیاز به HTTP.
 * هش‌ها با بردارهای FIPS 180-4 / FIPS 202 (تأییدشده با hashlib)؛
 * AES-128 با بردار رسمی FIPS-197 و بردار کلید-صفر؛ AES-XTS با خروجی
 * ترکیب دستی IEEE 1619 روی همان AES تأییدشده (بردار حفظی 2894fafa…
 * متعلق به ورودی دیگری بود — موتور با اوراکل لایه‌ای اثبات شد درست).
 * قرارداد بازگشتی موتورهای eng_*:‏ ۱=موفق، ۰=خطا (مطابق همه‌ی call-siteهای API). */
#include "engine/engine.h"
#include "lz4/lz4.h"
#include "zstd/zstd.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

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
        {   /* kraken: official codec still honest-fail (Phase 1 contract) */
            uint8_t kjunk[64]; char kerr[128];
            memset(kjunk, 0xA5, sizeof kjunk);
            CHK("kraken garbage rejected",
                eng_kraken_decompress(kjunk, sizeof kjunk, kjunk, sizeof kjunk, sizeof kjunk, kerr, sizeof kerr) == 0);
            CHK("kraken empty rejected",
                eng_kraken_decompress(NULL, 0, kjunk, sizeof kjunk, 0, kerr, sizeof kerr) == 0);
            CHK("kraken small dst rejected",
                eng_kraken_decompress(kjunk, sizeof kjunk, kjunk, 8, 4096, kerr, sizeof kerr) == 0);
            CHK("kraken error describes itself", strstr(kerr, "kraken") != NULL);
        }
        {   /* Onix Kraken framing — every vector/rule transcribed from the
             * reference decoder (docs/EMBEDDED_MODULES.md, mod-b VAs) */
            char kerr[128]; size_t half;
            /* classifier (ref 0x75d00): dst_len must be 1..0x40000 */
            CHK("onix classify: dst 0 rejected",
                eng_kraken_onix_classify(0, 0, 0, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block of this length is not a Kraken block") == 0);
            CHK("onix classify: dst 0x40001 rejected",
                eng_kraken_onix_classify(0x40001, 0x80000, 0x40000, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block of this length is not a Kraken block") == 0);
            CHK("onix classify: dst 0x40000 ok, half=0x20000",
                eng_kraken_onix_classify(0x40000, 0x20000, 0x20000, &half, kerr, sizeof kerr) == 1 &&
                half == 0x20000);
            CHK("onix classify: short single half ok",
                eng_kraken_onix_classify(0x1234, 0x1000, 0x1000, &half, kerr, sizeof kerr) == 1 &&
                half == 0x1234);
            CHK("onix classify: span 0 with half-span rejected",
                eng_kraken_onix_classify(0x40000, 0, 0x1000, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block stored in no bytes is not a sparse block") == 0);
            CHK("onix classify: sparse zero half ok",
                eng_kraken_onix_classify(0x40000, 0, 0, &half, kerr, sizeof kerr) == 1 && half == 0);
            CHK("onix classify: span > 0x80000 rejected",
                eng_kraken_onix_classify(0x40000, 0x80001, 0x80001, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
            CHK("onix classify: chunk < half span rejected",
                eng_kraken_onix_classify(0x40000, 0x100, 0x2000, &half, kerr, sizeof kerr) == 0 &&
                strcmp(kerr, "a block's stored span is not a Kraken block") == 0);
            CHK("onix classify: odd half rejected",
                eng_kraken_onix_classify(0x20000, 0x2000, 0x1000, &half, kerr, sizeof kerr) == 0 &&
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
                arr[0] = 0x00; arr[1] = 0x00; arr[2] = 0x10;
                CHK("onix arrayhdr: type0 size>half rejected",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x8, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: array larger than a valid half allows") == 0);
                arr[0] = 0x10;                                  /* type 1 */
                CHK("onix arrayhdr: type 1 unsupported",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: unsupported array type") == 0);
                CHK("onix arrayhdr: avail<2 -> truncated array",
                    eng_kraken_onix_arrayhdr(arr, 32, 31, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strcmp(kerr, "kraken: truncated array") == 0);
                arr[0] = 0x20;                                  /* type 2 (entropy) — header parse then honest stop */
                CHK("onix arrayhdr: type 2 honest-stop at Huffman layer",
                    eng_kraken_onix_arrayhdr(arr, 32, 0, 0x20000, &used, &sz, &ent, kerr, sizeof kerr) == 0 &&
                    strstr(kerr, "Huffman table not yet reconstructed") != NULL);
            }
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

    printf("UNIT PASS=%d FAIL=%d\n", PASS, FAIL);
    return FAIL ? 1 : 0;
}
