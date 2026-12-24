#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""obf_str.py — رمزگذار رشته با الگوریتم XOR اصلی ONIX HUB (معکوس 0x1c9650)
استفاده: python3 tools/obf_str.py "pair required" 0x6F69786E"""
import sys

def obf_encode(src: bytes, key: int) -> bytes:
    n = len(src); out = bytearray(n)
    if n == 0: return bytes(out)
    out[0] = src[0] ^ (key & 0xFF) ^ 0x5A
    for i in range(1, n):
        kb = (key >> ((i * 8) & 0x18)) & 0xFF
        out[i] = (src[i] ^ out[i-1] ^ ((i*0xA7) & 0xFF) ^ ((i*0x9D) & 0xFF) ^ kb ^ 0x5A) & 0xFF
    return bytes(out)

def obf_decode(src: bytes, key: int) -> bytes:
    n = len(src); out = bytearray(n)
    if n == 0: return bytes(out)
    out[0] = src[0] ^ (key & 0xFF) ^ 0x5A
    for i in range(1, n):
        kb = (key >> ((i * 8) & 0x18)) & 0xFF
        out[i] = (src[i] ^ src[i-1] ^ ((i*0xA7) & 0xFF) ^ ((i*0x9D) & 0xFF) ^ kb ^ 0x5A) & 0xFF
    return bytes(out)

if __name__ == '__main__':
    s = sys.argv[1]
    key = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x6F69786E
    enc = obf_encode(s.encode(), key)
    assert obf_decode(enc, key).decode() == s, "roundtrip failed"
    print(f'/* "{s}" با کلید 0x{key:08X} */')
    print('static const uint8_t OBF[] = {' + ','.join(f'0x{b:02x}' for b in enc) + '};')
