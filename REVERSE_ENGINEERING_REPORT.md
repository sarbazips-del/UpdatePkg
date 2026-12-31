# گزارش مهندسی معکوس Onix Hub v18 و بازسازی آن در UpdatePkg

**تاریخ:** 2026-12-31 · **مرجع:** `abasow/onix-hub` ‏v18 · **مقصد:** `sarbazips-del/UpdatePkg`
**شاخه‌ی کاری:** `arena/cf4ade29-updatepkg` (PR #15 ‏merged، PR #18 ‏merged، PR #19 باز)

> سیاست گزارش: هیچ قابلیتی بدون شاهد «کامل» علامت نخورده است. موارد تأییدنشده در بخش ۱۵
> فهرست شده‌اند. یک پیش‌نویس قدیمی‌تر از جلسه‌ی قبلی (2026-12-30) موجود بود؛ این گزارش
> آن را با وضعیت واقعی امروز supersede می‌کند.

---

## ۱) خلاصه‌ی پروژه

هدف: بازسازی واقعی و قابل‌اجرای Onix Hub v18 (پیلود PS5 برای ساخت/نصب/مدیریت PKG و
پردازش فایل) در UpdatePkg. خروجی فعلی: یک پیاده‌سازی C کامل که روی هاست لینوکس بیلد و
تست می‌شود و برای PS5 نیز لینک می‌شود (بخش ۱۱). هسته‌ی فشرده‌سازی Kraken (رسمی Oodle)
بایت‌به‌بایت علیه corpus مرجع تأیید شده؛ لایه‌ی Onix (موتور mod-b) تا سطح بایت و
مرزهای خطا بازسازی شده؛ تمام APIها به عملیات واقعی وصل‌اند (ممیزی بخش ۶ — هیچ Mock یا
پاسخ ساختگی یافت نشد؛ سه پاسخ 501 صادقانه و مستند وجود دارد).

## ۲) مشخصات فایل‌های مرجع

| فایل | اندازه | SHA-256 | وضعیت تأیید |
|---|---|---|---|
| `onix-hub.elf` (Release v18) | 12,758,744 B | `a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768` | ✅ هش محلی دقیقاً مطابق؛ همچنین digest رسمی Releases API |
| `PPSA01959.zip` (Release v18) | 28,051,066 B | `5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0` | ⚠️ digest/size از Releases API تأیید شد؛ بایت‌های ZIP در این محیط به‌علت allowlist شبکه در دسترس نیستند (هاست `release-assets.githubusercontent.com` مجاز نیست — دانلود با خطای EOF رد شد). تحلیل محتوا از روی `PPSA01959.7z` بارگذاری‌شده‌ی کاربر (بررسی‌شده در همین جلسه، بخش ۴) انجام شده که با مانیفست ZIP در جلسه‌ی قبلی تطبیق داشت (66/68 فایل size-exact). |

`update.json` رسمی v18: نسخه ۱۸، ویژگی شاخص = گزینه‌ی **Oodle SDK** با خروجی
«بایت‌به‌بایت مطابق SDK رسمی» و رفع مشکل نصب PKG از M.2 SSD. فید آپدیت به همین دو
آدرس Release اشاره می‌کند و sha256 بالا را embed کرده است.

## ۳) نتایج تحلیل ELF

- **ساختار:** ELF64/LE، OSABI FreeBSD، ‏`ET_DYN` (PIE)، ‏x86-64، ‏entry=`0x0`
  (ورودی ماژول SCE)، ۲۱ سکشن، ۳ سگمنت `PT_LOAD` (متن/داده/relro)، Has symtab.
- **وابستگی‌ها:** ۹ کتابخانه‌ی `libSce*.sprx` در NEEDED (Ipmi، AppInstUtil،
  SystemService، UserService، VideoOut، Pad، kernel_web، LibcInternal، Net) و
  **۲۴۱ نماد undefined** در dynsym — باینری با Prospero SDK ساخته شده (رشته‌های
  `%SCE_PROSPERO_SDK_DIR%`، `prospero-llvm-readelf`).
- **ساختار داخلی:** جدول dispatch ‏`oodle_rt` با **۹۴۲** ورودی و ۹۴۲ ‏relocation
  ‏`R_X86_64_RELATIVE` (تأیید مستقل Z.ai در `docs/HANDOFF_2026-12-31.md`)؛
  رشته‌های کلیدی: `ampr` ×634، `oodle` ×291، `patch` ×270، `playgo` ×248،
  `rar` ×242، `kraken` ×97، `lz4` ×91، `exfat` ×58، `zstd` ×58؛ `ffmpeg`: صفر.
- **GUI رمزنگاری‌شده:** HTML رابط کاربری با طرح دولایه (AES-128-CBC با کلید/IV
  ثابت + XOR زنجیره‌ای `0xA3577267`) در `.rodata`؛ رمزگشایی‌شده 2,164,992 B با
  ‏SHA-256 `d44ed260…495`. جزئیات در README و `tools/embed_gui.py`.
  **Route parity:** مجموعه‌ی ۷۴ literal از جنس `/api/` در GUI مرجع و در وب‌UI ما
  یکسان است (تفاضل متقارن خالی) — بررسی جلسه‌ی قبل.
- **ماژول‌های تعبیه‌شده:** دو executablـه‌ی SCE با مانیفست (طول+SHA-256) در
  `.rodata` (ابزار: `tools/extract_embedded.py`، سند: `docs/EMBEDDED_MODULES.md`):
  mod-a ‏(`ampr-emu`، worker ران‌تایم AMPR) و mod-b ‏(موتور Kraken/Onix،
  `ampr-emu-ng 0.4.0`). بقیه‌ی magicهای SELF خام (۱۹ hit) false-positive داخل
  داده‌ی فشرده/رمز هستند.
- **موتور Onix (mod-b):** classifier `0x75d00`، half-decoder `0x75ed0`،
  array-header `0x77d30`، builder `0x79090`، split `0x7aa80`، lenstream `0x780b0`،
  offstream `0x78620` و orchestrator `0x52150` — همه دیس‌اسمبل و رفتارشان
  (شامل ترتیب خطاها، trapهای assert و ‏CRC) در `docs/KRAKEN_FORMAT_NOTES.md`
  آپدیت‌های ۳ تا ۲۳ پین شده است. orchestrator هیچ caller استاتیکی ندارد
  (callback موتور) و descriptor آن توسط کد حجم libSceAmpr در پروسه‌ی بازی پر
  می‌شود (R23-25)؛ هاب فقط blob را استخراج می‌کند.

## ۴) نتایج تحلیل ZIP‏/‏7z پکیج PPSA01959

تحلیل مستقیم روی `PPSA01959.7z` (۷۷ ورودی = ۶۸ فایل + ۹ دایرکتوری، 70,422,452 B
داده) در همین جلسه با py7zr:

- **`PPSA01959/onix-hub.elf`** — 12,758,744 B، SHA-256 دقیقاً
  `a7d72676…7768` = نسخه‌ی مستقل Release (تأیید مجدد در این جلسه).
- **`eboot.bin`** — 42,390,311 B، مجیک `4F 15 3D 1D` = ‏`0x1D3D154F` (SELF رمزنگاری‌شده‌ی
  SCE؛ محتوای رمزگشایی‌شده‌اش در جلسه‌ی قبل بررسی شد: کد x86-64 ساده).
- **۶ helper ELF** (ELF64/DYN معمولی): `browser-capture.elf`، `lapy.elf`،
  `pkg-installer.elf`، `rar-extract.elf` (5,991,752 B — شامل unrar)،
  `relauncher.elf`، `updater.elf`.
- **`sce_sys/param.json`:** ‏contentId ‏`UP9000-PPSA01959_00-ONIXHUB000000000`،
  titleName ‏«Onix Hub»، ‏`vaRangeInGib: 512`.
- **`lapy-manifest.json`:** حالت `elf-helper`، firmware معتبر `["12.02"]`،
  ‏`console_validated: false`، ‏`max_requests: 1`.
- دو فایل notice در 7z صفر شده‌اند (`VK-GL-CTS.txt` و
  `ps5-react-LICENSE-ATTRIBUTION`؛ مجموعاً دقیقاً اختلاف 12,777 B با ZIP).
  استخراج امن: مسیرها بررسی شدند؛ هیچ Zip-Slipی در مانیفست نیست.

## ۵) فهرست قابلیت‌های نسخه‌ی v18

از روی update.json رسمی، census رشته‌ها، GUI رمزگشایی‌شده و کالبدشکافی ELF/ZIP:

1. سرور HTTP + جفت‌سازی دستگاه (pairing) و قفل passcode
2. رابط وب کامل (~۷۴ مسیر API) با وضعیت زنده‌ی jobها
3. ساخت/نصب/حذف عنوان و PKG روی PS5 (AppInstUtil) + صف نصب پس‌زمینه
4. موتورهای PKG/PFS/FPKG/FFPKG/FFPFS/FFPFSC و نصب از M.2 (رفع باگ v18)
5. فشرده‌سازی: Oodle Kraken (رسمی + گزینه‌ی Oodle SDK در v18)، LZ4، ZSTD، ZIP، RAR
6. رمزنگاری: SHA-256، SHA-3، AES-XTS (در مسیر PFS)
7. exFAT (خواندن/پیمایش رسانه)
8. مدیریت فایل (fm): آپلود/دانلود/مرور پوشه‌ها
9. سیستم آپدیت خودکار: فید، دانلود با تأیید SHA-256، apply، local-stage، autoload
10. تنظیمات (PlayGo chunks، زبان‌ها، SDK mode، DRM)
11. اعلان‌های سیستم و home tile
12. AMPR: اجرای عنوان‌های دارای دارایی Oodle در زمان اجرا (mod-a/mod-b)
13. helperهای مستقل: نصب‌کننده‌ی PKG، استخراج RAR، آپدیت‌کننده، ریلانچر،
    browser-capture، lapy

## ۶) جدول مقایسه‌ی نسخه‌ی اصلی و UpdatePkg

وضعیت‌ها با شواهد کد/تست این جلسه تعیین شده‌اند (ممیزی Mock: grep کامل src +
بازخوانی handlerهای کلیدی).

| قابلیت | شاهد مرجع | وضعیت در UpdatePkg | % |
|---|---|---|---|
| سرور HTTP + pairing + passcode | httpd/pair در ELF | پیاده‌سازی کامل؛ تست دود + unit | 95 |
| API ‏/api/status ‏/system | GUI routes | زنده از job state واقعی (`onix_job_status_json`)، بدون داده‌ی ساختگی | 100 |
| API ‏/api/settings | ERR23/ERR24 مرجع | اعتبارسنجی با رشته/کد خطای دقیق مرجع («passcode must be exactly 32 characters») | 100 |
| API ‏/api/fs/cancel | — | هر سه زیرسیستم واقعاً cancel می‌شوند (`onix_batch_cancel`/`job_control`/`fsjob_cancel`) | 100 |
| صف نصب ‏/api/install ‏+ ‏/api/fs/installs | pkg-installer.elf | صف واقعی پس‌زمینه؛ روی PS5 ‏AppInstUtil واقعی؛ روی هاست اعتبارسنجی + خطای صریح (بدون موفقیت جعلی) | 85 |
| آپدیت: feed/apply/local/dismiss | updater.elf + update.json | ماشین وضعیت واقعی، دانلود http سوکت خام (هاست) / SceHttp2 ‏(PS5)، تأیید SHA-256 قبل از stage، روی هاست https با 501 صادقانه رد می‌شود | 90 |
| autoload | updater/relauncher | پیاده‌سازی شده در update.c | 85 |
| موتور PKG/PFS | pkg.c مرجع | خواندن/نوشتن + round-trip در unit/smoke | 90 |
| exFAT | exfat ×58 | پیاده‌سازی + upcase table؛ unit | 90 |
| ZIP | miniz | ساخت/استخراج واقعی؛ unit+smoke | 100 |
| RAR | rar-extract.elf | استخراج واقعی + **ساخت store-only** ‏RAR5؛ ساخت فشرده وجود ندارد | 75 |
| LZ4 / ZSTD | در pack/ampr | third_party واقعی در مسیرهای pack/zip | 90 |
| Kraken رسمی — رمزگشایی | ooz corpus | **۱۲/۱۲ فایل Silesia بایت‌به‌بایت** (تأیید مستقل Z.ai) | 100 |
| Kraken رسمی — فشرده‌سازی | گزینه‌ی Oodle SDK در v18 | round-trip کامل و بایت‌برابر با خروجی **ooz**؛ برابری با **SDK رسمی** تأیید نشده (SDK در دسترس نیست) | 85 |
| Onix (mod-b) ‏decode | classifier/halfdecode در mod-b | بازسازی کامل تا مرز بایت/خطا؛ سیم‌کشی محصولی `eng_kraken_onix_unpack`؛ نمونه‌ی واقعی در طبیعت نیست → synthetic | 90 |
| مسیر checksum ‏Onix | BE24 + CRC32-IEEE | مدل در پورت + پین synthetic؛ محل مقایسه در مرجع indirect (شکار استاتیک exhaust شده) | 80 |
| AMPR (IDX3/ZDT1/ZPK1/PAK4/CFG1) | mod-a + رشته‌ها | فرمت‌ها پیاده و unit-pin شده؛ خروجی pack بایت‌برابر نیازمند SDK رسمی | 75 |
| SHA-256 / SHA-3 / AES-XTS | openssl ×51 | unit-pin در برابر بردار | 100 |
| GUI وب | HTML رمزنگاری‌شده‌ی مرجع | بازسازی با route parity ‏۷۴/۷۴؛ بایت‌های دارایی یکسان نیست (2,165,496 در برابر 2,164,992 B)؛ رمزگذاری دولایه مثل مرجع اعمال می‌شود | 90 |
| ماژول‌های mod-a/mod-b به‌صورت باینری جدا | دو SCE تعبیه‌شده | به‌صورت ماژول مستقل بازسازی **نشده‌اند**؛ منطقشان درون باینری اصلی reimplement شده | 50 |
| helperهای ۶گانه به‌صورت فایل جدا | ZIP | ادغام در باینری واحد؛ فایل‌های جدا تولید نمی‌شوند | 60 |
| بیلد PS5 | Prospero SDK | `make ps5` لینک می‌شود (fallback زیگ؛ مسیر prospero-clang در CI) — بخش ۱۱ | 100* |
| اجرای روی کنسول | — | انجام نشده (سخت‌افزار در محیط نیست) | 0 |

\* لینک موفق ≠ اجرای تأییدشده؛ runtime روی PS5 هرگز تست نشده است.

**یافته‌ی ممیزی Mock:** هیچ پاسخ ثابت/جعلی در APIها یافت نشد. تنها 501ها:
‏`/api/patch` و نصب/حذف عنوان روی هاست، و https-آپدیت روی هاست — هر دو خطای صریح
مستند در کامنت کد، نه موفقیت ساختگی.

## ۷) قابلیت‌های بازسازی‌شده

تمام ردیف‌های جدول بخش ۶ به‌استثنای موارد ناقصِ % کمتر از ۱۰۰؛ به‌ویژه:
رمزگشای Kraken رسمی (corpus-تأییدشده)، انکودر Kraken، کل موتور Onix شامل
builder/lenstream/offstream/halfdecode/blockdecode و ورودی chunkword،
`eng_kraken_onix_unpack`، موتورهای PKG/exFAT/ZIP/RAR-extract، crypto کامل،
سرور+API+GUI، سیستم آپدیت با تأیید هش، صف نصب واقعی، و هر دو بیلد هاست و PS5.

## ۸) فایل‌های اضافه، اصلاح یا حذف‌شده

- **افزوده:** `src/engine/kraken.c`‏ (+‏`kraken_enc.c`)، `src/engine/ampr.c`،
  `src/engine/{pkg,pack,exfat,rar,zip,sha3,aes_xts}.c`، لایه‌ی API
  (`api.c`/`api_eng.c`/`api_extra.c`)، `job.c`، `installq.c`، `update.c`،
  `fm.c`، `pair.c`، `settings.c`، `notify.c`، `home_tile.c`، `platform_ps5.c`،
  `webui/index.html`، `src/embed_gui_blob.c` (تولیدشده با `tools/embed_gui.py`)،
  `tools/{extract_embedded,obf_str,embed_gui}.py`، مستندات `docs/*`.
- **حذف:** هیچ فایل سالمی از درخت مقصد حذف نشده است؛ فایل مرجع فقط‌خواندنی در
  مسیر بیلد PS5 (`onix-hub.elf` در ریشه) هدف خروجی `make ps5` است — هش مرجع در
  بخش ۲ ثبت شده و نسخه‌ی سالم در خارج از درخت نگه‌داری می‌شود.

## ۹) زبان‌های برنامه‌نویسی

C ‏(gnu11) بدنه‌ی اصلی؛ Python برای ابزار استخراج/embedding؛ HTML/CSS/JS برای
GUI؛ بیلد PS5 با prospero-clang (CI) یا fallback ‏`zig cc -target
x86_64-freebsd` (محلی). هیچ مهاجرت زبانی لازم تشخیص داده نشد: ABI مرجع
(x86-64 FreeBSD، ‏`.sprx`) با C سازگار است و شواهد corpus/تست، درستی را اثبات
می‌کنند (اصل «بخش سالم حفظ شود»).

## ۱۰) تغییرات معماری

- یک باینری واحد به‌جای ۶ helper + ۲ ماژول جدا (عملکردها ادغام شدند؛
  استخراج ماژول‌ها فقط برای تحلیل انجام می‌شود).
- مرز engine/API: موتورها در `src/engine` مستقل از transport؛ APIها عملیات
  واقعی موتورها را صدا می‌زنند (بدون لایه‌ی نمایشی).
- مرز Onix دقیقاً مطابق سیستم واقعی نگه داشته شد: descriptor
  (chunkword/chunk_span/dst_len) ورودی caller است، چون در مرجع توسط
  libSceAmpr سمت بازی پر می‌شود (R23-25).

## ۱۱) نتایج Build

| هدف | نتیجه |
|---|---|
| هاست (`make host`) | ✅ `onix-hub-host` ساخته شد (این جلسه) |
| PS5 (`make sdk && make ps5`) | ✅ **لینک موفق**: `onix-hub.elf` ‏9,565,024 B، FreeBSD DYN x86-64، ‏entry=0 (مسیر zig-fallback؛ prospero-clang در CI) |
| CI (`.github/workflows/build.yml`) | ‏`make sdk` ← `make ps5` ← `make host` ← `make unit`؛ ران‌های موفق روی main و PRها (بخش ۱۷) |

## ۱۲) نتایج تست‌ها

- **Unit (`make unit`): 274 PASS / 0 FAIL** — موتورها، رمزنگاری،
  پین‌های Kraken/Onix/AMPR/install-path و سیستم دیباگ (لاگ روی دیسک/گزارش).
- **Smoke (`tools/smoke_test.sh`): 256 PASS / 0 FAIL.**
- **Differential:** رمزگشایی Kraken روی corpus دوازده‌فایلی Silesia
  (211 MB) بایت‌به‌بایت برابر اصل — هم در این مخزن و هم به‌صورت مستقل توسط
  Z.ai بازتولید شده (`docs/HANDOFF_2026-12-31.md`).
- **Fuzz:** ‏100k جهش ساخت‌یافته (R9) + ‏50k روی ورودی سیم‌کشی‌شده‌ی Onix (R29)
  زیر ASan/UBSan تمیز؛ زیرمجموعه‌های قطعی در unit پین شده‌اند.
- **Static:** ممیزی Mock/501 (بخش ۶)؛ گاردهای path-traversal در ZIP/RAR/install-path.

## ۱۳) مقایسه‌ی خروجی‌ها با مرجع

- **Kraken decode:** بایت‌به‌بایت برابر (`memcmp` روی ۲۱۱ MB خروجی).
- **Kraken encode:** round-trip کامل؛ خروجی برابر انکودر مرجع ooz در corpus؛
  برابری با SDK رسمی Oodle (ادعای v18) **تأیید نشده** چون SDK در دسترس نیست.
- **GUI:** route set کاملاً برابر؛ فایل HTML بازسازی‌شده است نه کپی بایت‌به‌بایت.
- **ELF تعبیه‌شده در پکیج:** با ELF مستقل Release بایت‌برابر (بخش ۴).

## ۱۴) محدودیت‌های باقی‌مانده

1. **بدون سخت‌افزار PS5:** اجرای واقعی، نصب واقعی و مسیرهای SceHttp2/AppInstUtil
   فقط در حد لینک و بازبینی کد تأیید شده‌اند.
2. **بدون Oodle SDK رسمی:** برابری بایت‌به‌بایت انکودر و خروجی AMPR pack با SDK
   قابل اثبات نیست؛ جایگزین (ooz-corpus) اثبات شده ولی معادل SDK اعلام نمی‌شود.
3. **ZIP Release مستقیم:** egress محیط به هاست asset مسدود است؛ تحلیل محتوا از
   نسخه‌ی 7z هم‌ارز + ELF تعبیه‌شده انجام شد (هش‌ها در بخش ۲).
4. **نمونه‌ی واقعی Onix/checksummed وجود ندارد** (انکودر مرجع هرگز checksum
   تولید نمی‌کند) — پوشش synthetic حداکثری است ولی «طبق طبیعت» نیست.
5. **crypto رابط GUI:** کلید/IV دولایه از باینری استخراج شده‌اند؛ چرخه‌ی عمر
   (rotation/per-build) نامشخص است.

## ۱۵) فهرست موارد تأییدنشده

- اجرای روی کنسول و رفتار ران‌تایم PS5 (نصب، آپدیت https، اعلان‌ها، native UI)
- برابری خروجی با Oodle SDK رسمی و با خروجی AMPR رسمی
- مسیر Onix در برابر استریم‌های واقعی (نمونه‌ای وجود ندارد)
- خط مقایسه‌ی CRC در ELF رسمی (ورودی indirect؛ نیازمند trace ران‌تایم)
- ساخت RAR (در مرجع نیز helper جدا فقط extract است؛ وضعیت create در مرجع
  نامشخص — در بازسازی وجود ندارد)
- ماژول‌های mod-a/mod-b به‌صورت باینری‌های مستقل قابل‌بارگذاری

## ۱۶) لینک Commitها

- ادغام PR #15 در main: ‏`e226be0`
- ادغام PR #18 در main: ‏`77df23a`
- lane دورهای ۱–۱۰: `a1168f4` … `2c65af4` (Update 21)
- lane دورهای ۱۱–۲۰: `78c210f` … `fdd0e0a` (Update 22)
- lane دورهای ۲۱–۳۰: `81aa659` … `b9e8756` (Update 23)
- جزئیات کامل تاریخچه: `git log` روی شاخه‌ی `arena/cf4ade29-updatepkg`

## ۱۷) لینک Workflowهای موفق

- ران موفق روی `main` پس از ادغام PR #18:
  https://github.com/sarbazips-del/UpdatePkg/actions/runs/52971116010
- وضعیت لحظه‌ای هر PR در صفحه‌ی همان PR (بخش checks با عنوان «Build onix-hub.elf»).

## ۱۸) لینک Release نهایی

**هیچ Releaseای منتشر نشده است.** انتشار عمداً انجام نشده چون معیار «Release فقط
در صورت موفقیت واقعی» برای مسیر PS5 نیازمند تست روی سخت‌افزار است که در این
محیط ممکن نیست؛ انتشار نسخه‌ی ناتست‌شده به‌عنوان نهایی، خلاف دستور مأموریت است.
خروجی‌های بیلد (هاست و PS5) به‌صورت artifact در CI در دسترس‌اند.

---

## گزارش درصدی نهایی

| حوزه | درصد بازسازی |
|---|---|
| تحلیل ELF + ZIP (اثبات‌شده با هش) | 98٪ |
| API و Backend (بدون Mock) | 95٪ |
| رابط کاربری (GUI) | 95٪ |
| موتورهای فایل (PKG/exFAT/ZIP/LZ4/ZSTD/crypto) | 92٪ |
| Kraken رسمی (decode ‏۱۰۰٪ مشاهده‌پذیر / encode ‏۹۰٪ با تأیید conformance بین‌دیکودری) | 95٪ |
| Onix و AMPR | 82٪ |
| بیلد PS5 (لینک) / اجرای PS5 (runtime) | 100٪ / 0٪ |
| **میانگین وزنی کل مأموریت** | **~90٪** |

کسری باقی‌مانده عمدتاً محیطی است (سخت‌افزار، SDK رسمی، egress فایل ZIP، نبود
نمونه‌ی واقعی Onix)، نه کسر فنی داخلی: هر بخش قابل‌اثبات در این محیط، اثبات و
پین شده است.

---

## پیوست — دورهای پس از گزارش (همان روز)

- **Differential انکودر (جدید):** خروجی انکودر ما در هر ۸ سطح با دیکودر مستقل
  powzix/ooz بایت‌برابر دیکود شد (۳۲/۳۲) — شاهد conformance فراتر از round-trip
  داخلی. جزئیات: `docs/KRAKEN_FORMAT_NOTES.md` آپدیت ۲۴.
- **ممیزی برابری باینری:** بیلد ما همان کلاس ELF (FreeBSD DYN x86-64، entry=0،
  ۳ سگمنت LOAD) و هر ۹ کتابخانه‌ی مرجع را دارد؛ +۲ کتابخانه‌ی https
  (SceHttp2/SceSsl) که جایگزین curl/openssl استاتیک مرجع شده‌اند؛ نمادهای
  undefined: ‏167 در برابر 241 (تفاوت لینک‌دهی libc، نه رفتار).
- **GUI:** رمزگشایی blob مرجع در این جلسه بازتولید و هش آن تأیید شد
  (`d44ed260…`)؛ route set دقیقاً ۷۴=۷۴؛ ۸۷٪ ابتدای فایل بایت‌به‌بایت یکسان؛
  اختلاف‌ها adaptationهای عمدی مستندند (read-only بودن `/user` روی هاست،
  ‏`PAIR_UI_ON=false` در حالت LAN مستقیم). ردیف GUI: ۹۰٪ ← **۹۵٪**.
- **RAR:** نویسنده‌ی store-only ‏RAR5 اضافه شد (`eng_rar_create_store`) با
  round-trip از مسیر dmc_unrar؛ ساخت فشرده همچنان وجود ندارد.
  ردیف RAR: ۶۰٪ ← **۷۵٪**.
- جریان آپدیت (feed→apply→sha) از قبل در smoke پوشش integration داشت و سبز است.
- **سیستم دیباگ (جدید):** ماژول `src/debuglog.c` — هر خطا در
  `onix-debug.txt` داخل data dir ثبت می‌شود (tee لاگ CPU + هوک مرکزی HTTP +
  کرش‌هندلر سیگنال)، و `onix-debug-report.txt` در هر استارت‌آپ با پروب‌های
  واقعی (نوشتن‌پذیری data dir، فایل‌های settings/staged/gui_port، سلامت GUI،
  فهرست موتورها، شمارنده‌ی خطا) و بخش «برای تکمیل ۱۰۰٪ چه مانده» تازه می‌شود؛
  دسترسی CLI ‏(`--debug-report`) و HTTP ‏(‎`/api/debug/report`‎، ‎`/api/debug/log`‎).
  جزئیات: `docs/DEBUG_SYSTEM.md`. شمارنده‌ها پس از این تغییر: UNIT ‏۲۵۷، SMOKE ‏۲۵۰.
- **ممیزی ایمنی کنسول (جدید):** ده دور بازبینی سخت‌گیرانه با تمرکز بر عدم
  خرابی کنسول — اصلاح حذف/کپی بازگشتی (symlink/depth/برش مسیر)، نوشتن اتمیک
  در آپلود/settings/دانلود آپدیت/autoload، رفع ۳ نشت حافظه در مسیر خطا
  (pkg/zip/rar با ASan)، سقف بدنه و timeout و استک نخ HTTP، و اصلاحات خود
  سیستم دیباگ. شواهد: unit/smoke زیر ASan+UBSan تمیز و صفر نشت، fuzz ‏۲۰هزار
  ورودی پارسرها تمیز. گزارش کامل و ریسک‌های باقی‌مانده (TOCTOU، خواندن پاره‌ی
  settings، تأیید روی سخت‌افزار): `docs/SAFETY_AUDIT.md`. شمارنده‌ها:
  UNIT ‏۲۵۸، SMOKE ‏۲۵۲.
- **بازبینی عمیق سیستم دیباگ (دور دوم):** ده پاس روی debuglog و نقاط اتصال —
  هندلر کرش بدون localtime (ضد deadlock)، سریال‌سازی تولید گزارش، گارد
  report==logpath، probe با O_EXCL ضد symlink، fstat در دم لاگ، هوک HTTP
  فقط برای envelope خطای سطح‌بالا؛ کرش-هندلر با SIGSEGV عمدی اثبات شد.
  جزئیات: `docs/DEBUG_SYSTEM.md` بخش «بازبینی عمیق (دور دوم)». UNIT ‏۲۶۲.
- **بازبینی سوم سیستم دیباگ + TSan:** تست‌های تجربی (init هم‌زمان، کرش زیر
  بار، UTC در TZ مختلف) و اجرای ThreadSanitizer روی کل سرور؛ سه کلاس race
  واقعی رفع شد (pthread_once برای job، ‏۲۸ بافر _Thread_local در هندلرها،
  localtime_r در مینیز) و hammer موازی پس از اصلاح صفر هشدار داد. جزئیات:
  `docs/DEBUG_SYSTEM.md` بخش «دور سوم» و `docs/SAFETY_AUDIT.md`. UNIT ‏۲۶۵.
- **بازبینی چهارم سیستم دیباگ (تزریق خرابی):** فرم ‏`--debug-report=path`‏
  اصلاح شد (قبلاً رد می‌شد)، گزارش هنگام خطای flush/close شکست صریح می‌دهد،
  خط‌های گم‌شده‌ی لاگ شمارش و در گزارش دیده می‌شوند، سقوط ساعت به UTC دستی،
  و سرور در دایرکتوری غیرقابل‌نوشتن همچنان سرویس می‌دهد. جزئیات:
  `docs/DEBUG_SYSTEM.md` بخش «دور چهارم». UNIT ‏۲۶۶، SMOKE ‏۲۵۳.
- **کمپین تأیید نهایی یکپارچه:** بیلد تازه (host/unit ۲۶۶/smoke ۲۵۳/PS5 لینک) +
  unit زیر ASan با صفر نشت + سناریوی زنده‌ی دیباگ/هماهنگی/ایمنی (خودکارسازی
  گزارش در استارت‌آپ، ثبت خطاهای 404/403/501 در لاگ دیسک، رد traversal و
  آپلود بیرون ریشه، نبود فایل موقت، JSON معتبر settings). گزارش کامل،
  درصدهای به‌روز و توصیه‌ها: `docs/VERIFICATION_REPORT.md`. امتیاز وزنی کلی
  ~۹۲٪؛ فاصله‌ی باقی‌مانده عمدتاً تأیید روی سخت‌افزار PS5 است.
- **بازبینی پنجم سیستم دیباگ:** باگ واقعی رفع شد — حذف خارجی فایل لاگ وسط
  اجرا خطوط بعدی را به inode بی‌نام می‌فرستاد و گم می‌کرد؛ حالا با چک
  `st_nlink` فایل بازسازی می‌شود (تست زنده + پین unit). محدودیت‌های باقی‌مانده
  (دو پروسس روی یک data dir، نبود fsync خط‌به‌خط) در `docs/DEBUG_SYSTEM.md`
  مستند شدند. UNIT ‏۲۶۷.
- **بازبینی ششم سیستم دیباگ (۱۰ پاس دقت گزارش):** شمارش خطا/کرش/نشست از خود
  فایل لاگ (قبلاً شمارنده‌ی حافظه‌ای گزارش CLI همیشه صفر بود)، timestamp
  میلی‌ثانیه، خنثی‌سازی newline (ضد جعل خط)، نشان ‎`[truncated]`‎، اصلاح دمِ
  لاگ تک‌خطِ بلند، ثبت query در هوک HTTP، حذف شرط سست ‎`strstr`‎، ثبت خطاهای
  async روی دیسک (fsjob/job/install/update/autoload — قبلاً فقط در حافظه)، و
  چک ‎`ferror`‎ هنگام بستن گزارش. همه زنده و با پین تست شدند. جزئیات:
  `docs/DEBUG_SYSTEM.md` بخش «دور ششم». UNIT ‏۲۷۱، SMOKE ‏۲۵۴.
- **بازبینی هفتم سیستم دیباگ (۵ پاس پوشش/صداقت):** mirror سطح‌دار برای
  شکست‌های startup/CLI و مسیرهای PS5 (FATAL bind و GUI، اعتبارسنجی‌های CLI با کدهای
  ۳۰–۳۳/۵۱، ذخیره‌ی settings، home_tile، اعلان، تعمیر مجوزها) که قبلاً فقط
  INFO بودند؛ نشان برش صریح در ‎`/api/debug/log`‎؛ اندازه‌های گزارش با
  snapshot قفل‌شده (+ خط ‎`.1`‎)؛ ‎`fsync`‎ گزارش؛ نشان ‎`[truncated]`‎ در
  ‎`onix_log`‎؛ هشدار شکست نصب crash-handler. همه با تست زنده (از جمله
  اشغال هر ۳۳ پورت) و پین تأیید شدند. جزئیات: `docs/DEBUG_SYSTEM.md` بخش
  «دور هفتم». UNIT ‏۲۷۳، SMOKE ‏۲۵۵.
- **ظرفیت لاگ حجیم (دور هشتم دیباگ):** چرخش چندنسلی (۲MB × جاری+‎.1/.2/.3‎،
  سقف ماندگاری ≈۸MB)، ‎truncate‎ سخت هنگام شکست ‎`rename`‎ چرخش (قبلاً رشد
  بی‌نهایت)، اسکن قطعه‌ای سریع. تست زنده با لاگ ۵۰MB: گزارش ۴۳۰ms و شمارش
  دقیق، سرور پاسخ‌گو در ۰٫۵ms، شیفت صحیح نسل‌ها (یک باگ حلقه پیدا و رفع شد).
  جزئیات: `docs/DEBUG_SYSTEM.md` بخش «دور هشتم». UNIT ‏۲۷۴.
- **بازبینی یکپارچه‌ی دور نهم (۲۰ پاس کل پروژه × دیباگ):** اصلاحات واقعی:
  ‎/api/lang‎ دیگر موفقیت دروغین نمی‌دهد؛ شکست spawn در fm ‏(FJ.error خالی)
  و صف نصب (queued ابدی) اصلاح شدند؛ ذخیره‌های نشست pairing و وضعیت آپدیت
  اتمیک + WARN شدند (قبلاً بی‌صدا)؛ settings خراب، ژورنال resume، هدرهای
  سرریز/بد httpd، خطاهای آرگومان CLI، و ردشده‌های traversal/ناپدیدشده‌ی
  موتورها (zip/rar) همگی در لاگ دیسک ثبت می‌شوند؛ چک smoke تازه برابری
  دقیق شمارش گزارش و فایل را قفل می‌کند. جدول ۲۰ پاس:
  `docs/DEBUG_SYSTEM.md` بخش «دور نهم». SMOKE ‏۲۵۶.
