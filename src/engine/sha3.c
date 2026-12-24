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
