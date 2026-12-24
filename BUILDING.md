# راهنمای ساخت — قدم‌به‌قدم

## روش ۱: GitHub Actions (پیشنهادی — بدون نصب هیچ چیزی)

1. در <https://github.com/new> یک ریپوی خالی بسازید (مثلاً `onix-hub`).
2. محتویات این پوشه را push کنید:
   ```bash
   git init
   git add .
   git commit -m "ONIX HUB v18 — reconstructed build"
   git branch -M main
   git remote add origin https://github.com/USERNAME/onix-hub.git
   git push -u origin main
   ```
3. تب **Actions** → اجرای «Build onix-hub.elf» را باز کنید → در پایین صفحه،
   artifact **onix-hub-ps5** را دانلود کنید: `onix-hub.elf` + `SHA256SUMS`.
4. (اختیاری) ساخت Release رسمی:
   ```bash
   git tag v18-rebuilt-1
   git push origin v18-rebuilt-1
   ```
   → در تب **Releases** فایل ELF به‌صورت خودکار منتشر می‌شود.

## روش ۲: ساخت محلی (لینوکس/ویندوز WSL)

پیش‌نیازها: `clang-18` یا جدیدتر + `lld` + `make` + `python3` و وابستگی‌های پایتون ثبت‌شده در `requirements-build.txt`.
اسکریپت ساخت GUI از `pycryptodome` استفاده می‌کند؛ بنابراین پیش از ساخت محلی، آن را نصب کنید:

```bash
python3 -m pip install -r requirements-build.txt

# ۱) بازکردن SDK باندل‌شده داخل خود ریپو (ps5-payload-sdk-v0.50.zip)
make sdk
# یا روش جایگزین: SDK را جداگانه بگیرید و مسیر را بدهید:
#   sudo unzip -d /opt ps5-payload-sdk.zip
#   make ps5 PS5_SDK=/opt/ps5-payload-sdk

# ۲) ساخت
make ps5                      # → onix-hub.elf
make host && make smoke       # → تست دود ۹۲گانه روی لینوکس
```

## خروجی چیست؟

`onix-hub.elf` — یک payload واقعی PS5:

```
ELF 64-bit LSB pie executable, x86-64, dynamically linked
NEEDED: libkernel_web.sprx, libSceLibcInternal.sprx, libSceNet.sprx
```

آن را با هر ELF loader کنسول (elfldr — پورت 9021) اجرا کنید؛ در کنسول اعلان
«Onix Hub: http://127.0.0.1:9021/» ظاهر می‌شود.

## عیب‌یابی

| مشکل | راه‌حل |
|---|---|
| `prospero-clang: not found` | `PS5_SDK` را درست بدهید: `make ps5 PS5_SDK=/path/ps5-payload-sdk` |
| clang قدیمی است | clang 18 لازم است: `sudo apt install clang-18 lld-18` |
| پورت 9021 اشغال است | خودکار تا ۳۳ پورت بعدی را امتحان می‌کند (مثل اصلی) |
| `ModuleNotFoundError: No module named 'Crypto'` | `python3 -m pip install -r requirements-build.txt` را اجرا کنید؛ CI نیز این وابستگی را خودکار نصب می‌کند |
| GitHub Actions شکست خورد | لاگ قدم ناموفق را بررسی کنید؛ نسخه‌ی SDK و وابستگی پایتون در پروژه پین شده‌اند |


## ساخت با SDK داخل خود پروژه (پیشنهادی)

SDK رسمی PS5 v0.50 به‌صورت zip در `sdk/ps5-payload-sdk-v0.50.zip` داخل همین پروژه است:

```bash
python3 -m pip install -r requirements-build.txt
make sdk          # بازکردن SDK در sdk/ps5-payload-sdk
make ps5          # ساخت onix-hub.elf با SDK داخلی (بدون نیاز به دانلود)
make host         # نسخه‌ی لینوکس برای تست
bash tools/smoke_test.sh   # ۹۲ تست دود واقعی
```

زنجیره‌ی ابزار موردنیاز فقط clang/lld نسخه‌ی ۱۸ است (در اوبونتو: `apt install clang-18 lld-18`).
