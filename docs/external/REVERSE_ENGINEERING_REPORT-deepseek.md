# REVERSE_ENGINEERING_REPORT.md

مهندسی معکوس Onix Hub v18 و ممیزی بازسازی آن در `sarbazips-del/UpdatePkg`
تاریخ اجرا: ۲۰۲۶-۱۲-۳۰ · محیط: sandbox لینوکس، Node 20، Python 3، binutils (readelf/objdump/nm/strings)، بدون PS5 و بدون Ghidra/IDA/radare2

> **وضعیت نهایی: مأموریت تکمیل نشد.** تحلیل مرجع، ممیزی مخزن مقصد، build میزبان و اجرای تست‌ها انجام شد؛ اما
> «بازسازی کد در مخزن مقصد»، «ساخت هدف PS5» و «commit/Release» انجام نشد. دلایل و شواهد در بخش‌های ۱۴ و ۱۵ آمده است.
> هیچ قابلیت تأییدنشده‌ای در این گزارش «تکمیل‌شده» علامت نخورده است.

---

## ۱) خلاصه‌ی پروژه

مأموریت، مهندسی معکوس Onix Hub v18 (پیلود/برنامه‌ی PS5 با موتور ساخت و پردازش PKG و image) و بازسازی قابلیت‌های آن
در مخزن `sarbazips-del/UpdatePkg` بود. کار انجام‌شده:

1. دریافت هر دو فایل Release و **تأیید دقیق SHA-256** (هر دو مطابق مقدار اعلام‌شده).
2. تحلیل واقعی ساختار ELF (هدر، بخش‌ها، سگمنت‌ها، dynamic، symtab، Build ID) و استخراج ۴۶٬۹۴۴ رشته.
3. تحلیل کامل ZIP (۷۷ ورودی)، تشخیص نوع واقعی فایل‌ها از امضای باینری و ممیزی Zip-Slip.
4. کلون مخزن مقصد، بررسی کد C، **build میزبان موفق** و **اجرای واقعی ۱۱۲ تست دود (PASS=112، FAIL=0)**.
5. ممیزی خودکار سطح API مخزن مقصد (۷۹ مسیر: ۵۳ handler واقعی، ۲۰ پاسخ ۵۰۱، ۶ پاسخ ثابت/بازسازی‌نشده).
6. ساخت یک کارگاه تحلیل زنده‌ی مرورگری (پارسر ELF/ZIP + SHA-256 + استخراج رشته/Endpoint) و تست آن روی همان
   باینری‌های مرجع: ۲۱ بررسی موتور + ۸ بررسی بازگشایی ZIP + رندر ۷ نما، همگی PASS.

آنچه انجام **نشد**: بازنویسی/تکمیل کد C مخزن مقصد، ساخت موفق `onix-hub.elf` با `prospero-clang`، تست روی PS5،
commit به GitHub (بدون credential) و انتشار Release.

---

## ۲) مشخصات فایل‌های مرجع

| فایل | حجم (بایت) | SHA-256 محاسبه‌شده | نتیجه |
|---|---|---|---|
| `onix-hub.elf` | ۱۲٬۷۵۸٬۷۴۴ | `a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768` | ✅ مطابق انتظار |
| `PPSA01959.zip` | ۲۸٬۰۵۱٬۰۶۶ | `5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0` | ✅ مطابق انتظار |

هش `PPSA01959/onix-hub.elf` استخراج‌شده از ZIP نیز همان `a7d72676…77768` است؛ یعنی موتور داخل بسته‌ی برنامه با
فایل Release یکسان است.

---

## ۳) نتایج تحلیل ELF

| ویژگی | مقدار |
|---|---|
| Class / Data | `ELF64` / little-endian |
| OS/ABI | `UNIX - FreeBSD` (byte 7 = 9) |
| Type | `DYN (Position-Independent Executable)` |
| Machine | `x86-64` |
| Entry point | `0x0` |
| Program headers | ۴ (سه LOAD + یک DYNAMIC) |
| Section headers | ۲۱ |
| Build ID | `702b67b4f2f1ca696100c90243fb2c8d` |
| Imports (UND) | ۲۴۰ |
| Exports | ۷ |
| DT_NEEDED | ۹ کتابخانه‌ی SCE |
| رشته‌ها | ۴۶٬۹۴۴ (GNU `strings -n 6`) / ۴۶٬۶۱۱ (اسکن کل فایل با موتور JS) |

