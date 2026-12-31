# بازسازی تمیز (Clean-Room) ‏Onix Hub v18

[![Build](https://github.com/sarbazips-del/UpdatePkg/actions/workflows/build.yml/badge.svg)](https://github.com/sarbazips-del/UpdatePkg/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/sarbazips-del/UpdatePkg)](https://github.com/sarbazips-del/UpdatePkg/releases)
![Platform](https://img.shields.io/badge/platform-PS5%20(FreeBSD%20ELF64)-blue)

**زبان:** [English](README.md) · [فارسی](README.fa.md)

بازسازی تمیز (clean-room) ‏**Onix Hub v18** — یک پیلود هوم‌برو برای پلی‌استیشن ۵ (title ID ‏`PPSA01959`) — بر اساس مهندسی معکوس اول‌شخص روی باینری‌های مرجع: پیلود `onix-hub.elf`، پکیج `PPSA01959` و بلاب رمز‌شده‌ی GUI وب آن. هدف، پیاده‌سازی‌ای هم‌ارز از نظر کارکرد، کاملاً تست‌شده و با مدیریت خطای صادقانه است — هر قابلیت زیر در کد وجود دارد و با تست‌های خودکار اجرا شده است.

---

## وضعیت در یک نگاه

| مورد | مقدار |
|---|---|
| هویت ELF مرجع | ✅ هش SHA-256 بایت‌به‌بایت تأیید شد (`a7d72676…77768`، ‏۱۲٬۷۵۸٬۷۴۴ بایت) |
| پکیج مرجع | ✅ ‏۷۷ ورودی (۶۸ فایل + ۹ پوشه)؛ هش ELF جاسازی‌شده منطبق |
| بلاب GUI مرجع | ✅ **رمزگشایی شد** (HTML ‏۲٬۱۶۴٬۹۹۲ بایتی، SHA-256 ‏`d44ed260…03495`) |
| برابری روت‌های API | ✅ مجموعه‌ی `/api/` در GUI مرجع و GUI ما **دقیقاً یکی** است (۷۴ = ۷۴)؛ سرور ما همه را پیاده کرده (۷۹ لیترال روت شامل aliasها) |
| تست smoke | ✅ **PASS ‏۲۵۵ / FAIL ‏۰** (`make smoke`) |
| تست unit | ✅ **PASS ‏۲۷۳ / FAIL ‏۰** (`make unit`) |
| ماژول‌های SCE جاسازی‌شده | ✅ از `.rodata` موتور مرجع **کشف و استخراج** شدند (نشست موازی Z.ai، PR ‏#16): ران‌تایم AMPR + «ampr-emu-ng 0.4.0» شامل کدک Kraken اختصاصی مرجع ([docs/EMBEDDED_MODULES.md](docs/EMBEDDED_MODULES.md)) |
| Kraken رسمی Oodle | ✅ **دیکودر + انکودر کامل** (تأییدشده با اوراکل، بایت‌به‌بایت؛ `fmt=kraken` و CLI با پسوند `.kraken`) |
| Sanitizerها | ✅ تمیز زیر ASan+UBSan |
| CI | ✅ toolchain ‏clang-18/prospero، سبز روی هر پوش |
| آخرین ریلیز | ‏`v18-rebuilt.2` — [Releases](https://github.com/sarbazips-del/UpdatePkg/releases) |
| سخت‌افزار PS5 | ⚠️ هنوز روی کنسول واقعی اجرا نشده (بخش محدودیت‌ها) |

## قابلیت‌ها

هرآنچه UI وب مرجع فراخوانی می‌کند واقعاً پیاده شده — بدون پاسخ‌های نمایشی:

- **سرور HTTP + API ‏REST** — ‏۷۹ لیترال روت سروری برای فایل‌منیجر، آرشیوها، ابزارهای PKG، جاب‌ها، دیوایس‌ها، تنظیمات و سرویس آپدیت.
- **موتور جاب ناهمگام** — عملیات طولانی در تردهای worker با وضعیت زنده، hold/cancel و stateهای پیشرفت صادقانه (polling از طریق `/api/fs/job`).
- **فایل‌منیجر** — مرور (از جمله حالت `fast=1`)، تشخیص صادقانه‌ی `readonly`، chmod بازگشتی، خواندن/نمایش/دانلود، کش تصویر با resume.
- **موتورهای آرشیو** — ‏ZIP، ‏RAR، ایمیج exFAT و ‏PKG پلی‌استیشن ۵: لیست، استخراج، ساخت، اعتبارسنجی؛ خطای صادقانه روی ورودی خراب؛ مقصدِ فایل‌معمولی در همه‌جا رد می‌شود (بدون موفقیت دروغین).
- **ویرایش داخل آرشیو (`/api/fmop`)** — rename/mkdir/delete داخل ایمیج‌های exFAT و ZIP و PKG با مسیر extract → edit → rebuild → verify → جایگزینی اتمیک.
- **سیستم پچ** — ‏`/api/patchmap` (تطبیق exact/prefix/by-name با رأی‌گیری `tops`) و worker ‏`/api/patch` (dry-run، strict، add-root، by-name) با بازسازی بایت‌به‌بایت برای ایمیج‌های dir/exFAT/ZIP/PKG.
- **سازنده‌ی DLC** (`/api/dlcbuild`)، ‏`dlstatus`/`fmget` و جاب‌های دسته‌ای.
- **صف نصب** (`/api/fs/install-pkg` چندمسیره) با SceAppInstUtil روی PS5؛ روی host پاسخ صادقانه‌ی 501. اندپوینت‌های uninstall هم همین‌طور.
- **سرویس آپدیت** — ‏HTTP در همه‌جا؛ HTTPS روی PS5 از طریق SceHttp2/SceSsl (با مدیریت دستی ریدایرکت)؛ روی host خطای صادقانه‌ی no-TLS.
- **بلاب GUI رمز‌شده** — پیلود ما UI وب را با همان طرح مرجع جاسازی می‌کند: ‏AES-128-CBC (کلید/IV ‏۱۶بایتی) + استریم XOR زنجیره‌ای `0xA3577267` (بخش یافته‌ها)، که در اجرا توسط `src/crypto.c` رمزگشایی می‌شود.
- **بیلدهای دترمینیستیک** — ساخت‌های تکراری PKG/ZIP/exFAT بایت‌به‌بایت یکسان‌اند؛ رفت‌وبرگشت build → inspect → extract ‏PKG بایت‌به‌بایت دقیق است (unit-test شده).

## یافته‌های مهندسی معکوس (اول‌شخص)

همه‌ی اعداد زیر مستقیماً روی فایل‌های مرجع دریافتی اندازه‌گیری شده‌اند (2026-12-30): ‏`onix-hub.elf` ‏(۱۲٬۷۵۸٬۷۴۴ بایت، SHA-256 ‏`a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768`) و ‏`PPSA01959.7z` ‏(۲۳٬۷۷۰٬۳۶۲ بایت، SHA-256 ‏`009d739ed5f27303a9fa3a22d1262ae4714673e4f3e7ecedafdefae031ea210e`؛ ZIP اصلی ‏۲۸٬۰۵۱٬۰۶۶ بایت با SHA-256 ‏`5aeb…9d0`).

- **شکل ELF:** ‏ELF64 لیتل‌اندین، OSABI ‏FreeBSD (9)، ‏DYN/PIE، ‏entry ‏۰، ‏۴ هدر برنامه، ‏۲۱ سکشن (`.text` ‏0x4da67d در VA ‏۰، ‏`.rodata` ‏0x6d07c0 در ‏0x52be40، ‏`.bss` ‏0x4ca49c)، ‏BIND_NOW و FLAGS_1 ‏با مقدار ‏`NOW|PIE`، صفحات ‏0x4000. ‏Build ID: ‏`702b67b4f2f1ca696100c90243fb2c8d`. ‏Stripped (بدون `.symtab`).
- **کتابخانه‌ها (۹ تا، با اسپلینگ لودر):** ‏`libSceIpmi.sprx`، ‏`libSceAppInstUtil.sprx`، ‏`libSceSystemService.sprx`، ‏`libSceUserService.sprx`، ‏`libSceVideoOut.sprx`، ‏`libScePad.sprx`، ‏`libkernel_web.sprx`، ‏`libSceLibcInternal.sprx`، ‏`libSceNet.sprx`. **بدون SceHttp2/SceSsl** — مرجع برای HTTPS از OpenSSL/curl داخلی استفاده می‌کند.
- **سیمبل‌ها:** ‏`.dynsym` ‏۲۵۲ ورودی = **۲۴۰ ایمپورت** (۲۳۰ ‏UND + ‍۱۰ ‏weak-UND) + **۷ اکسپورت** (`dup`, `gmtime`, `strcasecmp`, `mprotect`, `mmap`, `localeconv`, `_DefaultRuneLocale`).
- **رشته‌ها:** ‏`strings -n 6` = **۴۶٬۹۴۴**. در باینری فقط **۱۲ رشته‌ی `/api/`** به‌صورت متن خام هست (مثل `/api/control/quit` و `/api/shutdown`)؛ بقیه‌ی سطح اندپوینت داخل بلاب رمز‌شده‌ی GUI است یا در runtime ساخته می‌شود (سازنده‌ی رشته‌ی ۱۲بایتی با XOR‏0x5A حوالی `0x1c95e0` تکه‌هایی مثل `/api/shuH` و `/api/staH` را توضیح می‌دهد).
- **رمزگشایی بلاب GUI (تابع `0x1d1e90`):** مقداردهی تنبل با قفل mutex؛ ‏`malloc(0x210911)`؛ ‏`memcpy` از VA ‏`0x775a40` به طول `0x210910` ‏(۲٬۱۶۵٬۰۰۸ بایت)؛ ‏AES-128-CBC با کلید در VA ‏`0x555f10` ‏(`9ba091cecc9dddf2d7249ea4445858cf`) و IV در VA ‏`0x554e60` ‏(`f2038d6a85a7ca6012a5c9cf7474528c`) — هر دو بایت‌به‌بایت از `.rodata` تأیید شدند؛ unpad ‏PKCS7؛ سپس XOR زنجیره‌ای با کلید `0xA3577267` ‏(`mov $0xa3577267,%r8d` در `0x1d2153`؛ دم scalar با ‎`+0xa7/+0x9d/shrx/^0x5a` و بدنه‌ی AVX2 با ثابت broadcast ‏0x5a در `0x55a4c0`). خروجی: **HTML ‏۲٬۱۶۴٬۹۹۲ بایتی** با SHA-256 ‏`d44ed2606d14bffd4bc8f3a71029b365615b7a700b1518f898388a2e09803495` و شروع ‏`<!doctype html><html lang="az" data-mode="dark" data-theme="onix">`.
- **برابری روت‌ها:** GUI رمزگشایی‌شده‌ی مرجع و ‏`webui/index.html` ما مجموعه‌ی **دقیقاً یکسان** ۷۴ لیترال `/api/` دارند (تفاضل متقارن خالی)؛ سرور ما همه را پیاده کرده (۷۹ لیترال شامل aliasهایی مثل `/api/xconv` ≡ `/api/convert`).
- **پکیج (`PPSA01959.7z`):** ‏۷۷ ورودی = ۶۸ فایل + ۹ پوشه، مجموع داده‌ی فایل‌ها ۷۰٬۴۲۲٬۴۵۲ بایت. ‏`onix-hub.elf` جاسازی‌شده دقیقاً به همان هش آپلود مستقل می‌رسد. در مقایسه با مانیفست ZIP اصلی، ۶۶ فایل اندازه‌به‌اندازه منطبق‌اند؛ دو فایل notices در 7z صفر شده‌اند (`VK-GL-CTS.txt` ‏۱۱٬۵۶۰ بایت و `ps5-react-LICENSE-ATTRIBUTION` ‏۱٬۲۱۷ بایت — روی‌هم دقیقاً اختلاف ۱۲٬۷۷۷ بایتی جمع کل). ‏`sce_sys/param.json`: ‏contentId ‏`UP9000-PPSA01959_00-ONIXHUB000000000`، ‏titleName ‏«Onix Hub»، ‏vaRange ‏۵۱۲GiB. ‏`lapy-manifest.json`: فریمور تأییدشده‌ی `["12.02"]` و ‏`console_validated: false`. هر شش ELF کمکی اجراهای معمولی ELF64/DYN هستند؛ ‏`eboot.bin` ‏(۴۲٬۳۹۰٬۳۱۱ بایت) فرمت SCE است، نه ELF.
- **سرشماری کلیدواژه** (شمارش substring روی `strings -n 6`): ‏ampr ‏۶۳۴، ‏oodle ‏۲۹۱، ‏patch ‏۲۷۰، ‏playgo ‏۲۵۲، ‏rar ‏۲۴۲، ‏kraken ‏۹۷، ‏lz4 ‏۹۱، ‏exfat ‏۵۸، ‏zstd ‏۵۸، ‏openssl ‏۵۱، ‏ufs ‏۳۵، ‏7z ‏۲۶، ‏ntfs ‏۱۴، ‏curl ‏۴، ‏http2 ‏۱. ‏**`ffmpeg`/`ffprobe`/`ffplay`: صفر** در ELF و در هر دو GUI.

جزئیات کامل: [REVERSE_ENGINEERING_REPORT.md](REVERSE_ENGINEERING_REPORT.md) (بخش ۱۹ تحلیل اول‌شخص باینری و بخش ۲۰ دور ۲۰۲۶-۱۲-۳۱ با کشف ماژول‌های جاسازی‌شده است)، گزارش آرشیوشده‌ی نشست موازی در [docs/external/](docs/external/)، سند ماژول‌های جاسازی‌شده در [docs/EMBEDDED_MODULES.md](docs/EMBEDDED_MODULES.md) و کارگاه مرورگری در [webui-workshop/](webui-workshop/).

## تفاوت بازسازی ما با مرجع

| جنبه | مرجع | این پروژه |
|---|---|---|
| ‏DT_NEEDED | ‏۹ کتابخانه (با OpenSSL/curl داخلی) | همان ۹ تا **به‌علاوه‌ی** ‏`libSceHttp2`/`libSceSsl` برای HTTPS بومی PS5 |
| ‏GUI وب | ‏۲٬۱۶۴٬۹۹۲ بایت (رمزگشایی‌شده در بالا) | بازسازی هم‌ارز از نظر کارکرد، ‏۲٬۱۶۵٬۴۹۶ بایت (‎+504‎ بایت، +۰٫۰۲٪)؛ **مجموعه‌ی روت API دقیقاً یکسان** |
| رمزنگاری GUI | ‏AES-128-CBC + XOR زنجیره‌ای `0xA3577267` | همان طرح، همان ثابت‌های کلید/IV |
| دارایی‌های AMPR/Oodle | شبیه‌سازی بومی AMPR (ایندکس‌های runtime زیر `/app0` و `fakelib/libSceAmpr.sprx`) | کانتینرهای مستند خودمان (`ONIXLZP1`/`ONIXZSP1`) با خطاهای صادقانه؛ خروجی بایت‌به‌بایت AMPR نیازمند SDK رسمی Oodle است |
| خروجی PKG | — | فقط پروفایل debug (امضای retail ممکن نیست) |
| زنجیره‌ی پچ فریم (`repack`، ‏`lih*`) | زنجیره‌ی کامل | پارامترها parse و log می‌شوند؛ زنجیره‌ی سطح فریم بازتولید نشده |
| ‏`eboot.bin` (UI نیتیو) | باینری فرمت SCE | دست‌نخورده؛ این پیلود UI وب را سرو می‌کند |

## بیلد

نیازمندی‌ها: ‏Python 3 با ‏`pycryptodome` (فایل `requirements-build.txt`) و یا toolchain ‏prospero با clang-18/lld-18 (مورد استفاده در CI) یا Zig برای بیلد fallback محلی.

```sh
pip install -r requirements-build.txt
make sdk        # آماده‌سازی هدرها/کتابخانه‌های SDK پلی‌استیشن ۵ زیر sdk/
make ps5        # -> onix-hub.elf (پیلود PS5)
make host       # -> onix-hub-host (بیلد هاست لینوکس)
make gui        # بازتولید بلاب GUI جاسازی‌شده از webui/index.html
```

‏CI (فایل `.github/workflows/build.yml`) با clang-18 بیلد می‌گیرد: ‏`make sdk`، ‏`make ps5`، ‏`make host` + smoke، ‏`make unit`، بررسی بایت‌به‌بایت بلاب GUI، آپلود ELF + ‏`SHA256SUMS` و انتشار ریلیز گیت‌هاب روی هر تگ ‏`v*`.

## تست

```sh
make unit       # ۶۷ assert موتورها: اوراکل‌های کریپتو، LZ4/ZSTD، ZIP، exFAT، رفت‌وبرگشت PKG، framing ‏Onix-Kraken
make smoke      # ۲۱۵ چک سرتاسری HTTP روی بیلد هاست (tools/smoke_test.sh)
```

هر دو سوئیت زیر ASan+UBSan هم با صفر گزارش sanitizer پاس می‌شوند. بردارهای تست کریپتو مستقل تأیید (oracle) شده‌اند (AES ‏FIPS-197، ‏SHA-2/SHA-3 ‏از hashlib، ‏XTS ترکیبی) — فایل `tests/unit_engines.c` را ببینید.

## ساختار ریپو

```
src/
  main.c httpd.c        نقطه‌ی ورود پیلود، سرور HTTP
  api.c api_eng.c api_extra.c   ‏API ‏REST (+ چسب موتورهای آرشیو/پچ)
  fm.c                  هسته‌ی فایل‌منیجر (ls، ops، jobها)
  job.c installq.c      جاب‌های ناهمگام، صف نصب PS5
  update.c              سرویس آپدیت (HTTP؛ HTTPS با SceHttp2 روی PS5)
  crypto.c embed_gui_blob.c     رمزگشایی بلاب GUI + بلاب جاسازی‌شده (تولیدشده)
  platform_ps5.c        نصب/حذف روی PS5 (SceAppInstUtil)، stubهای هاست
  cli.c pair.c settings.c notify.c home_tile.c util.c
  engine/               pkg.c zip.c rar.c exfat.c pack.c sha3.c aes_xts.c kraken.c
webui/index.html        سورس GUI وب (قرارداد همه‌ی ممیزی‌ها)
tools/
  embed_gui.py          ‏GUI -> بلاب رمز‌شده (AES-128-CBC + XOR زنجیره‌ای)
  extract_embedded.py   استخراج ماژول‌های SCE جاسازی‌شده از ELF مرجع
  smoke_test.sh         سوئیت تست سرتاسری ۲۱۵ چکی
tests/unit_engines.c    ‏۶۷ assert یونیت موتورها
REVERSE_ENGINEERING_REPORT.md   گزارش کامل مهندسی معکوس (بخش ۲۰ = همین دور)
docs/EMBEDDED_MODULES.md  ماژول‌های SCE جاسازی‌شده + نقشه‌ی دیکامپرسر Kraken
docs/external/          گزارش آرشیوشده‌ی نشست موازی
webui-workshop/         کارگاه مرورگری React/Vite (بیلد و تأییدشده)
BUILDING.md  VERIFICATION.md  HOME_SCREEN.md   یادداشت‌های پروژه
```

## محدودیت‌های شناخته‌شده (صادقانه)

- **هنوز تست روی سخت‌افزار PS5 انجام نشده.** مسیر HTTPS با SceHttp2 و صف نصب پیاده‌سازی و از نظر لینک با SDK تأیید شده‌اند، اما روی کنسول واقعی اجرا نشده‌اند.
- **زنجیره‌ی پچ سطح فریم بازتولید نشده** (`repack` و `lihorg/lihtgt/lihprev` پارس و به‌عنوان ignored لاگ می‌شوند)؛ ‏`dlcemu` به‌جای strip کردن، یادداشت صادقانه می‌دهد.
- **بایت‌به‌بایت بودن AMPR/Oodle بدون SDK رسمی Oodle دست‌یافتنی نیست** (خودِ `update.json` مرجع هم همین را می‌گوید)؛ ما کانتینرهای مستند خودمان را صادر می‌کنیم.
- **خواندن بومی NTFS/UFS2 وجود ندارد** (NTFS فقط از طریق mountهای لودر).
- **خروجی PKG فقط پروفایل debug است** — امضای retail ممکن نیست.
- **HTTPS روی هاست صادقانه در دسترس نیست** (بیلدهای هاست استک TLS ندارند)؛ دانلود HTTPS روی PS5 کار می‌کند.

## سلب مسئولیت

بازسازی تمیز و غیررسمی برای پژوهش interoperability و آموزش. وابسته به نویسندگان اصلی Onix Hub نیست. باینری‌های مرجع، نام‌ها و علائم تجاری متعلق به صاحبانشان هستند. استفاده با ریسک خودتان؛ رفتار روی سخت‌افزار واقعی PS5 تأیید نشده است.

هنوز فایل LICENSE اضافه نشده — به‌صورت پیش‌فرض همه‌ی حقوق محفوظ است.
