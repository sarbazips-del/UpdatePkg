# Onix Hub v18 — Reverse-Engineering & Reconstruction Report

> وضعیت سند: **به‌روزرسانی‌شده (2026-12-31)** — دور جدید تحلیل اول‌شخص روی خود باینری‌های مرجع
> (این بار دانلود‌شده و hash-تأییدشده در همین محیط) در **§۲۰** ثبت شد:
> کشف دو ماژول اجرایی SCE جاسازی‌شده در `.rodata`‌ی موتور مرجع (رانتایم AMPR و
> «ampr-emu-ng 0.4.0» شامل کدک کامل Kraken مرجع)، decode فرمت SELF، نقشه‌ی توابع
> دیکامپرسر، و پیاده‌سازی لایه‌های framing با تست واحد (UNIT ۶۷).
>
> وضعیت قبلی (2026-12-30): مأموریت ۱۰ ایتراسیونی کامل و ریلیز `v18-rebuilt.1` منتشر شده است.
> باینری‌های مرجع بعداً آپلود شدند و در **§۱۹ (به‌روزرسانی دوم)** به‌صورت اول‌شخص تحلیل شدند:
> هویت ELF/ZIP تأیید بایت‌به‌بایت، بلاب GUI رمزگشایی شد (۲٬۱۶۴٬۹۹۲ بایت؛ SHA-256 ‏`d44ed260…03495`)
> و برابری قرارداد API ثابت شد (۷۴ روت GUI مرجع = ۷۴ روت ما؛ سرور ما هر ۷۴ را پیاده کرده).
> README دوزبانه‌ی پروژه (انگلیسی پیش‌فرض + ‏`README.fa.md`) خلاصه‌ی اجرایی این وضعیت است.

## 1. خلاصه‌ی اجرایی

هدف: بازسازی واقعی و قابل‌اجرای Onix Hub v18 (سرور + موتورهای فایل + قراردادهای GUI) در
`sarbazips-del/UpdatePkg`، بدون هیچ پاسخ ثابت/نمایشی. کار روی کد موجود ریپو ادامه پیدا کرد؛
منبع قراردادها **خودِ GUI وب داخل ریپو** (`webui/index.html`، 2,165,496 B) بود که هر فراخوانی API
و هر فیلد پاسخی که می‌خواند از آن استخراج و با رفتار سرور تطبیق داده شد.

محدودیت تاریخی این گزارش: در زمان نگارش بخش‌های ۱ تا ۱۸ **باینری‌های مرجع در دسترس نبودند** (بخش ۲) و
بازسازی فقط از روی قرارداد GUI انجام شد. بعداً باینری‌ها آپلود و اول‌شخص تحلیل شدند (§۱۹، به‌روزرسانی دوم):
همه‌ی اعداد کلیدی مرجع (هش‌ها، ۲۴۰ ایمپورت، ۴۶٬۹۴۴ رشته، ۹ کتابخانه) درست از آب درآمدند، بلاب GUI با همان
طرح AES+XOR رمزگشایی شد و مجموعه‌ی روت‌های GUI مرجع دقیقاً با پیاده‌سازی ما یکی بود. تنها محدودیت باقی‌مانده:
**تست روی سخت‌افزار واقعی PS5 انجام نشده است** و خروجی AMPR بایت‌به‌بایت به SDK رسمی Oodle نیاز دارد.

این مأموریت در قالب ۱۰ ایتراسیون کامل (ممیزی → اصلاح → بیلد → تست → کامیت → پوش) اجرا شد. دستاوردها:

- ممیزی فیلدهای پاسخ GUI: ۹ فیلد گمشده پیاده‌سازی شد (`inside/dirs`، `parts/truncated`،
  `present/hadRuntime/current`، `readonly`، `phase/phase_ms`).
- ۲۰ مسیر GUI-فراخوانی که هیچ تستی نداشتند پیدا و پوشش داده شدند؛ سه باگ قراردادی واقعی پیدا و رفع شد
  (از جمله `fs/install-pkg` که پارامتر `paths` را نمی‌شناخت و `icon` با مقدار ثابت `true`).
- یک باگ موفقیت دروغین در `unpack` (وقتی مقصد فایل معمولی بود، هیچ‌چیز نوشته نمی‌شد ولی `ok:true`
  برمی‌گشت) در هندلر و هر پنج موتور extract رفع شد، و نشت فایل موقت در `pkg_extract_icon` اصلاح شد.
- تست واحد مستقل موتورها (`make unit`)، جاروی corruption، جاروی error-path و determinism اضافه شد.
- بیلد PS5 از صفر تأیید شد: `onix-hub.elf` ‏9,184,592 B، sha256
  `82d7c31a197a238a0d20b0d69fb16cb2649daa460536948f795c63e11502c7c7`.

اعداد نهایی تست (بخش ۱۲): **UNIT PASS=41 FAIL=0** · **SMOKE PASS=215 FAIL=0** (عادی و ASan+UBSan، صفر گزارش).
PR #8 روی `main` مرج شد و ریلیز **`v18-rebuilt.1`** منتشر گردید (بخش ۱۸).
یافته‌های یک نشست موازی که فایل‌های مرجع را دریافت و تحلیل کرده بود، به‌صورت ضمیمه‌ی §۱۹ با
برچسب منشأ و نتیجه‌ی اعتبارسنجی تک‌تک ادعاها اضافه شد (فایل‌های مرجع در *این* محیط همچنان در دسترس نیستند).

## 2. مشخصات فایل‌های مرجع و وضعیت دریافت

| فایل | اندازه‌ی اعلامی در متادیتای ریلیز | sha256 اعلامی در متادیتای ریلیز | وضعیت |
|---|---|---|---|
| `onix-hub.elf` (abasow/onix-hub v18) | 12,758,744 B | `a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768` | **دریافت نشد** |
| `PPSA01959.zip` | 28,051,066 B | `5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0` | **دریافت نشد** |

تلاش‌های دریافت (همه در همین محیط، شامل تلاش مجدد در هر ایتراسیون تا 2026-12-30):
`curl` (عادی و `--http1.1`)، Python urllib، و `gh release download` — همه در اتصال TLS به
`release-assets.githubusercontent.com:443` با `curl (35) OpenSSL SSL_ERROR_SYSCALL` شکست خوردند.
در مقابل `api.github.com` کار می‌کند (متادیتای ریلیز خوانده شد؛ اعداد بالا از همان‌جا هستند و چون فایلی
در دست نیست **تأیید نشده‌اند**). طبقه‌بندی مانع: دسترسی/شبکه (TLS به asset host)، نه ابزار یا کد.
طبق سیاست مأموریت: هیچ تحلیلی روی باینری مرجع ادعا نمی‌شود و کار مستقل ادامه یافت.

## 3. نتایج بررسی ELF مرجع

**هیچ بررسی‌ای روی ELF مرجع انجام نشده است** چون فایل دریافت نشد (بخش ۲). برای جلوگیری از هرگونه
ابهام: headerها، سگمنت‌ها، سیمبل‌ها، ایمپورت‌ها و دی‌کامپایلِ باینری `abasow/onix-hub` در این کار وجود ندارد.

تنها ELF بررسی‌شده، خروجی خودمان است (§11): هدر ELF معتبر، `EI_OSABI=9` (FreeBSD)، و ایمپورت‌های
`SceHttp2*` (CreateTemplate/CreateRequestWithURL/SendRequest/GetStatusCode/ReadData/
GetAllResponseHeaders/DeleteRequest/DeleteTemplate) و لینک `-lSceSsl` در `.dynsym` تأیید شد.

## 4. نتایج بررسی ZIP مرجع

`PPSA01959.zip` نیز دریافت نشد؛ استخراج امن و ممیزی فایل‌به‌فایل آن انجام نشده است.
منبع رفتارشناسی ما به‌جای آن، GUI وب موجود در همین ریپوست (`webui/index.html`) که قرارداد کامل API
(مسیرها، پارامترها، فیلدهای پاسخ، پیام‌های خطا) با ده‌ها خواندن مستقیم از کد GUI استخراج شد.
بلاب GUI بدون تغییر محتوایی و با همان سازوکار قبلی (`tools/embed_gui.py` → `src/embed_gui_blob.c`) جاسازی می‌شود.

## 5. فهرست قابلیت‌های شناسایی‌شده (از قرارداد GUI)

- سیستم job زنده: status/hold/cancel، درصد و مرحله، رویدادهای patch (phase 1–10)، ژورنال resume و کش تصویر.
- ساخت/استخراج: build و unpack و batch برای PKG، exFAT، ZIP، RAR، پک‌های LZ4/ZSTD؛ تبدیل (xconv/convert).
- patch محتوا: patchmap (exact/prefix/by-name fallback، tops)، اعمال patch روی dir/exFAT/ZIP/PKG با dry/strict/exact/addroot.
- ویرایش داخل آرشیو (fmop): rename/delete/mkdir داخل exFAT/ZIP/PKG با بازسازی و جایگزینی اتمیک؛ RAR فقط‌خواندنی.
- مرور آرشیو: arclist با انتخاب ریشه و فلو رمز ([PASSWORD_REQUIRED])، مرور فایل PKG/PFS، آیکون (icon0/pic0).
- فایل‌منیجر: ls (عادی/fast)، opها (کپی/حذف/تغییرنام/……)، اندازه‌ی پوشه (dsz/size)، خواندن متن، پیش‌نمایش، دانلود فایل و فایل داخل ایمیج.
- نصب/حذف عنوان: صف نصب (تکی و چندتایی با `paths`)، فهرست نصب‌ها، uninstall با content_id.
- سرویس به‌روزرسانی: چک/feed/دانلود/نصب و autoload (https فقط روی PS5 — بخش ۱۴).
- DLC build با یادداشت صادقانه برای `dlcemu`؛ playgo (زبان‌ها به‌صورت ماسک)؛ lz4trace؛ lz4runtime (قرارداد present/hadRuntime/current).
- دستگاه‌ها و جفت‌سازی: فهرست devices، kick؛ تنظیمات؛ خاموشی/خروج (shutdown، control/quit).

## 6. جدول مقایسه با UpdatePkg (وضعیت هر قابلیت)