**بخش‌های شاخص:** `.text 0x4da67d` · `.rodata 0x6d07c0` · `.bss 0x4ca49c` · `.rela.dyn 0x1fbf0` · `.data.rel.ro 0xe1a8`
· `.dynamic` ۳۱ ورودی · `.note.gnu.build-id`.

**وابستگی‌ها (DT_NEEDED):** `libSceIpmi`, `libSceAppInstUtil`, `libSceSystemService`, `libSceUserService`,
`libSceVideoOut`, `libScePad`, `libkernel_web`, `libSceLibcInternal`, `libSceNet`.

**اثر انگشت کامپایلر:** رشته‌های `%SCE_PROSPERO_SDK_DIR%\host_tools\bin\prospero-llvm-readelf.exe` و
`libclang_rt.profile-x86_64` → ابزار `prospero-clang` از SDK رسمی PS5 (نه clang عمومی).

**نشانه‌های قابلیت (شمارش برخورد کلیدواژه در رشته‌ها):**

| قابلیت | برخورد | قابلیت | برخورد |
|---|---|---|---|
| FFPFS / PFS | ۴۰۰ | Unpack | ۶۴ |
| Oodle / Kraken | ۳۳۵ | ZSTD | ۶۱ |
| RAR / 7z / unRAR | ۳۰۵ | exFAT | ۵۹ |
| SHA-256 / SHA-3 | ۲۹۰ | Theme | ۴۶ |
| Patch | ۲۵۶ | Pairing | ۳۹ |
| PlayGo | ۲۴۱ | FFPKG / UFS2 | ۳۸ |
| SHA verify | ۲۲۸ | Update PKG | ۲۸ |
| Build / PKG | ۱۳۳ | AES-XTS | ۲۱ |
| FFPFSC / PFSC | ۱۲۶ | Resume/Pause | ۱۹ |
| LZ4 packs | ۱۰۴ | NTFS | ۱۴ |
| Game info | ۷۴ | Native UI / SCE pad | ۱۰ |
| Converter | ۷۳ | Install queue | ۹ |
| ZIP | ۷۳ | Auto-update | ۱ |
| | | Settings | ۱ |

**منابع رسمی به‌روزرسانی (کشف‌شده در رشته‌های ELF):**
`https://raw.githubusercontent.com/abasow/onix-hub/main/update.json` ·
`https://api.github.com/repos/abasow/onix-hub/releases/latest` ·
`https://github.com/abasow/onix-hub/releases/latest/download/onix-hub.elf`.
فایل `update.json` مخزن مرجع: `version=18`، `sha256=a7d72676…77768` (همان فایل Release)، `size=12.2` و یادداشت نسخه
به چهار زبان. یادداشت انگلیسی v18 می‌گوید گزینه‌ی «Oodle SDK» اضافه شده و خروجی «byte-for-byte identical» با SDK
رسمی Oodle است؛ یعنی تطابق بیت‌به‌بیت خروجی، به‌اعتراف خود مرجع، به Oodle SDK وابسته است.

**محدودیت تحلیل کد:** هیچ decompiler‌ای در محیط موجود نبود (Ghidra/IDA/radare2 نصب نیستند). بنابراین Function
Discovery، CFG، Call Graph، XRef و بازسازی Pseudocode انجام **نشد**؛ تحلیل در سطح هدر/سیمبل/رشته/ساختار ماند.

**بلاب وب‌GUI:** در باینری اصلی، کلید AES در آفست `0x559f10`، IV در `0x558e60` و ثابت XOR در `0x1d6155` واقعاً وجود
دارند. سه استراتژی اسکن برای یافتن بلوک رمز‌شده اجرا شد و هیچ بلوکی به HTML/JS رمزگشایی نشد:

```
.rodata، تراز ۱۶ بایتی: 446,587 آفست  → ۰ نتیجه
کل فایل، تراز ۴ بایتی:  ~۳.۲M آفست     → ۰ نتیجه
کل فایل، تراز ۸، هر دو ترتیب لایه‌ها   → ۰ کاندید معتبر (فقط برخورد تصادفی بایت اول)
```

**تأیید دیس‌اسمبلی آدرس‌های ادعاشده‌ی مخزن مقصد (objdump روی باینری اصلی):**

