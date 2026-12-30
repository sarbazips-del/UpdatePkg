/* sha3.c — SHA3-256 (Keccak-f[1600]) — پیاده‌سازی clean-room، بدون وابستگی */
#include "engine.h"
#include <string.h>

static const uint64_t RC[24] = {
0x0000000000000001ULL,0x0000000000008082ULL,0x800000000000808AULL,0x8000000080008000ULL,
0x000000000000808BULL,0x0000000080000001ULL,0x8000000080008081ULL,0x8000000000008009ULL,
0x000000000000008AULL,0x0000000000000088ULL,0x0000000080008009ULL,0x000000008000000AULL,
0x000000008000808BULL,0x800000000000008BULL,0x8000000000008089ULL,0x8000000000008003ULL,
0x8000000000008002ULL,0x8000000000000080ULL,0x000000000000800AULL,0x800000008000000AULL,
0x8000000080008081ULL,0x8000000000008080ULL,0x0000000080000001ULL,0x8000000080008008ULL};

static const int ROTC[24] = {1,3,6,10,15,21,28,36,45,55,2,14,27,41,56,8,25,43,62,18,39,61,20,44};
static const int PILN[24] = {10,7,11,17,18,3,5,16,8,21,24,4,15,23,19,13,12,2,20,14,22,9,6,1};

static uint64_t rol64(uint64_t x, int y) { return (x << y) | (x >> (64 - y)); }

static void keccakf(uint64_t st[25])
{
    for (int r = 0; r < 24; r++) {
        uint64_t bc[5];
        for (int i = 0; i < 5; i++)
            bc[i] = st[i] ^ st[i+5] ^ st[i+10] ^ st[i+15] ^ st[i+20];
        for (int i = 0; i < 5; i++) {
            uint64_t t = bc[(i+4)%5] ^ rol64(bc[(i+1)%5], 1);
            for (int j = 0; j < 25; j += 5) st[j+i] ^= t;
        }
        uint64_t t = st[1];
        for (int i = 0; i < 24; i++) {
            int j = PILN[i];
            bc[0] = st[j];
            st[j] = rol64(t, ROTC[i]);
            t = bc[0];
        }
        for (int j = 0; j < 25; j += 5) {
            uint64_t a0=st[j],a1=st[j+1],a2=st[j+2],a3=st[j+3],a4=st[j+4];
            st[j]   = a0 ^ (~a1 & a2);
            st[j+1] = a1 ^ (~a2 & a3);
            st[j+2] = a2 ^ (~a3 & a4);
            st[j+3] = a3 ^ (~a4 & a0);
            st[j+4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= RC[r];
    }
}

#define RATE 136  /* (1600 - 2*256) / 8 */

void sha3_init(sha3_ctx *c) { memset(c, 0, sizeof(*c)); }

void sha3_update(sha3_ctx *c, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint8_t *st = (uint8_t *)c->st;
    while (len > 0) {
        size_t take = RATE - c->pos;
        if (take > len) take = len;
        for (size_t i = 0; i < take; i++) st[c->pos + i] ^= p[i];
        c->pos += (uint32_t)take;
        p += take; len -= take;
        if (c->pos == RATE) { keccakf(c->st); c->pos = 0; }
    }
}

void sha3_final(sha3_ctx *c, uint8_t out[32])
{
    uint8_t *st = (uint8_t *)c->st;
    st[c->pos] ^= 0x06;          /* SHA3 domain separator */
    st[RATE - 1] ^= 0x80;
    keccakf(c->st);
    memcpy(out, st, 32);
}

void sha3_256(const void *data, size_t len, uint8_t out[32])
{
    sha3_ctx c;
    sha3_init(&c);
    sha3_update(&c, data, len);
    sha3_final(&c, out);
}

/* ---------- SHA-256 (FIPS 180-4) — برای بررسی هش آپدیت و کلید کش آیکون ---------- */
static const uint32_t S256_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define S256_ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t blen; } s256c_t;
static void s256c_block(s256c_t *c, const uint8_t *p)
{
    uint32_t w[64], a, b, cc, d, e, f, g, hh, t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) |
               ((uint32_t)p[i*4+2] << 8) | (uint32_t)p[i*4+3];
    for (; i < 64; i++) {
        uint32_t s0 = S256_ROR(w[i-15],7) ^ S256_ROR(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = S256_ROR(w[i-2],17) ^ S256_ROR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + w[i-7] + s0 + s1;
    }
    a=c->h[0]; b=c->h[1]; cc=c->h[2]; d=c->h[3];
    e=c->h[4]; f=c->h[5]; g=c->h[6]; hh=c->h[7];
    for (i = 0; i < 64; i++) {
        t1 = hh + (S256_ROR(e,6) ^ S256_ROR(e,11) ^ S256_ROR(e,25)) +
             ((e & f) ^ (~e & g)) + S256_K[i] + w[i];
        t2 = (S256_ROR(a,2) ^ S256_ROR(a,13) ^ S256_ROR(a,22)) +
             ((a & b) ^ (a & cc) ^ (b & cc));
        hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0]+=a; c->h[1]+=b; c->h[2]+=cc; c->h[3]+=d;
    c->h[4]+=e; c->h[5]+=f; c->h[6]+=g; c->h[7]+=hh;
}
static void s256c_init(s256c_t *c)
{
    c->h[0]=0x6a09e667; c->h[1]=0xbb67ae85; c->h[2]=0x3c6ef372; c->h[3]=0xa54ff53a;
    c->h[4]=0x510e527f; c->h[5]=0x9b05688c; c->h[6]=0x1f83d9ab; c->h[7]=0x5be0cd19;
    c->len=0; c->blen=0;
}
static void s256c_update(s256c_t *c, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    c->len += n;
    while (n) {
        size_t k = 64 - c->blen;
        if (k > n) k = n;
        memcpy(c->buf + c->blen, p, k);
        c->blen += k; p += k; n -= k;
        if (c->blen == 64) { s256c_block(c, c->buf); c->blen = 0; }
    }
}
static void s256c_final(s256c_t *c, uint8_t out[32])
{
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80;
    s256c_update(c, &pad, 1);
    pad = 0;
    while (c->blen != 56) s256c_update(c, &pad, 1);
    uint8_t L[8];
    for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8*i));
    s256c_update(c, L, 8);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(c->h[i] >> 24);
        out[i*4+1] = (uint8_t)(c->h[i] >> 16);
        out[i*4+2] = (uint8_t)(c->h[i] >> 8);
        out[i*4+3] = (uint8_t)c->h[i];
    }
}
void sha256_hash(const void *data, size_t len, uint8_t out[32])
{
    s256c_t c;
    s256c_init(&c);
    s256c_update(&c, data, len);
    s256c_final(&c, out);
}