| قابلیت | وضعیت |
|---|---|
| job status/hold/cancel + dump زنده‌ی خط‌ها | بازسازی شد — تست‌شده روی host |
| build/unpack/batch (pkg/exfat/zip/lz4/zstd) با cancel | بازسازی شد — تست‌شده روی host |
| patchmap (exact/prefix/by-name fallback/tops) و patchstatus با phase | بازسازی شد — تست‌شده روی host |
| اعمال patch روی dir/exFAT (و ZIP/PKG با مسیر rebuild کدشده) | بازسازی شد — dir/exFAT تست‌شده؛ ZIP/PKG در مسیر کد موجود است |
| fmop داخل exFAT/ZIP/PKG (extract→edit→rebuild→verify→replace) | بازسازی شد — هر سه فرمت تست‌شده |
| arclist (inside/dirs + [PASSWORD_REQUIRED]) | بازسازی شد — تست‌شده |
| staleparts (فهرست فقط‌خواندنی پارت‌ها) | بازسازی شد — تست‌شده |
| pkgicon pic0/icon0، fs/pkginfo با icon واقعی، /api/image | بازسازی شد — تست‌شده |
| fs/ls (fast=1)، fs/op (chmod بازگشتی)، readonly از access واقعی | بازسازی شد — تست‌شده |
| download/imgdl (بایت دقیق + Content-Disposition) | بازسازی شد — تست‌شده |
| install queue و uninstall | صف واقعی؛ اجرای نصب روی host صادقانه خطا می‌دهد (PS5-only)، روی سخت‌افزار تأییدنشده |
| update service (http همه‌جا؛ https روی PS5 با SceHttp2) | پیاده‌سازی واقعی؛ PS5 تأیید سخت‌افزاری نشده |
| dlcbuild با note برای dlcemu | build واقعی؛ برداشتن dlcemu بازتولید نشده (صادقانه note می‌شود) |
| LZ4/ZSTD | واقعی — فرمت کانتینر مستند خودمان (ONIXLZP1/ONIXZSP1)؛ سازگار با AMPR اختصاصی اصلی نیست |
| Oodle / AMPR اختصاصی | بازتولید نشده — هیچ ادعای byte-identical |
| زنجیره‌ی فریم‌به‌فریم patch (repack/lih/lih*) | بازتولید نشده — پارامترها parse و صادقانه «ignored» لاگ می‌شوند |
| خواندن NTFS/UFS2/FFPKG | ناموجود (NTFS فقط از طریق mountهای لودر PS5 در دسترس است، نه موتور فایل) |
| خروجی PKG | فقط پروفایل دیباگ (بدون کلیدهای retail امضا ممکن نیست) |
| تست روی سخت‌افزار PS5 | انجام نشده (دستگاه در دسترس نیست) |

## 7. قابلیت‌های بازسازی/اصلاح‌شده در این مأموریت (ایتراسیون ۱ تا ۸)

1. **ممیزی فیلدهای پاسخ** — `arclist`، `staleparts`، `lz4runtime`، `fmls.readonly` (RAR)، `patchstatus phase/phase_ms`.
2. **تست واحد موتورها** (§11B) — `tests/unit_engines.c` + هدف `make unit` + قدم CI: هش‌های FIPS، AES-128 با بردار رسمی
   FIPS-197، AES-XTS با اوراکل لایه‌ای (بردار حفظی غلط بود؛ موتور درست اثبات شد)، LZ4/ZSTD، ZIP واقعی، لبه‌های PKG/exFAT.
3. **جاروی corruption** — PKG بریده/مجیک‌خراب/خالی، ZIP نیم‌بریده، exFAT نیم‌بریده و RAR زباله‌ای: همه خطای صادقانه، سرور زنده.
4. **determinism** (§11D) — build تکراری PKG/ZIP/exFAT بایت‌به‌بایت یکسان (در unit و smoke قفل شد).
5. **پوشش مسیرها** (§11C) — ۲۰ مسیر تست‌نشده پوشش داده شد و سه باگ قراردادی رفع شد:
   `fs/install-pkg` (پارامتر `paths`)، `fs/pkginfo.icon` (مقدار واقعی به‌جای ثابت)، `/api/size` (`state:"done"`).
   همچنین باگ نشت tmp در `pkg_extract_icon` (آیکون PKG قبلی برای PKG بی‌آیکون «پیدا» می‌شد) اصلاح شد.
6. **readonly واقعی در fs/ls** از پروب `access(W_OK)` + تأیید کامل ASan ایتراسیون‌های ۱–۶.
7. **رفع موفقیت دروغین unpack** (§12) — مقصدِ فایل‌معمولی در هندلر و هر پنج موتور extract رد می‌شود؛
   خطای نوشتن فایل در `eng_pkg_extract` (CNT و PFS) دیگر بلعیده نمی‌شود.
8. **تأیید بیلد PS5 از صفر** + پروب robustness پروتکل HTTP در smoke.

## 8. تغییرات فایل‌به‌فایل

| فایل | تغییر |
|---|---|
| `src/api_eng.c` | `handle_arclist` (قرارداد inside/dirs و رمز)؛ فازهای `patchstatus`؛ گارد dst در `handle_unpack` |
| `src/api_extra.c` | `staleparts` فقط‌خواندنی؛ `size.state=done`؛ `fs/pkginfo` با icon واقعی؛ `/api/image` با fallback به pic0؛ پیش‌پاک‌سازی کاندیدهای tmp در `pkg_extract_icon` |
| `src/api.c` | قرارداد `paths` چندمسیره در `fs/install-pkg` (enqueue هر خط + پاسخ `queued/ids`) |
| `src/fm.c` | `readonly` واقعی در `onix_fs_ls_json` (پروب `access(W_OK)`) |
| `src/engine/pkg.c` | گارد «مقصد پوشه نیست» در extract؛ انتشار خطای نوشتن (CNT: `wf_fail` چسبان؛ PFS: پرچم `failed` در `extract_cb`)؛ اصلاح کامنت‌های کهنه‌ی digest |
| `src/engine/zip.c` / `rar.c` / `exfat.c` / `pack.c` | همان گارد مقصد در همه‌ی مسیرهای extract (و `pack_dir`) |
| `tests/unit_engines.c` | **جدید** — ۴۱ چک واحد مستقل از HTTP |
| `tools/smoke_test.sh` | بخش‌های corruption، determinism، پوشش مسیرها، readonly، error-path sweep، malformed-HTTP (‎+۲۶ چک در این مأموریت) |
| `Makefile` | هدف `unit` (کامپایل+اجرای تست واحد) و ثبت در `.PHONY` |
| `.github/workflows/build.yml` | قدم «Engine unit tests (§11B)» بعد از smoke |

(موتورهای پایه، httpd، سیستم job و HTTPS روی PS5 در جلسات قبلی همین شاخه ساخته شده بودند و در این
۱۰ ایتراسیون فقط در نقاط بالا دست خوردند.)

## 9. زبان‌های برنامه‌نویسی

- **C (gnu11)** — تمام سرور، موتورها و پلتفرم (بدون تغییر زبان؛ توجیه: ABI/PIE پیلود PS5، موتورهای موجود، و هزینه‌ی بازنویسی پرریسک).
- **Python** — ابزارهای `tools/` (جاسازی GUI و اسکریپت‌های ممیزی یک‌بارمصرف که کامیت نشدند).
- **Bash** — `tools/smoke_test.sh`؛ **YAML** — گردش‌کار CI.
- زنجیره‌ی Zig (`zig cc`/`ld.lld`) فقط ابزار بیلد است؛ هیچ سورس Zigای در محصول نیست.

## 10. تغییرات معماری

معماری کلان ثابت ماند (یک باینری C، سرور HTTP داخلی، GUI جاسازی‌شده، موتورهای فایل مستقل در `src/engine/`).
تغییرات این مأموریت افزایشی و لایه‌ای بودند:

- لایه‌ی قرارداد: هندلرهای arclist/staleparts/lz4runtime با معنای واقعی GUI بازتعریف شدند (رفتار قبلی یا حذف می‌کرد یا فهرست خام می‌داد).
- ماشین حالت patch یک بُعد نمایش (phase) گرفت تا رندر GUI بدون حدس کار کند.
- لایه‌ی گارد خروجی: ابتدا در هندلر unpack و سپس در خود موتورهای extract، «مقصد باید پوشه باشد» و انتشار خطای نوشتن اجباری شد — یعنی موفقیت ساختگی از نظر ساختاری ناممکن است، نه فقط در یک مسیر.
- تست لایه‌ای شد: واحد (بدون HTTP) زیر CI جدا از smoke یکپارچه اجرا می‌شود.

## 11. نتایج بیلد

| هدف | نتیجه |
|---|---|
| host (`make host`) | ✅ موفق |
| unit (`make unit`) | ✅ موفق — PASS=41 (بخش ۱۲) |
| PS5 محلی (`rm -rf build && make ps5`، Zig fallback) | ✅ موفق — `onix-hub.elf` ‏**9,184,592 B**، sha256 `82d7c31a197a238a0d20b0d69fb16cb2649daa460536948f795c63e11502c7c7`، ‏`EI_OSABI=9` |
| PS5 در CI/ریلیز (clang-18 واقعی + prospero) | ✅ موفق — **3,707,848 B**، sha256 `d29b917b841679686c20cdff9947547cf98b41e1c7ca42b96fbf5ba92899a9ab` (digest دارایی در API گیت‌هاب؛ تفاوت اندازه با بیلد Zig عمدتاً اطلاعات دیباگ/سیمبل است، سورس یکی است) |
| ایمپورت‌های SceHttp2 در ELF | ✅ حاضر (`nm -D`: CreateTemplate/CreateRequestWithURL/DeleteRequest/DeleteTemplate/GetAllResponseHeaders/GetStatusCode/Init/ReadData و …) |
| CI روی هر کامیت این مأموریت | ✅ ۸ اجرای متوالی موفق (بخش ۱۷) |

بازتولید محلی:

```bash
pip install --break-system-packages -r requirements-build.txt   # ziglang در صورت نیاز
make sdk        # دریافت ps5-payload-sdk (بار اول)
make host && bash tools/smoke_test.sh     # PASS=215
make unit                                  # PASS=41
make ps5                                   # onix-hub.elf
```

## 12. نتایج تست‌ها (لایه‌ای)

| لایه | نتیجه |
|---|---|
| واحد موتورها (`make unit`) | ✅ **PASS=41 FAIL=0** — هش‌ها با بردار FIPS (تأیید hashlib)، AES-128 ‏FIPS-197 (‎`69c4e0d8…`) و بردار کلیدصفر (‎`66e94bd4…`)، AES-XTS با مقادیر ترکیب‌دستی روی AES تأییدشده، راندتریپ LZ4/ZSTD، ZIP واقعی miniz + رد آرشیو خراب، exFAT، PKG: build→inspect→extract بایت‌دقیق + determinism + رد dst فایلی |
| smoke روی host | ✅ **PASS=215 FAIL=0** |
| smoke زیر ASan+UBSan | ✅ **PASS=215 FAIL=0**، صفر گزارش sanitizer |
| corruption | ✅ ورودی‌های بریده/خراب در همه‌ی فرمت‌ها خطای صادقانه، سرور زنده |
| error-path (§12) | ✅ پارامتر خالی/نامعتبر در build/unpack/patch/fmop/fs: ‏`ok:false`، بدون موفقیت دروغین |
| determinism (§11D) | ✅ PKG/ZIP/exFAT: دو build پشت‌سرهم byte-identical ‏(`cmp`) |
| robustness پروتکل | ✅ درخواست بدشکل و هدر ۱۰۰KB سرور را نمی‌خواباند |
| روی سخت‌افزار PS5 | ⏳ انجام نشده — دستگاه در دسترس نیست؛ تست host جای تست PS5 جا زده نشده است |