```asm
1c9650:  movzbl (%rdi),%r8d        ; تابع XOR زنجیره‌ای ادعاشده
1c9659:  xor    %dl,%r8b
1c965c:  xor    $0x5a,%r8b
1c9660:  mov    %r8b,(%rax)         ; dst[0] = src[0] ^ key ^ 0x5A
1d2153:  mov    $0xa3577267,%r8d    ; ثابت کلید لایه‌ی XOR
```

کلید AES در VA `0x555f10` و IV در VA `0x554e60` قرار دارند که **دقیقاً** با آدرس‌های مستندشده در
`tools/embed_gui.py` مخزن مقصد (`va 0x555f10`, `va 0x554e60`, تابع `0x1c9650`) مطابقت دارد. پس بخش رمزنگاری
مهندسی معکوس‌شده در مخزن مقصد واقعی است؛ مشکل فقط در یافتن خودِ بلاب است.

نتیجه: محل/طول بلاب و ترتیب دقیق لایه‌ها بازیابی نشد؛ ادعای «رمزگشایی بایت‌به‌بایت GUI بازسازی‌شده با باینری اصلی»
در این محیط **قابل تأیید نبود** (نه رد شد، نه تأیید). جستجوی مَجیک‌های HTML/JS/gzip/zstd/xz/lz4/bzip2/ZIP در هر دو
ترتیب لایه‌ها هم نتیجه‌ای نداد، پس فرض «بلاب فشرده» هم تأیید نشد.

---

## ۴) نتایج تحلیل ZIP

- ۷۷ ورودی: ۷۰ فایل + ۷ دایرکتوری؛ مجموع غیرفشرده ۷۰٬۴۳۵٬۲۲۹ بایت؛ فشرده ۲۸٬۰۵۱٬۰۶۶ بایت.
- `unzip -t`: بدون خطا. **Zip-Slip: هیچ مسیر مطلق یا `..` یافت نشد.**
- نوع فایل‌ها از امضا تشخیص داده شد (نه از پسوند):

| نوع واقعی | تعداد | نمونه |
|---|---|---|
| ELF64 (System V) | ۶ | `updater.elf`, `relauncher.elf`, `pkg-installer.elf`, `rar-extract.elf` (۵٬۹۹۱٬۷۵۲ B), `lapy.elf`, `browser-capture.elf` |
| ELF64 (FreeBSD) | ۱ | `onix-hub.elf` |
| کانتینر SCE | ۲ | `eboot.bin` (۴۲٬۳۹۰٬۳۱۱ B، مَجیک `0x1D3D154F`)، `sce_module/libc.prx` (مَجیک `0xEEF51454`) |
| فونت | ۳ | `NotoSansArabic-Regular.ttf`, `NotoSansJP-Regular.otf`, `NotoSansSC-Regular.otf` |
| PNG | ۳ | `sce_sys/icon0.png`, `pic0.png`, `pic1.png` |
| JSON/متن | ۲ | `sce_sys/param.json`, `lapy-manifest.json` |
| متادیتای مجوز | ۳۰+ | `notices/**` (SOURCES.md، LICENSEها) |

- `param.json`: `titleId=PPSA01959`، `contentId=UP9000-PPSA01959_00-ONIXHUB000000000`، `contentVersion=01.000.000`.
- `lapy-manifest.json`: `mode=elf-helper`، `max_requests=1`، `elf_sha256=25ce6017…6fcb`، `validated_firmware=[12.02]`،
  `console_validated=false`.
- فهرست وابستگی‌ها از `notices/`: libarchive، liblzma، zstd، OpenSSL، curl، unRAR، miniz/bzip2، stb_image، harfbuzz،
  SheenBidi، QuickJS، ps5-react، Anime4K، ArtCNN، Dear ImGui، Mesa/NanoVG/SDL2/Sokol، pl_ps5_opengl.
- **کانتینرهای SCE رمزگشایی نشدند** (نیازمند کلید SCE)؛ محتوای `eboot.bin` و `libc.prx` تحلیل نشد.

---

## ۵) فهرست قابلیت‌های نسخه‌ی v18 (از README رسمی + شواهد باینری)

1. Build به: `PKG` (Kraken)، `FFPKG` (UFS2)، `exFAT`، `FFPFS`، `FFPFSC` (سطح ۰–۹)، و packهای `LZ4`/`ZSTD`
   (`ampr_assets.index` / `ampr_zstd-%03u.pak`)، انتخاب زبان‌های PlayGo.
