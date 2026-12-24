/* aes_xts.c — حالت AES-XTS (استاندارد IEEE 1619) روی AES-128 موجود در crypto.c
 * برای رمزنگاری/رمزگشایی سکتورهای 0x1000 بایتی PFS — مطابق سند فرمت PKG */
#include "engine.h"
#include <string.h>

/* از crypto.c: رمزگشای بلوک AES-128؛ اینجا رمزگذار بلوک هم لازم است */
extern void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]);
extern void aes128_expand_key(const uint8_t key[16], uint8_t rk[176]);
extern void aes128_decrypt_block_rk(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]);

static void gf128_mulx(uint8_t t[16])
{
    uint8_t carry = 0;
    for (int i = 0; i < 16; i++) {
        uint8_t nc = (uint8_t)(t[i] >> 7);
        t[i] = (uint8_t)((t[i] << 1) | carry);
        carry = nc;
    }
    if (carry) t[0] ^= 0x87;
}

static void xts_tweak(uint8_t tweak[16], uint64_t sector)
{
    memset(tweak, 0, 16);
    for (int i = 0; i < 8; i++) tweak[i] = (uint8_t)(sector >> (8 * i));
}

static void xts_crypt(const uint8_t key1[16], const uint8_t key2[16], uint64_t sector,
                     uint8_t *data, size_t len, int encrypt)
{
    uint8_t rk1[176], rk2[176], tw[16], etw[16];
    aes128_expand_key(key1, rk1);
    aes128_expand_key(key2, rk2);
    xts_tweak(tw, sector);
    aes128_encrypt_block(rk2, tw, etw);
    for (size_t off = 0; off < len; off += 16) {
        uint8_t blk[16];
        for (int i = 0; i < 16; i++) blk[i] = (uint8_t)(data[off + i] ^ etw[i]);
        if (encrypt) aes128_encrypt_block(rk1, blk, blk);
        else         aes128_decrypt_block_rk(rk1, blk, blk);
        for (int i = 0; i < 16; i++) data[off + i] = (uint8_t)(blk[i] ^ etw[i]);
        gf128_mulx(etw);
    }
}

void aes_xts_encrypt(const uint8_t key1[16], const uint8_t key2[16], uint64_t sector,
                     uint8_t *data, size_t len)
{
    xts_crypt(key1, key2, sector, data, len, 1);
}

void aes_xts_decrypt(const uint8_t key1[16], const uint8_t key2[16], uint64_t sector,
                     uint8_t *data, size_t len)
{
    xts_crypt(key1, key2, sector, data, len, 0);
}