## 13. مقایسه‌ی خروجی با مرجع

**انجام نشده است** — فایل‌های مرجع دریافت نشدند (بخش ۲)، پس هیچ ادعای «خروجی برابر مرجع» یا شباهت باینری وجود ندارد.
نزدیک‌ترین شواهد موجود و صادقانه:

- determinism داخلی: خروجی‌های خودمان روی build تکراری بایت‌یکسان‌اند (§12) — این «قابل‌بازتولید بودن» است، نه برابر بودن با مرجع.
- roundtrip بایت‌دقیق نسبت به ورودی خودمان (PKG/ZIP/exFAT/LZ4/ZSTD و patch).
- قراردادهای GUI (که تنها مرجع رفتاری در دسترس بود) فیلدبه‌فیلد تطبیق داده شدند (§۵ و §۷).

## 14. محدودیت‌های باقی‌مانده (صریح)

1. **زنجیره‌ی فریم‌به‌فریم patch بازتولید نشده**: پارامترهای `repack`/`lih*` خوانده و با لاگ «ignored» رد می‌شوند؛ `dlcemu` فقط به‌صورت یادداشت صادقانه در build ثبت می‌شود (برداشتن امولاتور انجام نمی‌شود).
2. **AMPR اختصاصی و Oodle بازتولید نشده‌اند**؛ فرمت LZ4/ZSTD ما کانتینر مستند و رفت‌وبرگشت‌پذیر خودمان است و ادعای سازگاری بایتی با AMPR اصلی ندارد.
3. **خواندن NTFS/UFS2/FFPKG وجود ندارد** (NTFS فقط از مسیر mountهای لودر روی کنسول در دسترس است، نه موتور فایل).
4. **خروجی PKG فقط پروفایل دیباگ** است؛ امضای retail بدون کلیدهای کنسول ممکن نیست.
5. **HTTPS روی host وجود ندارد** (دانلود https روی host خطای صادقانه‌ی «no TLS» می‌دهد)؛ روی PS5 با SceHttp2 پیاده شده ولی روی سخت‌افزار تأیید نشده (بخش ۱۵).
6. **باینری‌های مرجع در دسترس نیستند** (§۲) — هر مقایسه/دیفرانسیل با اصل ممکن نشد.
7. پروب `readonly` با ‏`access(W_OK)` بهترین تلاش صادقانه است؛ روی رسانه‌های خاص PS5 ممکن است با رفتار mount تفاوت داشته باشد.
8. **واگرایی شبکه با مرجع**: طبق گزارش موازی (§۱۹)، مرجع با ۹ کتابخانه‌ی SCE لینک شده و HTTP(S) را با
   OpenSSL/curl باندل‌شده انجام می‌دهد؛ ما SceHttp2/SceSsl سیستم را انتخاب کردیم. هر دو مسیر واقعی‌اند
   ولی رفتار لبه‌ای (redirect، هدرها) یکسان نیست.

## 15. موارد تأییدنشده

- اجرای روی سخت‌افزار PS5 (همه‌ی مسیرها): بیلد و لینک تأیید شده، اجرا روی کنسول **نه**.
- فراخوانی‌های `sceHttp2SetAutoRedirect`/`sceHttp2GetAllResponseHeaders` بر اساس پروتوتایپ‌های نمونه‌ی رسمی SDK نوشته شده‌اند؛ لینک موفق است ولی رفتار runtime روی کنسول دیده نشده.
- رفتار باینری مرجع در همه‌ی موارد بالا (چون فایل‌ها نیستند)؛ از جمله اینکه آیا GUI روی کنسول واقعی ما را با همان فیلدها صدا می‌زند (قرارداد از روی سورس GUI استخراج شده، نه از اجرای زنده‌ی مرجع).

## 16. لینک کامیت‌ها (این مأموریت، روی PR #8)

- ایتراسیون ۱ — `2952f4ca6089d952f99022262cf5b52fae673dd4`: https://github.com/sarbazips-del/UpdatePkg/commit/2952f4ca6089d952f99022262cf5b52fae673dd4
- ایتراسیون ۲ — `bec1a87f8fcac440b02fc64680c2861e0361d72`: https://github.com/sarbazips-del/UpdatePkg/commit/bec1a87f8fcac440b02fc64680c2861e0361d72
- ایتراسیون ۳ — `672ccdca77ca830f89004b007d56f5e1acf3a90`: https://github.com/sarbazips-del/UpdatePkg/commit/672ccdca77ca830f89004b007d56f5e1acf3a90
- ایتراسیون ۴ — `1942046ba86752fac191095751f37faf2b6f68a6`: https://github.com/sarbazips-del/UpdatePkg/commit/1942046ba86752fac191095751f37faf2b6f68a6
- ایتراسیون ۵ — `981c34446a7d38dcf359bb4776304f19672b2b89`: https://github.com/sarbazips-del/UpdatePkg/commit/981c34446a7d38dcf359bb4776304f19672b2b89
- ایتراسیون ۶ — `75be0acb1ce02bc3bfc739350f7aa0eb065794`: https://github.com/sarbazips-del/UpdatePkg/commit/75be0acb1ce02bc3bfc739350f7aa0eb065794
- ایتراسیون ۷ — `a98a778bf11d0594cecbee977a829c1d57e92a2f`: https://github.com/sarbazips-del/UpdatePkg/commit/a98a778bf11d0594cecbee977a829c1d57e92a2f
- ایتراسیون ۸ — `46f203252e14b44e1f5ac0086489b36984b16a54`: https://github.com/sarbazips-del/UpdatePkg/commit/46f203252e14b44e1f5ac0086489b36984b16a54
- ایتراسیون ۹ (گزارش) — `e8d5da5`: https://github.com/sarbazips-del/UpdatePkg/commit/e8d5da5
- مرج PR #8 روی `main` — `0cf48d898fb9f970a8217ba604323f8b951c1c63`: https://github.com/sarbazips-del/UpdatePkg/commit/0cf48d898fb9f970a8217ba604323f8b951c1c63

## 17. لینک گردش‌کارها (CI)

هر هشت اجرا موفق (`completed/success`):

- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52793156123 (2952f4c)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52794229365 (bec1a87)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52794501111 (672ccdc)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52794699669 (1942046)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52795401804 (981c344)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52796198819 (75be0ac)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52796783715 (a98a778)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52796910475 (46f2032)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52797562400 (e8d5da5، گزارش)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52798068193 (0cf48d8، روی main پس از مرج)
- https://github.com/sarbazips-del/UpdatePkg/actions/runs/52798526811 (0cf48d8، تگ v18-rebuilt.1 — build و release موفق)

## 18. لینک انتشار

**ریلیز منتشر شد:** https://github.com/sarbazips-del/UpdatePkg/releases/tag/v18-rebuilt.1