2. Unpack: تشخیص فرمت از محتوا و بازگرداندن runtime اصلی.
3. Converter: تبدیل مستقیم image به image.
4. Patch / Update: نوشتن patch داخل `ffpkg/ffpfs/ffpfsc/exfat/pkg` با تطبیق نام و افزودن فایل جدید، «Check first».
5. ساخت Update PKG: دلتا از PKG پایه + پوشه/آرشیو patch، نسخه‌گذاری خودکار/دستی و ادامه از update قبلی.
6. File manager: مرور `/data`، `/mnt`، USB/NTFS، ساخت/تغییر نام/حذف/کپی/zip/ویرایش متن.
7. Image manager: مرور و ویرایش داخل image بدون unpack.
8. کارت اطلاعات بازی: کاور، عنوان، Region ID، نسخه، SDK، تعداد فایل، حجم، زبان‌ها.
9. Install queue، Resume/Pause (داده در `/data/onixhub/cache`)، History.
10. Theme (روشن/تیره + رنگ accent)، Settings (زبان، صدا، Resume)، ۱۲ زبان.
11. Auto-update (اعلان نسخه‌ی جدید).
12. کد Pairing برای دسترسی مرورگر.
13. رابط Native با دسته + رابط وب (ps5-react / QuickJS).

---

## ۶) جدول مقایسه‌ی مرجع و UpdatePkg

جدول کامل (۲۸ ردیف با شواهد) در تب «مقایسه» کارگاه تحلیل آمده است. خلاصه‌ی اندازه‌گیری‌شده:

| وضعیت | تعداد | نمونه‌ها |
|---|---|---|
| دارای کد واقعی + تست میزبان | ۶ | نویسنده‌ی PKG، packهای LZ4/ZSTD، exFAT، File manager، Settings، Pairing، رمزنگاری |
| ناقص | ۷ | Build→PKG (بدون Kraken)، PlayGo، Unpack، Converter، Image manager، کارت بازی (بدون کاور)، RAR/ZIP (بدون 7z) |
| پاسخ ثابت (Mock) | ۱ | Auto-update |
| پیاده‌سازی‌نشده | ۱۰ | FFPKG، FFPFS، FFPFSC، Oodle/Kraken، Patch، Update PKG، Install queue، Resume/Pause، History، ELFهای کمکی و بسته‌ی PPSA01959 |
| تأییدنشده | ۴ | سطح API مرجع، وب‌GUI، رابط Native، build هدف PS5 |

**ممیزی API (از خود کد C):** ۷۹ مسیر `/api/*` → ۵۳ دارای handler، ۲۰ مسیر `HTTP 501`، ۶ مسیر پاسخ ثابت/بازسازی‌نشده.
فهرست ۵۰۱ها: `/api/cancel`, `/api/fs/install-pkg`, `/api/fs/installs`, `/api/fs/uninstall`, `/api/hold`, `/api/imgcache`,
`/api/imgcache/clear`, `/api/imgcache/drop`, `/api/install`, `/api/logclear`, `/api/patch`, `/api/patchcancel`,
`/api/resumecache`, `/api/resumecache/clear`, `/api/resumedrop`, `/api/unhold`, `/api/uninstall`, `/api/update/apply`,
`/api/update/feed`, `/api/update/local`.
پاسخ‌های ثابت: `/api/update` → `{"ok":true,"new":false}`؛ `/api/fs/dlstatus`، `/api/fmgetstatus`، `/api/patchstatus` →
`{"ok":true,"state":"idle","progress":0}`؛ `/api/autoload` → `{"ok":false,…"not reconstructed"}`؛ `/api/patchmap` →
`needs the original patch-chain engine (not reconstructed)`.

**شکاف‌های فرمت:** `ffpkg`, `ffpfs`, `ffpfsc`, `ufs2` در `src/**` → **۰ فایل**؛ اما در `webui/index.html` صدها ارجاع
(۳۱۴/۷۵۴/۴۴۱). یعنی دکمه‌ی UI وجود دارد و موتور C وجود ندارد. `kraken`/`oodle` فقط ۲ ارجاع متنی در C دارند و
`kraken=99` صریحاً رد می‌شود؛ 7z و history در C هیچ پیاده‌سازی‌ای ندارند.

---

