#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
embed_gui.py — وب‌GUI را دقیقاً مثل باینری اصلی ONIX HUB v18 جاسازی می‌کند.

رمزنگاری دولایه (همان طرح کشف‌شده در مهندسی معکوس — نگاه کنید به
docs/CRYPTO.md در مخزن بازسازی):

  لایه ۱: XOR زنجیره‌ای با کلید 0xA3577267  (الگوریتم تابع 0x1c9650 اصلی)
  لایه ۲: AES-128-CBC با کلید/IV اصلی‌ها + padding از نوع PKCS7

خروجی: فایل C شامل آرایه‌ی بایتی رمز‌شده که در اجرا توسط
src/crypto.c (onix_gui_decrypt) رمزگشایی می‌شود — همان رفتار تابع
0x1d1e90 در onix-hub.elf اصلی.

استفاده:
    python3 tools/embed_gui.py webui/index.html src/embed_gui_blob.c
"""
import sys

GUI_KEY = bytes.fromhex('9ba091cecc9dddf2d7249ea4445858cf')  # کلید اصلی (va 0x555f10)
GUI_IV  = bytes.fromhex('f2038d6a85a7ca6012a5c9cf7474528c')  # IV اصلی  (va 0x554e60)
XOR2_KEY = 0xA3577267                                        # کلید لایه‌ی دوم اصلی


def obf_encode(src: bytes, key: int) -> bytes:
    """معکوسِ رمزگشای 0x1c9650 — رمزگذار XOR زنجیره‌ای"""
    n = len(src)
    out = bytearray(n)
    if n == 0:
        return bytes(out)
    # dst[0] = src[0] ^ key ^ 0x5A  →  src[0] = dst[0] ^ key ^ 0x5A
    out[0] = src[0] ^ (key & 0xFF) ^ 0x5A
    for i in range(1, n):
        kb = (key >> ((i * 8) & 0x18)) & 0xFF
        # dst[i] = src[i]^src[i-1]^t(i)  →  src[i] = dst[i]^src[i-1]^t(i)
        out[i] = (src[i] ^ out[i - 1] ^ ((i * 0xA7) & 0xFF)
                  ^ ((i * 0x9D) & 0xFF) ^ kb ^ 0x5A) & 0xFF
    return bytes(out)


def pkcs7_pad(data: bytes, block: int = 16) -> bytes:
    p = block - (len(data) % block)
    return data + bytes([p]) * p


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(1)
    src_path, out_path = sys.argv[1], sys.argv[2]
    html = open(src_path, 'rb').read()

    from Crypto.Cipher import AES
    layer1 = obf_encode(html, XOR2_KEY)                      # لایه‌ی XOR (داخلی)
    layer2 = AES.new(GUI_KEY, AES.MODE_CBC, GUI_IV).encrypt(pkcs7_pad(layer1))  # AES-CBC (بیرونی)

    with open(out_path, 'w') as f:
        f.write('/* خودکار تولیدشده توسط tools/embed_gui.py — ویرایش نکنید!\n')
        f.write(f' * منبع: {src_path} ({len(html)} بایت)\n')
        f.write(f' * طرح: XOR(0xA3577267) سپس AES-128-CBC با کلید/IV اصلی ONIX HUB v18\n')
        f.write(' */\n#include <stdint.h>\n#include <stddef.h>\n\n')
        f.write('const unsigned char onix_gui_blob[] = {\n')
        for i in range(0, len(layer2), 16):
            chunk = layer2[i:i+16]
            f.write('  ' + ','.join(f'0x{b:02x}' for b in chunk) + ',\n')
        f.write('};\n')
        f.write(f'const unsigned int onix_gui_blob_len = {len(layer2)}u;\n')
        f.write(f'const unsigned int onix_gui_plain_len = {len(html)}u;\n')
    print(f'[+] {len(html)} bytes -> encrypted blob {len(layer2)} bytes -> {out_path}')


if __name__ == '__main__':
    main()