- تگ `v18-rebuilt.1` روی کامیت مرج `0cf48d898fb9f970a8217ba604323f8b951c1c63` (ادغام PR #8 روی `main`).
- گردش‌کار تگ (اجرا 52798526811): هر دو job ‏`build` و `release` موفق؛ CI روی `main` پس از مرج هم سبز بود (52798068193).
- دارایی‌ها (طبق متادیتای API گیت‌هاب — دانلود مستقیم در این محیط به‌خاطر بلاک TLS روی
  `release-assets.githubusercontent.com` ممکن نشد، همان محدودیت بخش ۲):
  - `onix-hub.elf` — **3,707,848 B** — sha256:`d29b917b841679686c20cdff9947547cf98b41e1c7ca42b96fbf5ba92899a9ab`
  - `SHA256SUMS` — 79 B — sha256:`629d8b23a23aafcab9e2195ac5fff910cd0a3c61bc6302d0a6a4f0860a258a2a`

انتشار فقط از بیلد واقعاً موفق CI انجام شد (سیاست مأموریت). تفاوت اندازه‌ی این ELF با بیلد محلی Zig
(بخش ۱۱) از زنجیره‌ابزار متفاوت است (clang-18/prospero در CI در برابر Zig fallback لوکال)، نه از سورس.


## ۱۹. ضمیمه — یافته‌های نشست موازی و اعتبارسنجی آن‌ها

**منشأ:** کاربر در 2026-12-30 گزارش کامل یک نشست موازی (DeepSeek cloud) را پیوست کرد؛ عیناً و بدون
ویرایش در `docs/external/REVERSE_ENGINEERING_REPORT-deepseek.md` بایگانی شده است. اسکلت وبِ «کارگاه
تحلیل» آن نشست هم در `webui-workshop/` نگه داشته شد (پوشه‌ی `src/` آپلود نشده و پروژه فعلاً بیلدپذیر نیست).
آن نشست فایل‌های مرجع را در محیط خودش دریافت و تحلیل کرده بود؛ **این محیط همچنان نمی‌تواند باینری‌ها را
دانلود کند** (§۲)، پس ادعاهای درون‌باینری زیر «گزارش‌شده» می‌مانند و با کراس‌چک‌های ممکن سنجیده شده‌اند.

### اعتبارسنجی انجام‌شده در همین مخزن — همه ✓

| ادعای گزارش موازی | روش بررسی ما | نتیجه |
|---|---|---|
| هش هر دو فایل مرجع (`a7d72676…` / `5aeb0794…`) | مقایسه با متادیتای مستقل API گیت‌هاب (§۲) | ✓ دقیقاً یکی |
| محتوای `update.json` مرجع (نسخه ۱۸، یادداشت Oodle «byte-for-byte identical»، سایز 12.2) | واکشی مستقیم `repos/abasow/onix-hub/contents/update.json` از API در همین نشست | ✓ عین متن تأیید شد |
| ثابت‌های رمز GUI: کلید VA ‏`0x555f10`، ‏IV ‏`0x554e60`، تابع XOR ‏`0x1c9650`، کلید `0xA3577267` | مقایسه با `tools/embed_gui.py` + سازگاری دیس‌اسمبلی گزارش‌شده با فرمول کد | ✓ دقیقاً منطبق |
| شمارش ارجاع ff* در GUI ‏(۳۱۴/۷۵۴/۴۴۱) | `grep -oi` روی `webui/index.html` | ✓ دقیقاً همان اعداد |
| ۷۹ مسیر API در نسخه‌ی پایه | شمارش مسیرها در کامیت `df9c989` | ✓ ۷۹ |
| پاسخ‌های ثابت در پایه (patchmap/autoload با متن «not reconstructed» و…) | `git grep` در `df9c989` | ✓ عین متن‌ها موجود بود (در ایتراسیون‌های ۱–۱۰ رفع شدند) |
| اجرای smoke ‏`PASS=112` در آن بازه | تاریخچه‌ی همین مخزن | ✓ سازگار |

نتیجه: **هر ادعای قابل‌تأیید بدون باینری، دقیق درست بود.** این موضوع اعتبار ادعاهای درون‌باینری زیر را
«سازگار و محتمل» می‌کند، ولی آن‌ها را به تأیید اول‌شخص تبدیل نمی‌کند؛ تا وقتی خود فایل‌ها در این محیط
نباشند، همین برچسب را نگه می‌داریم.

### یافته‌های گزارش‌شده — تأییدنشده توسط ما (نیازمند خود فایل‌ها)

- **ELF مرجع:** ELF64/FreeBSD/PIE، ‏entry ‏`0x0`، ‏۴ سگمنت (۳ LOAD + ‏DYNAMIC)، ‏۲۱ سکشن، ‏Build ID
  ‏`702b67b4f2f1ca696100c90243fb2c8d`، ‏۲۴۰ ایمپورت UND، ‏۷ اکسپورت، ‏۹ کتابخانه‌ی DT_NEEDED، ‏۴۶٬۹۴۴ رشته.
  بزرگ‌ترین سکشن‌ها: `.rodata 0x6d07c0`، `.text 0x4da67d`، `.bss 0x4ca49c`.
- **DT_NEEDED مرجع** نُه کتابخانه‌ی SCE است و **`libSceHttp2`/`libSceSsl` ندارد**؛ طبق `notices/` داخل ZIP،
  مرجع OpenSSL و curl را باندل می‌کند (§۱۴ را ببینید).
- **اثر انگشت کامپایلر:** رشته‌های `%SCE_PROSPERO_SDK_DIR%\host_tools\bin\prospero-llvm-readelf.exe` و
  `libclang_rt.profile-x86_64` → کامپایل با prospero-clang رسمی SDK.
- **ZIP ‏PPSA01959:** ‏۷۷ ورودی (۶۸ فایل + ۹ پوشه طبق JSON تولیدشده‌ی `analysis.json`؛ متن گزارش موازی ۷۰+۷ نوشته بود)، مجموع غیرفشرده ۷۰٬۴۳۵٬۲۲۹ بایت (ZIP اصلی)، بدون Zip-Slip؛ در 7z دریافتی دو فایل notices صفر شده‌اند و جمع ۷۰٬۴۲۲٬۴۵۲ است (به‌روزرسانی دوم پایین)؛ شامل
  ELFهای کمکی (`updater.elf`، `relauncher.elf`، `pkg-installer.elf`، `rar-extract.elf` ‏۵٬۹۹۱٬۷۵۲ B،
  `lapy.elf`، `browser-capture.elf`)، `eboot.bin` ‏۴۲٬۳۹۰٬۳۱۱ B با مَجیک SCE ‏`0x1D3D154F`، `libc.prx`،
  فونت‌های Noto، آیکون‌های `sce_sys` و پوشه‌ی `notices/` با فهرست وابستگی‌ها (libarchive، OpenSSL، curl،
  unRAR، miniz/bzip2، stb_image، harfbuzz، SheenBidi، QuickJS، ps5-react، Anime4K، ArtCNN، Dear ImGui،
  Mesa/NanoVG/SDL2/Sokol). `param.json`: ‏`titleId=PPSA01959`، ‏`contentId=UP9000-PPSA01959_00-ONIXHUB000000000`.
  کانتینرهای SCE رمزگشایی نشدند.
- **نقشه‌ی قابلیت از رشته‌ها:** حضور پررنگ FFPFS/PFS ‏(۴۰۰ برخورد)، Oodle/Kraken ‏(۳۳۵)، RAR/7z ‏(۳۰۵)،
  PlayGo ‏(۲۴۱)، Patch ‏(۲۵۶) و موارد دیگر (جدول کامل در گزارش موازی). با ارجاع‌های GUI (§۵) هم‌جهت است
  ولی شمارش‌ها توسط ما بازتولید نشده‌اند.
- **بلاب GUI:** آن نشست با سه استراتژی اسکن هیچ بلوک رمزگشایی‌شونده‌ای به HTML/JS نیافت؛ یعنی تطابق
  بایت‌به‌بایت GUI جاسازی‌شده‌ی ما با مرجع **همچنان تأییدنشده** است (CI فقط خودسازگاری را ثابت می‌کند؛ §۱۵).
- **کارگاه مرورگری** آن نشست (پارسر ELF/ZIP در مرورگر؛ ۲۱+۸ بررسی PASS روی فایل‌های واقعی): سورس کاملش (`src/` و `tools/`) در آپلود بعدی رسید، در `webui-workshop/` یکپارچه شد و بیلدش همین‌جا تأیید شد (به‌روزرسانی پایین).

### نسبت نقشه‌راه پیشنهادشده‌ی آن نشست با کار انجام‌شده‌ی ما

| پیشنهاد نشست موازی | وضعیت کنونی |
|---|---|
| ‏P0: حذف پاسخ‌های ثابت و اتصال به وضعیت واقعی job | ✅ انجام شد (ایتراسیون‌های ۱–۷) |
| ‏P0: لایه‌ی job با cancel/hold/resume واقعی | ✅ انجام شد |
| ‏P1: درایورهای `ffpkg`/`ffpfs`/`ffpfsc` پشت ABI واحد | ⏳ همچنان ناموجود (§۱۴) |
| ‏P1: صف نصب روی `libSceAppInstUtil` | ✅ پیاده‌سازی شده (`platform_ps5.c`؛ تأیید سخت‌افزاری نشده) |
| ‏P2: سیاست کدک Oodle | ⏳ صادقانه: Kraken/Oodle با note نادیده گرفته می‌شوند؛ «byte-identical» نیازمند SDK رسمی (تأییدشده با متن `update.json`) |
| ‏P2: بازیابی بلاب GUI با دی‌کامپایلر | ⏳ باز است؛ اسکن‌های نشست موازی هم نتیجه ندادند |

### به‌روزرسانی: دریافت سورس کارگاه و اعتبارسنجی اول‌شخص موتور آن

در آپلود بعدی کاربر، کل پروژه‌ی کارگاه به‌صورت ZIP تغییرنام‌یافته به `.txt` رسید (406,274 بایت؛ مَجیک
`PK` سالم و بدون هیچ ورودی traversal؛ sha256 فایل دریافتی `4be4d0955fa8f441e0b0ec1fa4fa51a2d7d06598956c8531ace4405e3251e357`).
توجه: **باینری‌های مرجع در این آپلود نبودند** — محتوا همان پروژه‌ی کارگاه است (۳۶ ورودی). اقدام‌های اول‌شخص روی آن:

- **بیلد کارگاه اینجا تأیید شد:** ‏`npm ci` ✓، ‏`npm run build` ✓ ‏(تک‌فایل `dist/index.html` ‏396,676 بایت)، ‏`npx tsc --noEmit` ✓ بدون خطا.
- **پارسر ELF آن‌ها (`src/lib/binary.ts`) روی ELF خودمان (بیلد Zig، unstripped) اجرا و با `readelf` کراس‌چک شد:**
  هش SHA-256 و فیلدهای هدر (ELF64/FreeBSD/x86-64/DYN/entry=0) و فهرست NEEDED (۱۱ کتابخانه: ۹ تای مرجع +
  ‏`libSceHttp2`/`libSceSsl` ما) دقیق منطبق بود؛ شمارش رشته‌ها (16,072 در برابر 16,297 ‏GNU ‏`strings -n 6`)
  همان الگوی اختلاف ‎~‎1% اعداد مرجع آن‌ها (46,611 در برابر 46,944) را نشان داد.
- **باگ واقعی پیدا و اصلاح شد:** پارسر JS ایمپورت‌ها را از هر دو جدول `.dynsym` و `.symtab` می‌شمارد و روی
  باینری unstripped دوبار می‌شمارد (ما: ۳۲۸ در برابر ۱۶۵ واقعی طبق readelf). اصلاح: ترجیح `.dynsym` و فال‌بک به
  `.symtab` فقط در نبود آن → بازاعتبارسنجی: ۱۶۴ ایمپورت نام‌دار + ۳ اکسپورت، دقیقاً مطابق readelf.
- **ادعای «۲۴۰ ایمپورت» مرجع برقرار ماند:** در `analysis.json` سکشن `.dynsym` مرجع ‏`0x1740` بایت است ‏(۲۴۸ ورودی
  ۲۴بایتی = ۲۴۰ ‏UND + ‏۷ اکسپورت + ورودی null) و ELF مرجع **`.symtab` ندارد** (stripped؛ فقط ۲۱ سکشن)، پس
  هیچ دوبارشماری در عدد آن‌ها نیست. اکسپورت‌های ۷تایی مرجع: ‏`gmtime,mprotect,mmap,localeconv,_DefaultRuneLocale,strcasecmp,dup`.
- **از `analysis.json` (داده‌ی تولیدشده‌ی نشست موازی):** فقط **۱۲ رشته‌ی `/api/`** در متن ELF مرجع هست
  (از جمله `/api/control/quit`، `/api/shutdown`، `/api/status`، `/api/system`، `/api/pair` و تکه‌های
  `/api/shuH` و `/api/staH` در کنار خود رشته‌های کامل؛ به‌علاوه‌ی URLهای احراز هویت PlayStation) —
  یعنی بیشتر اندپوینت‌ها داخل بلاب رمز‌شده‌ی GUI یا ساخته‌شده در کد هستند، هم‌جهت با نتیجه‌ی منفی اسکن بلاب.
  مسیرهای runtime ‏AMPR هم مشخص شد: ‏`/app0/ampr_emu.index(.bak/.tmp/.log)`، ‏`ampr_assets.index.runtime`،
  `ampr_commands.bin`، ‏`ampr_zstd.index`، ‏`/data/.onixhub_unz`، ‏`/data/ampr_cache`، ‏`/app0/kraken.image`.
  مانیفست ZIP در JSON دقیق شد: ‏۶۸ فایل + ۹ پوشه زیر `PPSA01959/`؛ ELFهای کمکی با اندازه‌های دقیق
  (`rar-extract.elf` ‏5,991,752؛ `browser-capture.elf` ‏128,856؛ `lapy.elf` ‏155,072؛ `pkg-installer.elf` ‏110,728؛
  `relauncher.elf` ‏110,408؛ `updater.elf` ‏111,968)، ‏`eboot.bin` ‏42,390,311، `libc.prx` ‏1,284,674.

### به‌روزرسانی دوم: تحلیل اول‌شخص باینری مرجع (ELF + ‏PPSA01959.7z + رمزگشایی GUI)

کاربر خود باینری‌ها را آپلود کرد (`onix-hub.elf` با نام `.txt` و `PPSA01959.7z` با نام `.7z.txt`).
همه‌ی اعداد این بخش **اول‌شخص** و روی فایل‌های دریافتی اندازه‌گیری شده‌اند:

**ELF ‏(`onix-hub.elf`، ‏۱۲٬۷۵۸٬۷۴۴ بایت، SHA-256 ‏`a7d72676…77768` — بایت‌به‌بایت منطبق با متادیتای GitHub و با ELF جاسازی‌شده داخل 7z):**
- ELF64 LE، ‏OSABI=FreeBSD (9)، ‏DYN/PIE، ‏entry=0، ‏۴ هدر برنامه، ‏۲۱ سکشن (۲۰ + NULL)، ‏BIND_NOW و FLAGS_1 ‏`NOW|PIE`.
- ‏`.text` ‏@VA ‏0 ‏(0x4da67d)، ‏`.rodata` ‏@0x52be40 ‏(0x6d07c0)، ‏`.bss` ‏0x4ca49c؛ Build ID: ‏`702b67b4f2f1ca696100c90243fb2c8d`.
- ‏۹ ‏NEEDED با اسپلینگ لودر (پسوند `.sprx`): ‏libSceIpmi، libSceAppInstUtil، libSceSystemService، libSceUserService، libSceVideoOut، libScePad، libkernel_web، libSceLibcInternal، libSceNet — **بدون SceHttp2/SceSsl** (تأیید اول‌شخص §14.8).
- ‏`.dynsym` ‏۰x۱۷۴۰ بایت = ۲۴۸ ورودی: **۲۴۰ ایمپورت** (۲۳۰ ‏UND + ۱۰ ‏weak-UND) و **۷ اکسپورت**:
  ‏`dup`@0x121d0، `gmtime`@0x14760، `strcasecmp`@0x221e0، `mprotect`@0x2102c0، `mmap`@0x210340،
  `localeconv`@0x244f00، `_DefaultRuneLocale`@0x9bdc50. بدون `.symtab` (stripped).
- رشته‌ها (`strings -n 6`): ‏**۴۶٬۹۴۴** — دقیقاً عدد `analysis.json`. در متن خام فقط همان ۱۲ رشته‌ی `/api/` (بخش قبلی) هست؛
  دیس‌اسمبل اول‌شخص نشان داد حلقه‌ای در ‎~0x1c95e0‎ رشته‌های ۱۲بایتی را با XOR‏0x5A زنجیره‌ای در runtime می‌سازد —
  تکه‌های `/api/shuH` و `/api/staH` در کنار خود رشته‌های کامل از همین overlap/بازسازی می‌آیند.
- شمارش کلیدواژه (substring روی `strings -n 6`): ampr ‏۶۳۴، oodle ‏۲۹۱، patch ‏۲۷۰، playgo ‏۲۴۸، rar ‏۲۴۲، kraken ‏۹۷،
  lz4 ‏۹۱، exfat ‏۵۸، zstd ‏۵۸، openssl ‏۵۱، ufs ‏۳۵، 7z ‏۲۶، ntfs ‏۱۴، curl ‏۴، http2 ‏۱.
  ‏`ffmpeg/ffprobe/ffplay`: **۰ در ELF و ۰ در هر دو GUI** — برچسب‌های «قابلیت» گزارش موازی از corpus دیگری (notices و…) آمده بودند.

**رمزگشایی اول‌شخص بلاب GUI (تابع `0x1d1e90`) — نتیجه‌ی اصلی این دور:**
- ساختار تابع (دیس‌اسمبل): قفل mutex سراسری (`.bss` ‏0xe56800)، اگر ساخته شده بود برگرد؛ ‏`malloc(0x210911)`،
  ‏`memcpy(dst, 0x775a40, 0x210910)` — یعنی بلاب در VA ‏`0x775a40` به طول ۲٬۱۶۵٬۰۰۸ بایت؛
  AES-128-CBC با کلید VA ‏`0x555f10` و IV ‏VA ‏`0x554e60` (هر دو بایت‌به‌بایت با ثابت‌های `tools/embed_gui.py` ما یکی‌اند؛ خودمان از `.rodata` خواندیم)؛
  unpad ‏PKCS7 (‏pad=16)؛ سپس XOR زنجیره‌ای کلید ‎0xA3577267‎ (‏`mov $0xa3577267,%r8d` در ‎0x1d2153‎ دقیقاً؛ حلقه‌ی scalar با ‎`+0xa7`/`+0x9d`/`shrx`/`^0x5a` و بدنه‌ی AVX2 با ثابت broadcast ‏0x5a در ‏`0x55a4c0`).
- خروجی رمزگشایی (اجرا با همان الگوریتم پیاده‌سازی‌شده در اینجا): HTML ‏**۲٬۱۶۴٬۹۹۲ بایتی**،
  ‏SHA-256 ‏`d44ed2606d14bffd4bc8f3a71029b365615b7a700b1518f898388a2e09803495`،
  آغاز: ‏`<!doctype html><html lang="az" data-mode="dark" data-theme="onix">`.
- **مقایسه با GUI ما ‏(`webui/index.html`، ‏۲٬۱۶۵٬۴۹۶ بایت): مجموعه‌ی لیترال‌های `/api/` دو GUI دقیقاً یکی است
  (۷۴ = ۷۴، تفاضل متقارن خالی)** و سرور ما هر ۷۴ روت را پیاده کرده است (‏۷۹ لیترال سروری شامل aliasها).
  متن کامل دو GUI یکسان نیست (بازسازی functional؛ اختلاف اندازه ‎+504‎ بایت ‎(+۰٫۰۲٪)‎) اما **قرارداد APIکاملاً منطبق است**.

**‏PPSA01959.7z (‏۲۳٬۷۷۰٬۳۶۲ بایت، SHA-256 ‏`009d739ed5f27303a9fa3a22d1262ae4714673e4f3e7ecedafdefae031ea210e`):**
- ۷۷ ورودی = ۶۸ فایل + ۹ پوشه؛ استخراج با py7zr؛ جمع بایت فایل‌ها ۷۰٬۴۲۲٬۴۵۲.
  ELF جاسازی‌شده: هش دقیقاً `a7d72676…77768` ‏(همان آپلود مستقل).
- مقایسه با `analysis.json` (ساخته‌شده از ZIP اصلی ۲۸٬۰۵۱٬۰۶۶ بایتی): ‏۶۶ فایل اندازه‌به‌اندازه منطبق؛
  دو فایل در 7z **صفر** شده‌اند: ‏`notices/ps5-opengl/VK-GL-CTS.txt` ‏(در ZIP ‏۱۱٬۵۶۰ بایت) و
  `notices/ps5-react-LICENSE-ATTRIBUTION` ‏(‏۱٬۲۱۷ بایت) — دقیقاً اختلاف ۱۲٬۷۷۷ بایتی جمع کل (احتمالاً آرتیفکت re-pack توسط آپلودکننده).
- ‏`sce_sys/param.json`: ‏contentId ‏`UP9000-PPSA01959_00-ONIXHUB000000000`، ‏titleId ‏`PPSA01959`، ‏titleName «Onix Hub»،
  contentVersion ‏`01.000.000`، ‏vaRange ‏۵۱۲GiB ‏و pagetable ‏۲۵۶MiB (eboot native-ui سنگین).
- ‏`lapy-manifest.json`: ‏build_id ‏`aa6d9a0f…`، ‏elf_sha256 ‏`25ce6017…`، ‏validated_firmware ‏`["12.02"]`، ‏console_validated false.
- هر ۶ ELF کمکی ELF64/DYN با entry غیرصفر (اجراهای واقعی)؛ ‏`eboot.bin` ‏۴۲٬۳۹۰٬۳۱۱ بایت با فرمت SCE (مَجیک ‏`4f153d1d`) — نه ELF.
- ابزار `tools/verify_engine.ts` کارگاه روی ELF واقعی اجرا شد: همه‌ی چک‌ها PASS
  (هش/هدر/۹ ‏NEEDED/‏۲۴۰ ایمپورت/۷ اکسپورت/۲۰ سکشن/۴ سگمنت/۴۶٬۶۱۱ رشته‌ی JS/۱۲ اندپوینت)؛
  انتها روی مسیر hardcoded ‏`/home/user/ref/PPSA01959.zip` توقف کرد چون ZIP اصلی داده نشده بود (7z داده شد).
  درخت استخراج‌شده مستقیم با مانیفست JSON مقایسه شد (بالا) — نتیجه همان است.

### به‌روزرسانی سوم: آغاز فاز Kraken (اسکلت صادقانه + یافته‌های اثبات‌شده‌ی فرمت)

فاز ۱ دیکامپرسر Kraken شروع شد. اوراکل متن‌باز ooz (clean-room، GPL-3.0 — فقط به‌صورت black-box برای مقایسه‌ی خروجی استفاده شد، سورسش خوانده/کپی نشد) بیلد شد و هر ۱۲ استریم تستی آن با خروجی‌های مرجع دیکود شدند. یافته‌های **اثبات‌شده**:

- فایل‌های تستی با u32 اندازه‌ی خام (LE) شروع می‌شوند (۱۲/۱۲ دقیق)؛ بدنه‌ی استریم دنباله‌ای از بلوک‌های مستقل است (قرارداد SDK ما: بدون پیشوند، اندازه از کالر).
- هر بلوک کامل با هدر ۸بایتی (`8c 06 …`) آغاز می‌شود و بلافاصله **seed لیترالی ۸بایتی** می‌آید که دقیقاً ۸ بایت اول خروجی است؛ بعد از seed همه‌ی مقادیر لیترال entropy-coded هستند (جستجوی exhaustive پنج‌بایتی: هیچ run خام دیگری در ۱۲۰–۲۰۰KB اول هیچ استریمی نیست).
- **کشف مهم درباره‌ی ELF مرجع:** رشته‌های خطای دیکامپرسر Kraken در `.rodata` آن orphan هستند — چهار مکانیزم ارجاع (lea‏ rip-relative، پوینترهای ریلوکیشن، immediate مطلق، base+disp) روی کل بازه‌ی ‎`0x752000–0x757000`‎ صفر بودند، درحالی‌که رشته‌های `/api/` و بلاب GUI در همان سکشن عادی ارجاع می‌شوند. یعنی دیکامپرسر مرجع در ELF پیلود نیست (link-time GC شده یا در `eboot.bin` است) و دیس‌اسمبل آن به‌عنوان ground truth در دسترس نیست؛ فقط واژگان فرمتش (half/array/seed/excess/sparse) تأیید شد.
- خروجی این دور: ‏`eng_kraken_decompress` در `src/engine/kraken.c` با **شکست صادقانه** (بدون موفقیت جعلی)، سیم‌کشی در `engine.h`/`Makefile`، تست‌های unit برای ورودی‌های نامعتبر، و سند کامل یافته‌ها در `docs/KRAKEN_FORMAT_NOTES.md`. پین‌کردن بیت‌به‌بیت فرمت بلوک (هدر، ترتیب آرایه‌ها، Huffman split، range coder) قدم بعدی است؛ مسیرهای مجاز و آزمایش‌های لازم در همان سند فهرست شده‌اند.

### به‌روزرسانی چهارم: کشف معماری ‎`oodle_rt`‎ در مرجع + پروب‌های black-box هدر

ادامه‌ی فاز Kraken با دو نتیجه‌ی تعیین‌کننده:

- **مسیر واقعی Kraken در مرجع ‏`oodle_rt`‎ است (نه دیکودر native):** فرضیه‌ی «دیکودر GC شده» باطل شد. پیلود کد رسمی Oodle را با امولاتور روی بلاک‌های lift‌شده اجرا می‌کند: جدول dispatch در ‎`0x527ae0`‎ با **۹۴۲ ورودی** ‏({{key ‏RVA اصلی، handler}}) که handlerها با ریلوکیشن پر می‌شوند؛ dispatcher در ‎`0x4a6c80`‎ با جستجوی دودویی، توکن‌های import در بازه‌ی ‎`0xFFFF0000`‎ و سنتینل بازگشت ‎`0x102b20`‎؛ init در ‎`0x4a6ea0`‎ (آرنای ۸MiB). کل نگاشت RVA→handler به‌صورت استاتیک بازیابی و در ‎`docs/oodle_rt_liftmap.txt`‎ ثبت شد. نقطه‌ی ورود payload به ‎`oodle_rt`‎ هنوز پیدا نشده (احتمالاً از طریق callback در ‎`0xc48d70`‎).
- **کلاستر ‎`0x26fb00`‎ inflate از نوع DEFLATE/zlib است، نه Kraken:** جدول طول ثابت ‏8/9/7/8 و فاصله‌های ۵بیتی، حلقه‌ی توکن با الفبای ۲۸۶تایی، جدول‌های base/extra در ‎`0x9c46d0/0x9c4710/0x9c4730/0x55a1e0`‎ (دقیقاً مقادیر DEFLATE)، bit-reader از نوع LSB-first و چک ماجیک gzip ‏(`1f 8b`) در ‎`0x2700b4`‎. این همان inflate مربوط به gzip/zip پکیج‌هاست.
- **‏eboot.bin** یک SELF رمزگشایی‌شده با کد plaintext است ولی هیچ رشته‌ی خطای دیکودر Oodle ندارد (فقط رشته‌های GUI)؛ کار Kraken فقط در پیلود و از مسیر ‎`oodle_rt`‎ انجام می‌شود.
- **پروب‌های black-box روی اوراکل:** الگوی ‎`8c 06`‎ فقط در ابتدای استریم (بلاک اول) رخ می‌دهد و مرز بلاک‌های بعدی هیچ لنگر بایتی (seed/header) ندارد — پنجره‌ی LZ بین بلاک‌ها پیوسته است. جهش در بایت‌های ۰ تا ۳ هدر خطای سخت می‌دهد؛ بیت ۳ از بایت ۵ هدر یک فلگ mode سراسری است (جهش آن دیکود را موفق ولی از بایت ۸ خروجی متفاوت می‌کند). ‏ooz روی ورودی ناقص هیچ خروجی جزئی نمی‌نویسد، پس پروب truncation ممکن نیست و فقط مقایسه‌ی خروجی کامل در جهش‌های موفق جواب می‌دهد.

جزئیات کامل، آدرس‌ها و گام‌های بعدی در ‎`docs/KRAKEN_FORMAT_NOTES.md`‎ (بخش به‌روزرسانی ‎`oodle_rt`‎) ثبت شد؛ پیاده‌سازی دیکودر هنوز در مرحله‌ی scaffold صادقانه است و پین‌کردن بیت‌به‌بیت فرمت (با نقشه‌ی جهش بیت‌به‌بیت هدر و ناحیه‌ی جدول Huffman) ادامه دارد.
## ۲۰. دور ۲۰۲۶-۱۲-۳۱ — دریافت مستقیم مرجع، کشف ماژول‌های جاسازی‌شده، و فاز ۲ Kraken

**منشأ:** در این دور، هر دو فایل مرجع مستقیماً از GitHub Releases دانلود و **اول‌شخص** تحلیل شدند
(برخلاف §۲ که دریافت ناموفق بود و §۱۹ که به آپلود کاربر وابسته بود):

- `onix-hub.elf` — ‏۱۲٬۷۵۸٬۷۴۴ بایت — sha256 `a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768` ✓ (برابر متادیتای ریلیز)
- `PPSA01959.zip` — ‏۲۸٬۰۵۱٬۰۶۶ بایت — sha256 `5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0` ✓
- CRC همه‌ی ۷۷ ورودی ZIP سالم؛ بدون مسیر traversal؛ ‏ELF داخل ZIP با ELF ریلیز **بیت‌به‌بیت یکسان**.
- helperهای ZIP همگی ELF64/FreeBSD هستند؛ ‏`updater.elf/lapy.elf/pkg-installer.elf/browser-capture.elf/relauncher.elf`
  **unstripped** با نمادهای ps5-payload-sdk؛ ‏`lapy-manifest.json` و `sce_sys/param.json` مطابق §۱۹.

### ۲۰.۱ کشف اصلی: دو ماژول اجرایی SCE جاسازی‌شده در موتور مرجع

تحلیل ارجاعات `.rodata` (همه‌ی targetهای rip-relative دیس‌اسمبلی + همه‌ی addendهای relocation)
نشان داد نواحی بزرگی از `.rodata` هیچ ارجاعی از کد بیرونی ندارند. نگاشت دقیق این نواحی،
دو blob پشت‌سرهم را آشکار کرد که هر یک با مَجیک SCE ‏`0x1D3D154F` شروع می‌شوند و هر یک
با مانیفست `[u64 طول][۶۴ کاراکتر sha256 هگز][پد صفر]` تمام می‌شوند:

| ماژول | آفست فایل | حجم | sha256 (تأییدشده با مانیفست) | هویت |
|---|---|---|---|---|
| mod-a | `0x621700` | ۶۳۳٬۰۹۴ | `b44a986f2fa9903e74a34cbbd4681e899cd99196613652cd073ed11f2ca947c2` | رانتایم **AMPR** (کارگر APR کرنل PS5) |
| mod-b | `0x6bc060` | ۷۷۵٬۳۱۲ | `8320eb65c16565f42031b9d88b15a447039f0fd7e5694faf5f1cb84cafdba218` | **«ampr-emu-ng 0.4.0»** — کدک Kraken + AMPR-ng |

فرمت SELF این ماژول‌ها decode شد (جدول سگمنت ۰x۴۰-بایتی در +0x40 مرجع است، نه
p_offsetهای ELF داخلی؛ ELF داخلی در +0x1A0 با `ET_SCE_RELEXEC=0xFE18`). ابزار
`tools/extract_embedded.py` کل فرایند (استخراج + تأیید hash + بازسازی image بارگذاری) را
تکرارپذیر می‌کند.

**معمای «رشته‌های orphan دیکامپرسر» حل شد:** رشته‌های `kraken: …` در `.rodata`‌ی موتور،
دیتاسگمنتِ mod-b هستند. کدِ استفاده‌کننده از آن‌ها داخل خود ماژول است (به همین دلیل هیچ
کدی در ELF بیرونی به آن‌ها ارجاع نمی‌دهد) و پیام‌ها بدون NUL پشت‌سرهم‌اند چون ماژول هر
پیام را با جفت `(اشاره‌گر، طول)` صریح ارجاع می‌دهد. موتور مرجع ماژول را درجا اجرا می‌کند
(رشته‌ی لاگ `NAPS span %u … Kraken decode failed (%s)` متن خطای ماژول را از طریق `%s`
عبور می‌دهد) و مسیرهای `/app0/kraken.image` و `/app0/ampr_*.index` و `/app0/ampr_commands.bin`
در رشته‌های ماژول دیده می‌شوند.

### ۲۰.۲ معنای معماری AMPR (از تحلیل mod-a)

mod-a به زیرسیستم **APR کرنل PS5** لینک شده است: `sceKernelAprResolveFilepathsToIds*`،
`sceKernelAprSubmitCommandBufferAndGetId`، ‏`sceKernelWriteRemapCommand`،
`sceKernelWriteRemapIntoPrtCommand`، ‏`sceKernelBatchMap`، ‏`sceKernelMapDirectMemory`،
AIO (`sceKernelAioSubmitReadCommandsMultiple`) و equeue. یعنی قابلیت «پک‌های LZ4/ZSTD»
مرجع در واقع سرو فایل‌ها از طریق **page-remapping کرنل** است (ایندکس‌ها + فرمان‌نامه‌ی
`AMPRCMD1` + volumeهای `AMPRZDT1` با IEEE CRC-32 شتاب‌یافته با CLMUL)، نه حلقه‌ی رمزگشایی userspace.
کانتینرهای ONIXLZP1/ONIXZSP1 ما معادل عملکردی‌اند، نه معادل فرمتی (§۱۴ با مکانیزم شناسایی‌شده
به‌روز شد). سروِ داخل‌بازی فقط روی کنسول قابل‌آزمایش است.

### ۲۰.۳ فاز ۲ Kraken — تصویر دو-کدک و لایه‌های framing پیاده‌شده

کشف شد که مرجع **دو کدک Kraken** دارد: ‏Oodle رسمی (کدک PKG/PFS ریتیل؛ اوراکل corpusیِ ooz)
و «Onix Kraken» اختصاصی خود مرجع (`PKGB_SDK_META=kraken`) که پیاده‌سازی‌اش همان mod-b است.
framing کدک Onix با دیس‌اسمبلی image بازسازی‌شده‌ی mod-b **pin شد** و در `src/engine/kraken.c`
پیاده و تست شد (پیام‌های خطا عیناً از مرجع):

- طبقه‌بند بلوک (ref `0x75d00`): ‏`dst_len∈[1,0x40000]`؛ ‏`chunk_span∈[half_span,0x80000]`؛
  سپان صفر فقط برای نیمه‌ی all-zero (sparse؛ مرجع dst را memset صفر می‌کند)؛ نیمه‌ها
  `min(dst_len,0x20000)`؛ «kraken: unexpected odd half».
- هدر نیمه‌بلوک (ref `0x75ed0`): ‏seed هشت‌بایتی خام (۸ بایت اول خروجی)؛ ‏H0≤0xBF؛
  ‏excess=H0&0x3F یا `+(b1<<5)`؛ گاردهای «truncated seed»/«chunk too short»/«excess overruns
  the chunk». (مشاهده‌ی «8c 06 … + seed» در corpus مربوط به کدک رسمی است که هدر بلوک را
  لایه‌ی PFSC قبل از این دیکامپر می‌خواند.)
- هدر آرایه (ref `0x77d30`): نوع در bits 4-6؛ نوع ۰ خام (فرم ۲/۳ بایتی) و نوع ۲ entropy
  (جفت ۱۸بیتی + جدول Huffman) با خطاهای «bad array size»/«unsupported array type»/
  «array larger than a valid half allows»/«bad Huffman array size».
- هدر volume زستد (ref `0x7b350`): مَجیک **«AMPRZDT1»** (اصلاح دور بعد: «D» نه «S»)، نسخه ۱، هدر ۰x۴۰ با IEEE CRC-32 (CLMUL).

نقشه‌ی کامل توابع دیکامپرسر (طبقه‌بند، دیکامپر نیمه، خواننده‌ی آرایه، سازنده‌ی Huffman،
منطق split، استریمهای طول/آفست) در `docs/EMBEDDED_MODULES.md` §۵ ثبت شد. لایه‌ی entropy
(جدول Huffman + بیت‌خوان «fuzzy») نقشه‌شده ولی هنوز بازتولید نشده و اعتبارسنجی‌ها
در همان نقطه صادقانه می‌ایستند.

### ۲۰.۴ نتایج این دور

| مورد | نتیجه |
|---|---|
| دریافت و تأیید hash مرجع | ✅ اول‌شخص (ELF + ZIP + ۷۷ ورودی + برابری ELF داخل ZIP با ریلیز) |
| کشف/تأیید ماژول‌های جاسازی‌شده | ✅ دو ماژول SCE با مانیفست sha256؛ ابزار `tools/extract_embedded.py` |
| مستندات جدید | ✅ ‏`docs/EMBEDDED_MODULES.md` (کامل) + به‌روزرسانی `docs/KRAKEN_FORMAT_NOTES.md` |
| پیاده‌سازی فاز ۲ Kraken | ✅ سه اعتبارسنج framing با خطاهای عین مرجع در `src/engine/kraken.c` |
| تست واحد | ✅ ‏**UNIT PASS=67 FAIL=0** (از ۴۱؛ ‏+۲۶ چک framing) |
| تست دود | ✅ ‏**SMOKE PASS=215 FAIL=0** |
| بیلد host | ✅ |
| بیلد PS5 (Zig fallback مثل قبل) | ✅ ‏`onix-hub.elf` ‏۹٬۲۲۰٬۶۷۲ B، ‏OSABI=FreeBSD، ‏sha256 `708b44b5f6e050dab45a617e73284a0315c2c8a484dcdad3e3e2d9f6efd9b15a` |
| دیکامپرسر کامل Kraken (هر دو کدک) | ⏳ باز — لایه‌ی entropy، هدف دقیق‌شده در EMBEDDED_MODULES §۵ |
| تست روی سخت‌افزار PS5 | ⏳ همچنان انجام نشده |

### ۲۰.۵ لینک‌های این دور (کامیت، گردش‌کار، هم‌زمانی)

- **PR #16 (این دور):** https://github.com/sarbazips-del/UpdatePkg/pull/16 — ‏۹ کامیت، ‏۹ فایل، ‎+973/−50.
- **کامیت مرج روی `main`:** [`7001286`](https://github.com/sarbazips-del/UpdatePkg/commit/7001286275d1a62cbda515ad48b5bc1b05059a5b)
- **گردش‌کارهای موفق:**
  - شاخه (کامیت `2a16f41`): [اجرا 52902413756](https://github.com/sarbazips-del/UpdatePkg/actions/runs/52902413756) — job ‏`build` ✅ success
  - `main` (کامیت مرج `7001286`): [اجرا 52903108975](https://github.com/sarbazips-del/UpdatePkg/actions/runs/52903108975) — ✅ success (run #82)
- **ریلیز:** در این دور تگ/ریلیز منتشر **نشد** — کانکتور GitHub این محیط ابزار ساخت تگ ندارد و گردش‌کار ریلیز فقط با تگ `v*` اجرا می‌شود (بخش ۶ فایل `build.yml`). برای انتشار، تگ `v18-rebuilt.3` روی کامیت `7001286` کافی است؛ گردش‌کار همان‌جا build را تکرار و در صورت موفقیت، ELF ‏+ ‏`SHA256SUMS` را منتشر می‌کند. آخرین ریلیز موجود همچنان [`v18-rebuilt.2`](https://github.com/sarbazips-del/UpdatePkg/releases/tag/v18-rebuilt.2) است.
- **هم‌زمانی با نشست موازی:** ‏[PR #15](https://github.com/sarbazips-del/UpdatePkg/pull/15) (شاخه‌ی `arena/cf4ade29-updatepkg`، ۱۰ کامیت، ۱۸ فایل) از یک نشست موازی هم‌چنان **باز** است: یافته‌های مکمل (نقشه‌ی lift کد رسمی Oodle: جدول دیسپچ ۹۴۲ بلوکی در `0x527ae0` و دیسپچر `0x4a6c80` در docs/oodle_rt_liftmap.txt؛ رد خوشه‌ی `0x26fb00` به‌عنوان inflate ‏DEFLATE/zlib؛ ‏`eboot.bin` به‌عنوان SELF رمزگشایی‌شده با کد plaintext). پس از merge این دور، آن شاخه نیاز به rebase/حل تداخل دارد (وضعیت `dirty`) و ادغام آن به دور بعدی سپرده شد.

## ۲۱. دور موازی دوم (همان روز) — خانواده‌ی کامل فرمت AMPR + حل معمای excess

این دور طبق تقسیم کارِ دو نشست موازی انجام شد (نشست Z یعنی همین گزارش؛ نشست Arena
روی لایه‌ی entropy کدک Onix Kraken در mod-b کار می‌کند — بدون هم‌پوشانی). همه‌ی
یافته‌ها اول‌شخص و با دیس‌اسمبلی **هم‌زمانِ writer و reader** در سه باینری
(موتور بیرونی + mod-a + mod-b) تأیید شده‌اند. سند کامل: `docs/AMPR_FORMATS.md`؛
پیاده‌سازی: `src/engine/ampr.c` (اعتبارسنج‌ها + هش مسیر) با ۴۰ تست واحد جدید.

### ۲۱.۱ پنج فرمت پین‌شده (با cross-check نویسنده/خواننده)

- **AMPRIDX3** (ایندکس مسیر، `ampr_emu.index`): هدر ۰x۳۰ (مَجیک، نسخه ۳،
  recordSize=0x18، entries، pathBytes، fileSize، hashEntSize=0x10، hashSlots)؛
  رکوردهای ۰x۱۸ (pathOff/pathLen/A/B)؛ حباب مسیرهای NUL-دار؛ پد تا تراز ۱۶؛
  و **دمِ هش** (hashSlots×۰x۱۰: ‏hash، idx+1، flags) *بعد از* fileSize.
  fileSize = align16(0x30+e·0x18+p)؛ کل فایل ≥ fileSize+hashSlots·0x10.
  سه پیاده‌سازی مستقل (نویسنده‌ی موتور بیرونی `0xfb860`، خواننده‌ی آن
  `0x118895`، نویسنده/خواننده‌ی mod-a ‏`0x9835`/`0x5da7`) همین کانتینر را
  تأیید می‌کنند.
- **دو گویش واقعی برای همان کانتینر**: موتور بیرونی hashSlots =
  next_pow2(2×entries) با **درج خطی** و شرط entries≤hashSlots؛ اما mod-a
  (تأیید در سطح بایتِ شاخه‌ی `jbe` در `0x5e25`) شرط **entries>hashSlots**
  دارد (جدول فشرده + زنجیره) و هش مسیرش علاوه بر tolower، «\» را هم به «/»
  تاش می‌دهد (`cmp $0x5c; cmove 0x2f` در `0x995e`). یعنی دو طرف با وجود
  کانتینر مشترک، فایل ایندکس همدیگر را قبول نمی‌کنند — نکته‌ای که بدون
  cross-check نویسنده/خواننده قابل کشف نبود.
- **هش مسیر** (هر دو گویش): ‏FNV-1a-64 با seed سفارشی `0x14650FB0739D0383`
  و prime استاندارد `0x100000001B3`، تاش tolower؛ شاخص اسلات `(h?h:1)&(slots-1)`.
- **AMPRCMD1** (حلقه‌ی فرمان ۴MiB): هدر ۰x۶۰ (نسخه ۱/hdrsize ۰x۶۰/total)؛
  رکوردهای ۰x۶۰ = مَجیک + ‏`0x600001` (نسخه|اندازه) + seq + مهر نانوثانیه.
- **AMPRPAK4** (هدر بسته): تمام فیلدهای پین‌شده ثابت‌های دقیق (نسخه ۴،
  hdrsize ۰x۸۰، ‏+0x14=0x01020304، ‏+0x3c=0x30، ‏+0x40=0xc، ‏+0x44=0x20، ‏+0x78=0).
- **AMPRDAT3** (هدر داده): نسخه ۳، hdrsize ۰x۴۰، codec∈[0,3] منطبق با رکورد
  ایندکس (stride ۰x۲۰، ‏codec@+0x18 — تأیید بایت‌دقیق)، هویت ۱۶بایتی XOR.
- **AMPRZDT1** (هدر volume زستد، mod-b ‏`0x7b350`): **اصلاح مَجیک — «D» نه «S»**
  (`movabs $0x3154445a52504d41`؛ رشته‌ی AMPRZST1 در هیچ‌کدام از سه باینری
  وجود ندارد). فیلدها: ‏A<B، ‏B∈[1,0x1000]، حجم volume∈[1,0xFFFEFFC0]،
  رزرو صفر، CRC در +0x3C.

### ۲۱.۲ CRC هدر ZDT1 — استخراج با بیانی صادقانه از حد اطمینان

زنجیره‌ی CLMUL (ثابت‌های zlib: ‏0x1DB710641 و…) بایت‌های `[0..0x30)∪[0x34..0x3C)`
را تاش می‌کند (۴ بایتِ +0x30 با `vpslldq $4` حذف می‌شوند که به‌هرحال صفرِ
پین‌شده‌اند) و سپس `xor 0x3c; cmp $0xffffffff`. معادل پیاده‌شده:
`stored == crc32_ieee(hdr[0..0x30) ++ hdr[0x34..0x3C))`. **صادقانه:** چون هنوز
هیچ volume واقعی AMPRZDT1 در مخزن نیست، این قرارداد «کاندیدِ مشتق‌شده» است،
نه تأییدشده با fixture؛ پیام خطای متمایز validator مستقیماً به §۵ سند اشاره
می‌کند تا یک فایل واقعی در آینده حکم نهایی را بدهد.

### ۲۱.۳ حل معمای excess در کدک Onix Kraken (mod-b)

دیس‌اسمبلی نواحی `0x760e6-0x763b0` و `0x77b90-0x77d30` نشان داد: استریم
excess در **انتهای سپان** زندگی می‌کند (نه بعد از seed)؛ آرایه‌ها به
`span_len−excess` محدودند؛ چهار خواننده‌ی آرایه؛ و پیش از موفقیت، آزمون
نهایی «excess streams do not meet» (رشته‌ی `0xa0460`) اجرا می‌شود. مسیر
استهلاک آرایه → «offset streams do not meet» (`0x766a5`). این مکمل §۲۰.۳ است
و فرض «vestigial» را برای کدک Onix رد می‌کند (برای کدک رسمی Oodle همان‌طور
که نشست Arena گزارش کرده، excess عملاً emit نمی‌شود — دو کدک، دو رفتار).

### ۲۱.۴ پیاده‌سازی و نتایج این دور

- `src/engine/ampr.c`: پنج اعتبارسنج + `eng_ampr_path_hash`؛ پیام‌های خطای
  خواننده‌ی موتور بیرونی **عیناً** بازتولید شده‌اند («ampr_emu.index: not a
  path index (bad magic)» و سه پیام دیگر)؛ بررسی رکورد/مسیر به‌عنوان بازسازی
  خودمان برچسب‌خورده است.
- `tests/unit_engines.c`: ‏۴۰ تست جدید (کل: **۱۰۷ PASS / ۰ FAIL**) شامل
  بردارهای هشِ مستقل، فایل ایندکس مصنوعی کامل (هدر+رکورد+مسیر+پد+دم هش)،
  و تستِ ردِ مَجیک «AMPRZST1» به‌عنوان نگهبانِ همان خطای خواندن قبلی.
- اصلاح مَجیک در `docs/EMBEDDED_MODULES.md`، `docs/HANDOFF_2026-12-31.md` و
  همین گزارش (§۲۰.۲/§۲۰.۳)؛ گزارش CRC32C باقی‌مانده در §۲۰ نیز اصلاح شد.

### ۲۱.۵ مرزهای صادقانه‌ی این دور

معنای فیلدهای A/B رکورد ایندکس، چیدمان payload فرمان AMPRCMD1، قرارداد CRC
(تا fixture)، مالکیت واقعی فایل ایندکس بین دو گویش در زمان اجرا، و جریان
page-remap کرنل — بازتولیدنشده/تأییدنشده باقی می‌مانند و در §۷ سند
AMPR_FORMATS فهرست شده‌اند.

## ۲۲. دور سوم (همان روز) — ابزارهای کمکیِ unstripped: نصاب مرجع پین شد و کد ما با آن هم‌تراز شد

شش ELF کمکی داخل بسته‌ی مرجع (updater/lapy/pkg-installer/browser-capture/relauncher/rar-extract)
**unstripped** با نماد کامل‌اند — تنها اجزای مرجع با نام واقعی توابع. تحلیل first-person
(readelf/nm/objdump/strings روی خود فایل‌ها) سند کامل: `docs/HELPER_ELFS.md`. خلاصه:

- **runtime مشترک**: هر شش ابزار یک rtld ایستا (با مسیر جست‌وجوی ماژول‌ها)، جعبه‌ابزار
  kernel-RW (‏kernel_get_ucred_*، kernel_dynlib_dlsym بین-فرایندی) و پروتکل خطی stdin/stdout
  با خود دارند — به همین دلیل بدون DT_NEEDED به کتابخانه‌های سیستمی می‌رسند.
- **pkg-installer.elf کامل پین شد**: پروتکل «PKI1»؛ اعتبارسنجی مسیر (پسوند ‎.pkg/.fpkg، رد
  «//» و «/../»، طول < 0x400، مَجیک \x7fCNT)؛ بارگذاری runtime یعنی
  `/system/common/lib/libSceAppInstUtil.sprx` و سه dlsym به نام‌های
  Initialize/InstallByPackage/GetInstallStatus؛ ترتیب فراخوانی؛ arg سوم InstallByPackage =
  بافر playgo به اندازه‌ی 0x2700 (نه NULL)؛ uri = مسیر خام با نگاشت «/data/» به «/user…»؛
  ساختار وضعیت 0x358 با تگ «playable»/«completed»/«error» و شمارنده‌ها در +0x20/+0x30.
- **شش اصلاح واقعی در `src/platform_ps5.c`** (جدول §۳.۴ سند): Initialize که هرگز صدا نمی‌زدیم؛
  arg3=NULL → بافر playgo؛ ‏file:// → مسیر خام + نگاشت /user؛ ‏content_id از هدر؛ اعتبارسنجی
  کامل مسیر با پیام‌های عین مرجع؛ حلقه‌ی نظرسنجی وضعیت تا وضعیت پایانی (انحراف صادقانه:
  سقف ۱ ساعت به‌جای حلقه‌ی بی‌سقف مرجع؛ فیلد پین‌نشده‌ی +0x3C نادیده). PKGهای دیباگ خودمان
  (چیدمان FIH/CNT) مَجیک ریتیل ندارند و صادقانه رد می‌شوند — همان کاری که ابزار مرجع می‌کرد.
- **relauncher.elf**: بازراه‌اندازی عنوان با sceLncUtilGetAppId → GetForegroundUser →
  sceLncUtilLaunchApp.
- **updater.elf — کشف مدل اجرا**: مرجع از ایمیج shadow-mount شده اجرا می‌شود و «به‌روزرسانی»
  یعنی تعویض ایمیج از طریق API وبِ ShadowMount+ ‏(shadow_ask/shadow_post، ‏POST /api/v1/%s،
  درخواست apply.txt، roll_back، relaunch_if، updater.log). سرویس update ما معادل عملکردی
  پیاده‌سازی است، نه بازتولید همین جریان (مستند شد).
- **browser-capture.elf**: اسکرین‌شات مرورگر با پروب حافظه‌ای هدف رندر (probe_scan_region و…).
- **lapy.elf**: «lapy-owned-root-daemon» (مَجیک LAPYOWN) — اعتبارسنج/تعمیرکننده‌ی چیدمان
  مالکیت root و credentials در سطح کرنل؛ پشت lapy-manifest.json. فقط سطح نام‌ها/لاگ‌ها پین
  شد؛ بازتولید نشد (پروژه‌ی مستقل).

نتایج این دور: **UNIT PASS=116 FAIL=0** (‎+۹ چک مسیر نصب)، ‏**SMOKE PASS=215 FAIL=0**، بیلد
PS5 با platform_ps5.o اصلاح‌شده (‏onix-hub.elf ‏۹٬۲۳۶٬۰۷۲ B، ‏sha256 `822a36eb…`)، و سند جدید
`docs/HELPER_ELFS.md`. محدودیت صادقانه: توالی نصب حالا عین مرجع است ولی همچنان روی کنسول
واقعی اجرا نشده (دستگاه در دست نیست)؛ الگوریتم‌های lapy و الگوی پروب browser-capture پین نشده‌اند.

> (بخش‌های زیر از گزارش برنچ `arena/cf4ade29-updatepkg` در merge-prep ادغام شد؛
> شماره‌ی «دور Arena» برای جلوگیری از تداخل با §۲۱ به §۲۲ تغییر کرد.)

### ۲۰.۶ یکپارچه‌سازی در PR ‏#15 (شاخه‌ی `arena/cf4ade29-updatepkg`)

داده‌های این دور (PR ‏#16) به‌صورت دستی و افزایشی در شاخه‌ی PR ‏#15 ادغام شد (دو تاریخچه merge-base مشترک ندارند؛ main بازنویسی شده است): ‏`docs/EMBEDDED_MODULES.md` و `tools/extract_embedded.py` عیناً آورده شدند، سه اعتبارسنج framing کدک Onix (`eng_kraken_onix_classify/blockhdr/arrayhdr`) با پیام‌های خطای دقیق مرجع به انتهای `src/engine/kraken.c` پورت شدند (+۲۲ چک unit؛ مجموع ۷۶)، و بخش ۲۰ به این گزارش ضمیمه شد. دیکودر/انکودر رسمی Oodle در آن شاخه (Updates ‏۳–۱۱ یادداشت Kraken) بدون تغییر باقی ماند. مستخرج در همین محیط دوباره اجرا و هر دو مانیفست SHA-256 تأیید شد (هش ELF مرجع `a7d72676…` دقیقاً همان هش مستند این دور است). جزئیات و سؤال بازِ سازگاری سیم‌بندی دو کدک در Update ‏۱۲ فایل `docs/KRAKEN_FORMAT_NOTES.md` ثبت شده است.

## ۲۲. دور Arena (PR #15) (PR ‏#15) — دیکودر رسمی کامل + تطبیق متقابل mod-b + handoff

این شاخه کار نشست Arena را حمل می‌کند: دیکودر کامل Kraken رسمی (۱۲/۱۲ کرپوس ooz بایت‌به‌بایت؛ نشست Z مستقل با کرپوس تازه‌ی Silesia را بازتولید کرد)، انکودر `fmt=kraken` + CLI با پسوند `.kraken`، کمپین fuzz (‏۴۸۰۰ کیس ASan تمیز) و ادغام یافته‌های PR ‏#16 (ماژول‌های جاسازی‌شده). دور تطبیق متقابل روی ایمیج mod-b سه اصلاح روی اعتبارسنج‌های framing داد (پارامتر `flags` در classifier، پیام دقیق type0، فرم فشرده‌ی ۳بایتی نوع۲ + unpack دقیق ۱۸بیتی؛ ‏UNIT ‏۷۶←۸۳) و با اجرای واقعی اعتبارسنج‌ها روی spanهای رسمی ثابت کرد دو کدک **گویش‌های مرتبط ولی غیرقابل‌تعویض**‌اند (هدر ‎type2‎ مشترک، بقیه متفاوت). handoff نشست Z (‏`docs/HANDOFF_2026-12-31.md`) این دور جذب شد: ‏CRC ‏حجم AMPRZST1 ‏IEEE است نه CRC32C (اصلاحیه‌ی §۶ گزارش ماژول‌ها)، اطمینان checksum به ۹۷٪ رسید (جدول‌های IEEE در mod-b در همین محیط راستی‌آزمایی شدند)، و جای excess در mod-b «انتهایی» پین شد (نه بعد از هدر). جزئیات: Update ‏۱۲–۱۴ در `docs/KRAKEN_FORMAT_NOTES.md`.