## ۷) قابلیت‌های بازسازی‌شده در این نشست

هیچ کد C در مخزن مقصد تغییر نکرد. آنچه ساخته و **اجرا** شد:

1. `tools/re_analysis.py` — استخراج شواهد از فایل‌های مرجع (پارس مستقل ELF، manifest کامل ZIP، تشخیص نوع از امضا،
   شمارش کلیدواژه‌های قابلیت) → `src/data/analysis.json`.
2. `tools/api_audit.py` — ممیزی خودکار endpointهای مخزن مقصد (handler / 501 / ثابت / فقط UI) → `src/data/api_audit.json`.
3. موتور تحلیل مرورگری `src/lib/binary.ts` — پارسر ELF (هدر/بخش/سگمنت/dynamic/نمادها/Build ID)، پارسر ZIP
   (شامل ZIP64 و بازگشایی ورودی‌های deflate با `DecompressionStream`)، تشخیص نوع از امضا، استخراج رشته و Endpoint،
   SHA-256 مستقل (pure JS). **۲۱ + ۸ بررسی روی همان فایل‌های مرجع: همگی PASS.**
4. کارگاه تحلیل (۷ نما): نمای کلی/چک‌لیست، تحلیل ELF، تحلیل ZIP، جدول مقایسه، ممیزی API، تحلیل زنده، گزارش.

---

## ۸) فایل‌های اضافه، اصلاح یا حذف‌شده

**در مخزن مقصد: هیچ فایلی اضافه/اصلاح/حذف نشد** (بدون دسترسی نوشتن). فایل آماده‌ی commit: همین گزارش.
**در پروژه‌ی کارگاه تحلیل (این مخزن):**

```
اضافه:
  tools/re_analysis.py            استخراج شواهد ELF/ZIP از فایل‌های مرجع
  tools/api_audit.py              ممیزی API مخزن مقصد
  tools/verify_engine.ts          ۲۱ بررسی موتور تحلیل روی فایل‌های واقعی
  tools/verify_zip.ts             ۸ بررسی بازگشایی/تشخیص ZIP + بازتولید شمارش مرجع با همان موتور
  tools/ssr_check.tsx             رندر همه‌ی نماها (کشف خطای runtime)
  src/lib/binary.ts               پارسر ELF/ZIP + SHA-256 + رشته/Endpoint
  src/data/analysis.json          شواهد مرجع (تولیدشده، نه دست‌نویس)
  src/data/api_audit.json         ممیزی API (تولیدشده)
  src/data/capabilities.ts        جدول مقایسه‌ی ۲۸ ردیفی
  src/data/session.ts             چک‌لیست پذیرش + گزارش اجرا
  src/components/ui.tsx           اجزای رابط
  src/views/{Overview,ElfView,ZipView,CapabilitiesView,ApiAuditView,AnalyzerView,ReportView}.tsx
  REVERSE_ENGINEERING_REPORT.md   همین گزارش
  UpdatePkg-report.patch          پچ افزودن همین گزارش به مخزن مقصد
اصلاح: src/App.tsx, src/index.css, index.html
حذف: هیچ فایل سالمی حذف نشد.
```

---

## ۹) زبان‌های برنامه‌نویسی

- مخزن مرجع: C/C++ کامپایل‌شده با `prospero-clang` + کتابخانه‌های C/C++ (Oodle، libarchive، OpenSSL، curl، unRAR،
  QuickJS، ps5-react). شاهد: Build ID، رشته‌های SDK، notices.
- مخزن مقصد: C (gnu11) + Makefile + آرشیو SDK داخلی + webui تک‌فایلی.
- این نشست: Python (تحلیل/ممیزی)، TypeScript/React (کارگاه تحلیل)، Bash (اجرا و تست).
- **تغییر زبانی انجام نشد** و پیشنهاد هم نمی‌شود: C برای هدف PS5 و ABI آن مناسب است.

---

## ۱۰) تغییرات معماری

انجام نشد. پیشنهاد فنی برای ادامه (بر پایه‌ی شکاف‌های اندازه‌گیری‌شده):

1. لایه‌ی `image` با ABI واحد و پنج درایور: `pkg`, `exfat`, `ffpkg (UFS2)`, `ffpfs`, `ffpfsc` — تا `build/unpack/convert`
   برای همه‌ی فرمت‌ها یک مسیر کد داشته باشد.
2. لایه‌ی `job` واقعی (id، درصد، cancel، resume-checkpoint) تا `/api/status`, `/api/cancel`, `/api/hold`,
   `/api/resume*`, `/api/fs/installs` به عملیات واقعی وصل شوند و پاسخ ثابت حذف شود.
3. سیاست صریح برای کدک: یا ورود قانونی Oodle SDK، یا اعلام رسمی «Kraken پشتیبانی نمی‌شود» و حذف `kraken=99` از UI.
4. حذف رشته‌ها/دکمه‌های فرمت‌های پشتیبانی‌نشده از `webui` یا علامت‌گذاری آن‌ها به‌عنوان «به‌زودی» تا UI با موتور هم‌خوان شود.

---

## ۱۱) نتایج Build

```
python3 -m pip install pycryptodome==3.23.0   → OK (tools/embed_gui.py به آن نیاز دارد؛ در requirements-build.txt هست)
make host                                     → [+] built onix-hub-host  (3,343,744 bytes)   ✅
make ps5                                      → اجرا نشد: prospero-clang / SDK در این محیط در دسترس نبود        ❌
npm run build (کارگاه تحلیل)                  → dist/index.html  396.59 kB (gzip 110.63 kB)                     ✅
npx tsc --noEmit                              → بدون خطا                                                          ✅
```

`make host` ابتدا به‌دلیل نبود `Crypto` (pycryptodome) شکست خورد و پس از نصب آن موفق شد. هشدارهای کامپایل
(مثل `snprintf` با اندازه‌ی ۵۱۲ در `pkg.c:215`) ثبت شدند اما build را متوقف نکردند.

**موفقیت build میزبان به معنی موفقیت target PS5 نیست** و در این گزارش چنین تفسیری نشده است.

---

## ۱۲) نتایج تست‌ها

```
bash tools/smoke_test.sh      → PASS=112 FAIL=0   SMOKE TEST OK ✓
  پوشش: build PKG + پیام GP5، رد کردن kraken=99، convert (level/verify/traces)، unpack + verify،
  pack/unpack با sce_sys (round-trip)، batch ناهمگام، pairing (۶ تست)، settings، CLI و اعتبارسنجی پارامترها
```

| سطح تست | وضعیت |
|---|---|
| A. Static Analysis | جزئی: grep/ممیزی کد و اسکن رشته؛ ابزار SAST موجود نبود |
| B. Unit Tests (ماژول‌های C) | ❌ ساخته نشد |
| C. Integration Tests | ✅ تست‌های یکپارچه‌ی موجود پروژه اجرا شد (۱۱۲) |
| D. Regression Tests | ❌ ساخته نشد؛ فقط اطمینان از سبز ماندن مجموعه‌ی موجود |
| E. Differential Tests | جزئی: مقایسه‌ی ساختاری/سطح API و شمارش نشانه‌ها (نه بیت‌به‌بیت خروجی موتور) |
| F. Runtime Tests روی PS5 | ❌ ممکن نبود (بدون سخت‌افزار و SDK) |
| تست موتور تحلیل مرورگری | ✅ ۲۱ PASS / ۰ FAIL (`tools/verify_engine.ts`) |
| تست بازگشایی و تشخیص ZIP | ✅ ۸ PASS / ۰ FAIL (`tools/verify_zip.ts`) |
| رندر همه‌ی نماها | ✅ ۷ نما، SSR RENDER OK (`tools/ssr_check.tsx`) |

**اعتبارسنجی متقابل:** شمارش برخورد کلیدواژه‌های قابلیت با دو خط لوله‌ی مستقل (GNU `strings` در پایتون و اسکنر
جاوااسکریپت) برای هر ۳۸ کلیدواژه **دقیقاً یکسان** بود (۰ انحراف). این همان مبنای ستون «مرجع» در تحلیل زنده است.

**دو باگ واقعی که با همین تست‌ها پیدا و رفع شد:** (۱) خواندن اشتباه فیلدهای ۶۴ بیتی ELF (جابه‌جایی low/high در
little-endian) که باعث می‌شد بخش‌ها/سیمبل‌ها خوانده نشوند؛ (۲) تشخیص‌نشدن نوع فایل‌های deflate داخل ZIP که با
بازگشایی جریانی و امضاگیری دوباره رفع شد.

---

## ۱۳) مقایسه‌ی خروجی‌ها

- **مقایسه‌ی بیت‌به‌بیت خروجی موتور بازسازی‌شده با مرجع انجام نشد**: مرجع فقط روی PS5 و با Oodle و کلیدهای SCE اجرا
  می‌شود؛ در این محیط نه PS5 بود و نه SDK.
- **مقایسه‌ی ساختاری انجام شد**: ELF مرجع (`ELF64/FreeBSD/PIE/9 libs`) در برابر Makefile و ادعاهای مخزن مقصد
  (تطبیق ۹ NEEDED، تنظیم OS/ABI روی FreeBSD با پچ پایتونی، لینک با SDK داخلی).
- **مقایسه‌ی سطح API انجام شد** (بخش ۶): ۵۳ handler واقعی در برابر ۲۶ مسیر بدون عملیات.
- **مقایسه‌ی فایل‌های مرجع با خودشان**: `onix-hub.elf` نسخه‌ی Release و نسخه‌ی داخل ZIP هش یکسان دارند.
- تب «تحلیل زنده» همین مقایسه را برای فایل ورودی کاربر با مرجع‌های ذخیره‌شده انجام می‌دهد (اگر فایل همان
  `onix-hub.elf` باشد، ستون‌های «فایل شما» و «مرجع» باید برابر باشند).

---

## ۱۴) محدودیت‌های باقی‌مانده

1. **نبود decompiler** (Ghidra/IDA/radare2): بازسازی Pseudocode و تحلیل CFG/Call Graph انجام نشد.
2. **نبود دسترسی نوشتن به GitHub**: نه توکن، نه `gh` CLI؛ `git push --dry-run` با خطای
   `could not read Username for 'https://github.com'` شکست خورد.
3. **نبود SDK/سخت‌افزار PS5**: `make ps5` اجرا نشد؛ هیچ تست اجرایی روی PS5 انجام نشد.
4. **رمزگشایی‌نشدن بلاب GUI و کانتینرهای SCE**: فهرست کامل endpointهای مرجع و محتوای `eboot.bin`/`libc.prx` نامعلوم است.
5. **نبود Oodle SDK**: بدون آن، تولید خروجی Kraken «بیت‌به‌بیت یکسان» با مرجع ممکن نیست. یادداشت نسخه‌ی خود v18
   («Now produces byte-for-byte identical results to the official Oodle SDK») همین وابستگی را تأیید می‌کند.
6. **نبود کلیدهای patch-chain**: بازسازی Update PKG دلتا بدون آن ممکن نیست.
7. **وابستگی GUI به pycryptodome**: build بدون نصب آن شکست می‌خورد (در requirements-build.txt ثبت شده است).

---

## ۱۵) فهرست موارد تأییدنشده

- تطابق بایت‌به‌بایت `webui/index.html` بازسازی‌شده با GUI اصلی (ادعای VERIFICATION.md مخزن مقصد).
  تست CI موجود فقط **خودسازگاری** رمزگشایی (بلاب ↔ همان فایل وب) را ثابت می‌کند، نه تطابق با مرجع.
- هر رفتار اجرایی روی PS5 (رابط Native، دسترسی `/data`، سرویس‌های SCE، PlayGo واقعی).
- صحت حدس‌های `/api/shuH` و `/api/staH` به‌عنوان `/api/shutdown` و `/api/status`.
- محتوای `eboot.bin` و `libc.prx`.
- کفایت ۵۳ handler موجود از نظر تطابق رفتاری با مرجع (فقط وجود کد و تست میزبان تأیید شده است).
- `kraken` و `oodle` در مخزن مقصد: صرفاً رشته‌ی خطا؛ تأیید شد که پیاده‌سازی وجود ندارد (این مورد **تأییدشده‌ی منفی** است).

---

## ۱۶) لینک Commitها

هیچ commit جدیدی در `https://github.com/sarbazips-del/UpdatePkg` ثبت نشد (بدون credential).
آخرین commit مخزن در زمان بررسی: `b3a117c Merge pull request #6 from sarbazips-del/fix/ps5-filesystem-access`.
برای اعمال گزارش روی مخزن مقصد:

```bash
cd UpdatePkg
git apply /path/to/UpdatePkg-report.patch     # فایل REVERSE_ENGINEERING_REPORT.md را اضافه می‌کند
git add REVERSE_ENGINEERING_REPORT.md && git commit -m "docs: add v18 reverse-engineering and gap report"
```

## ۱۷) لینک Workflowهای موفق

Workflowی اجرا نشد. تنها workflow موجود `.github/workflows/build.yml` است که با push/PR/tag فعال می‌شود؛ اجرای آن
در این محیط ممکن نبود (نیازمند clang-18/lld-18 و استخراج SDK).

## ۱۸) Release نهایی

هیچ Releaseای ساخته نشد. طبق معیارهای پذیرش، بدون build موفق PS5 و تست تأییدنشده، انتشار Release مجاز نیست.

---

## ضمیمه A — بازتولید کامل شواهد

```bash
# ۱) دریافت و تأیید
curl -L -o onix-hub.elf   https://github.com/abasow/onix-hub/releases/download/v18/onix-hub.elf
curl -L -o PPSA01959.zip  https://github.com/abasow/onix-hub/releases/download/v18/PPSA01959.zip
sha256sum onix-hub.elf PPSA01959.zip

# ۲) تحلیل
readelf -h -l -S -d -n onix-hub.elf && strings -n 6 onix-hub.elf | wc -l
unzip -t PPSA01959.zip && unzip -q PPSA01959.zip -d extract

# ۳) شواهد پروژه
python3 tools/re_analysis.py        # → src/data/analysis.json
python3 tools/api_audit.py          # → src/data/api_audit.json

# ۴) موتور تحلیل و تست‌ها
npx esbuild tools/verify_engine.ts --bundle --platform=node --format=esm --outfile=/tmp/ve.mjs && node /tmp/ve.mjs
npx esbuild tools/verify_zip.ts    --bundle --platform=node --format=esm --outfile=/tmp/vz.mjs && node /tmp/vz.mjs
npx esbuild tools/ssr_check.tsx    --bundle --platform=node --format=cjs --jsx=automatic --outfile=ssr.cjs && node ssr.cjs

# ۵) مخزن مقصد
git clone https://github.com/sarbazips-del/UpdatePkg.git && cd UpdatePkg
python3 -m pip install -r requirements-build.txt
make host && bash tools/smoke_test.sh      # PASS=112 FAIL=0
```

## ضمیمه B — نقشه‌ی راه اولویت‌دار (برای نشست بعدی)

| اولویت | کار | معیار پذیرش |
|---|---|---|
| P0 | حذف پاسخ‌های ثابت `/api/update`, `/api/fs/dlstatus`, `/api/fmgetstatus`, `/api/patchstatus` و اتصال به وضعیت واقعی job | هر پاسخ باید از state واقعی برنامه بیاید؛ تست واحد برای حالت idle/running/failed |
| P0 | لایه‌ی job با cancel/hold/resume واقعی | `/api/cancel` و `/api/hold` و `/api/resume*` تست‌پذیر و غیر-501 |
| P1 | درایورهای `ffpkg`, `ffpfs`, `ffpfsc` پشت ABI واحد image | build/unpack/convert برای هر پنج فرمت + round-trip test |
| P1 | Install queue واقعی بر پایه‌ی `libSceAppInstUtil` | تست روی PS5 یا حداقل stub قابل‌تست روی میزبان |
| P2 | سیاست کدک (Oodle SDK یا اعلام رسمی نبود Kraken) و هم‌خوان‌سازی UI | حذف `kraken=99` از UI یا پیاده‌سازی واقعی |
| P2 | بازیابی/رمزگشایی بلاب GUI با decompiler روی `0xd...`/`0x1d1e90` | استخراج فهرست کامل endpointهای مرجع و مقایسه‌ی تفاضلی |

---

### پیوست شواهد خام (خلاصه‌ی خروجی‌ها)

```
$ sha256sum onix-hub.elf PPSA01959.zip
a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768  onix-hub.elf
5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0  PPSA01959.zip

$ make host        → [+] built onix-hub-host
$ bash tools/smoke_test.sh → PASS=112 FAIL=0 → SMOKE TEST OK ✓
$ node verify_engine  → 21 PASS / 0 FAIL → ENGINE VERIFY OK
$ node verify_zip     → 8 PASS / 0 FAIL  → ZIP VERIFY OK
$ node ssr.cjs        → ۷ نما → SSR RENDER OK
$ git push --dry-run  → fatal: could not read Username for 'https://github.com': terminal prompts disabled
```
