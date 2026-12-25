# ONIX HUB v18 — پروژه‌ی قابل ساخت در GitHub (Reconstructed Build)

> این مخزن، **نسخه‌ی قابل‌کامپایلِ** «ONIX HUB v18» است که با مهندسی معکوس فایل
> باینری `onix-hub.elf` ساخته شده است. کافی است آن را در GitHub بگذارید تا
> GitHub Actions به‌صورت خودکار فایل **`onix-hub.elf`** نهایی را بسازد و
> تحویل‌تان دهد.

**English summary:** Buildable reconstruction of ONIX HUB v18 (PS5 payload). Push
this repo to GitHub and GitHub Actions builds a real, runnable `onix-hub.elf`
payload using the open-source ps5-payload-sdk. The full original web GUI is
embedded (AES-128-CBC + XOR, same scheme & keys as the original binary) and is
served byte-exact; legacy pairing endpoints, file manager, settings, notifications and
the REST API surface are reimplemented in C. The default browser flow uses direct LAN access without a pairing code.

---

## ⚡ سه قدم تا فایل ELF

1. در GitHub یک ریپوی جدید بسازید و **محتویات همین پوشه** را push کنید.
2. به تب **Actions** بروید —工作流 «Build onix-hub.elf» خودکار اجرا می‌شود.
3. از همان اجرا، artifact به نام **onix-hub-ps5** را دانلود کنید — داخلش
   `onix-hub.elf` و `SHA256SUMS` است. (اگر تگ `v*` بزنید، خودکار **Release** هم ساخته می‌شود.)

جزئیات بیشتر: [BUILDING.md](BUILDING.md)

## 🎮 استفاده روی کنسول

فایل `onix-hub.elf` را به ELF loader کنسول (پورت 9021 — همان لودری که خود
ONIX HUB استفاده می‌کند) بفرستید:

```bash
nc -q0 <IP-کنسول> 9021 < onix-hub.elf
```

سپس از هر دستگاهی که به همان شبکه‌ی محلی متصل است، مرورگر را روی آدرس کنسول و
پورت HTTP واقعی باز کنید؛ برای نمونه `http://192.168.1.2:9021/`.
**دیگر وارد کردن کد تأیید یا Pair کردن لازم نیست**؛ با دانستن IP و پورت مستقیماً
وارد GUI می‌شوید. پورت واقعی در اعلان کنسول و API سیستم نمایش داده می‌شود.

**نکته‌ی مهم دسترسی فایل‌ها:** سرور باید به‌صورت Payload از طریق ELF loader اجرا شود. میان‌بُر Home Screen این پروژه فقط رابط وب را باز می‌کند و خودش Payload را بارگذاری نمی‌کند؛ باز کردن صفحه در مرورگر یا اجرای یک برنامه‌ی عادی PS5 به‌تنهایی دسترسی Payload به `/data` و USB را ایجاد نمی‌کند. برای دیدن علت دقیق خطا، روی همان سرور باز کنید:
`http://PS5-IP:PORT/api/fs/diagnostics`.
مقدار `listable` و `errno` مشخص می‌کند مسیر واقعاً Mount و قابل‌خواندن است یا با خطای مجوز مواجه شده. این endpoint مجوز جدیدی اعطا نمی‌کند. از `chmod 777` روی ریشه‌ی حافظه یا پوشه‌های سیستمی استفاده نکنید.

> **هشدار امنیتی:** در حالت Direct LAN احراز هویت API غیرفعال است. هر دستگاهی که
> به این IP و پورت دسترسی شبکه‌ای داشته باشد می‌تواند API و عملیات مدیریتی برنامه
> را اجرا کند. فقط روی شبکه‌ی خصوصی و مورد اعتماد استفاده کنید؛ پورت را روی
> اینترنت یا Wi‑Fi عمومی در معرض دسترسی قرار ندهید.

در ساخت PS5، برنامه همچنین تلاش می‌کند میان‌بُر **Onix Hub** را در Home Screen
ثبت یا به‌روزرسانی کند. این میان‌بُر آدرس پورت واقعی همان اجرا را باز می‌کند؛
اما خود Payload را پس از راه‌اندازی مجدد کنسول بارگذاری نمی‌کند.
جزئیات و محدودیت‌ها: [HOME_SCREEN.md](HOME_SCREEN.md).

## ✅ چه چیزهایی واقعاً کار می‌کند؟

| بخش | وضعیت |
|---|---|
| 🌐 سرو **GUI واقعی Onix Hub** | ✅ بایت‌به‌بایت همان صفحه‌ی اصلی (2,164,992 بایت) که از دل باینری رمزگشایی شده — با **همان رمزنگاری دولایه‌ی اصلی** (AES-128-CBC + XOR با کلیدهای اصلی) در باینری جاسازی و در اجرا رمزگشایی می‌شود |
| 🔌 REST API سازگار با GUI | ✅ `pair/status|start|show`، `status`، `system`، `settings`، `lang`، `roots`، `fs/ls`، `fs/op` (mkdir/rename/delete/chmod/copy/move)، `mkdir`، `fmget` (دانلود)، `fs/upload`، `fs/mounts`، `fs/diagnostics`، `devices` + `kick`، `install`، `shutdown`، `update`، `hold/cancel`، `imgcache`، `resumecache` |
| 🔓 اتصال مستقیم شبکه | ✅ صفحه‌ی Pairing غیرفعال؛ ورود با `http://IP:PORT/` بدون کد تأیید یا توکن. Endpointهای قدیمی Pairing فقط برای سازگاری باقی مانده‌اند و برای دسترسی لازم نیستند. |
| 📁 فایل‌منیجر | ✅ مرور حافظه‌ی داخلی `/data`، USBهای Mountشده در `/mnt/usb*`، حافظه‌ی توسعه‌یافته‌ی `/mnt/ext*` و مسیرهای NTFS فقط در صورت Mount شدن توسط زیرسیستم سازگار در `/mnt/ntfs*`؛ نمایش ظرفیت/فضای آزاد؛ نوشتن فقط در مسیرهای کاربری و Mountشده. `/user` در صورت دسترس‌پذیری فقط‌خواندنی است. این بازسازی به‌تنهایی درایور NTFS خام اضافه نمی‌کند. |
| 🩺 عیب‌یابی فایل‌سیستم | ✅ `GET /api/fs/diagnostics` — نمایش UID/EUID و وضعیت وجود، فهرست‌پذیری، خواندن/نوشتن و خطای واقعی هر مسیر برای تشخیص Permission denied از Mount نبودن درایو. |
| 🔔 اعلان کنسول | ✅ `sceKernelSendNotificationRequest` — «Onix Hub: http://127.0.0.1:PORT/» |
| 📦 نصب/حذف PKG | ✅ نصب با `sceAppInstUtilInstallByPackage` + **حذف عنوان با `sceAppInstUtilAppUnUninstall`** (`POST /api/uninstall`) — بارگذاری SPRX مثل نمونه‌ی SDK؛ باینری اصلی هر دو را مستقیم import کرده است |
| 🌐 باز کردن مرورگر کنسول | ✅ کلید CROSS در UI دسته → `sceSystemServiceLaunchWebBrowser` روی آدرس GUI — مطابق رشته‌های اصلی «Open in browser» / «The browser did not open» (انتخاب کلید CROSS: INFERRED) |
| 🖥 سرویس‌های سیستمی اصلی | ✅ `sceSystemServiceHideSplashScreen`، `sceUserServiceGetInitialUser` (userId واقعی به‌جای 0xFF)، `PowerTick`+`SignalUserInput`+`ResetAutoPowerDownTimer`+`TurnOffScreenSaver` هنگام نمایش UI — همه از importهای اثبات‌شده‌ی باینری اصلی |
| ⚙️ تنظیمات/زبان | ✅ ماندگار در `/data/onixhub/settings.json` |
| 🔁 انتخاب پورت | ✅ پورت پایه 9021 با تا ۳۳ تلاش پیاپی؛ API و UI پورت واقعی انتخاب‌شده را نشان می‌دهند |
| 🏠 میان‌بُر Home Screen | 🟡 ثبت/به‌روزرسانی میان‌بُر وب با AppInstUtil؛ تأیید نمایش و اجرا نیازمند تست روی PS5 واقعی است |

## ⚖️ تفاوت‌های صادقانه با باینری اصلی

بازتولید **بایت‌به‌بایت** onix-hub.elf اصلی ممکن نیست (سورس اصلی منتشر نشده و
با SDK اختصاصی سونی ساخته شده). این پروژه یک **بازسازی واقعی و قابل اجرا** است:

- ✅ **وب‌GUI**: ۱۰۰٪ همان فایل اصلی (از دل باینری رمزگشایی شده).
- ✅ **پروتکل‌ها و قالب پاسخ‌ها**: مطابق مهندسی معکوس (GUI اصلی بدون تغییر کار می‌کند).
- ✅ **الگوریتم‌های رمزنگاری**: عیناً بازپیاده‌سازی و آزموده شده‌اند.
- ✅ **موتورهای واقعی PKG/Image/Archives** (این نسخه — پیاده‌سازی کامل و آزموده):
  - **ZIP**: ساخت/فهرست/استخراج بایت‌به‌بایت (miniz — MIT)
  - **RAR**: فهرست/استخراج RAR 2.9/3.x/5.x (dmc_unrar — RAR4 واقعی آزموده شد)
  - **exFAT**: ساخت ایمیج از پوشه (boot region + FAT + bitmap + upcase + درخت کامل
    UTF-8→UTF-16) + فهرست/استخراج از ایمیج — رفت‌وبرگشت byte-exact + اعتبارسنجی
    مستقل ساختاری (boot checksum، backup، FAT، upcase) سبز
  - **LZ4/ZSTD**: فشرده‌سازی واقعی با کتابخانه‌های رسمی (lz4 1.10.0، zstd 1.5.7) —
    رفت‌وبرگشت byte-exact؛ قالب ظرف مستند ONIXLZP1/ONIXZSP1
  - **PKG/PS5**: بازرسی/فهرست/استخراج/ساخت — FIH (LE) + CNT (BE) + PFS (سوپربلاک v2،
    inodeهای D32، dirent، flat-path-table) + SHA3-256 (وکتورهای FIPS202 EXACT) +
    AES-XTS (منطبق pycryptodome EXACT) + EKPFS/ComputeKeys + سگمنت SI (ZIPSTORED)
  - endpointهای `/api/build`، `/api/unpack`، `/api/xconv`، `/api/fmls`، `/api/fmget?image=`،
    `/api/pkginfo`، `/api/fs/archive/batch`، `/api/lz4runtime` همگی به موتورهای واقعی وصل‌اند
- ✅ **UI نیتیو دسته (VideoOut/Pad)**: صفحه‌ی وضعیت 1920×1080 با SceVideoOut + خواندن
  دسته با ScePad + فونت bitmap تعبیه‌شده و پشتیبانی stb_truetype — کلید OPTIONS/CIRCLE
  صفحه را می‌بندد و سرور به کار ادامه می‌دهد (src/ui/native_ui.c)
- 🟡 **مرزهای صادقانه** (فهرست کامل جامانده‌های اثبات‌شده در ممیزی نهایی ۲۰۲۶-۱۲-۲۴):
  - فرمت اختصاصی **AMPR** اصلی (جادوهای AMPRZPK1/AMPRIDX3/AMPRPAK4/AMPRCRC1/… استخراج و مستند شدند)
    با قالب مستند خودمان (ONIXLZP1/ONIXZSP1) جایگزین شده — ناسازگار با فایل‌های AMPR اصلی.
  - **Oodle 2.8.0** (Kraken/Mermaid/Leviathan — به‌صورت استاتیک در باینری اصلی، همراه با
    پیام‌های «KG: Oodle unavailable - fallback») بازتولید نشده؛ در نتیجه **PFSv3 با بلوک‌های
    فشرده‌ی Kraken** (شواهد رشته‌های «PFSv3 … OodleKraken_Decode_Headerless») خوانده نمی‌شود.
  - **NTFS reader** و **UFS2/FFPKG** اصلی بازتولید نشده‌اند (شواهد رشته‌های NTFS/UFS2/ffpkg در ELF).
  - **mbedtls** در باینری اصلی هست (رشته‌های mbedtls_ssl_* — احتمالاً TLS برای بررسی به‌روزرسانی)؛
    بازسازی ما TLS ندارد (بررسی به‌روزرسانی HTTP ساده است).
  - زنجیره‌ی patch اختصاصی بازتولید نشده (`/api/patch` پیام صادقانه می‌دهد).
  - **UI نیتیو اصلی** کامل‌تر است: ۸ آیکون ۱۶–۳۲ پیکسلی آن از ELF استخراج و در
    `assets/extracted-elf/` ثبت شدند (خودِ UI ما بازنویسی شده و از آن آیکون‌ها استفاده نمی‌کند)؛
    بافرهای ویدیوی اصلی با `sceKernelAllocateDirectMemory/MapDirectMemory` ساخته می‌شوند —
    UI ما از mmap معمولی استفاده می‌کند (عملکرد معادل، سازوکار متفاوت).
  - **مبهم‌سازی رشته‌ها**: در باینری اصلی، رشته‌های پروتکل plaintext هستند؛ الگوریتم
    XOR زنجیره‌ای (0xA3577267) در خودِ اصلی فقط لایه‌ی درونی بلاب GUI است (با دیس‌اسمبلی
    اثبات شد). مبهم‌سازی دو رشته در pair.c بازسازی، لایه‌ی اضافی خودمان است — نه رفتار اصلی.
  - کلیدهای RSA رسمی سونی قابل توزیع نیستند — PKG ساخته‌شده **پروفایل دیباگ** است
    (بایت 0x05 = 0x00) و نصب عملی روی کنسول آزموده نشده؛ ایمیج‌های retail رمز‌شده
    بازرسی/گزارش می‌شوند ولی رمزگشایی‌شان بدون کلید کنسول ممکن نیست.

## 🧪 تأیید صحت

- **۹۲ تست دود واقعی** روی سرور — شامل چرخه‌ی کامل ساخت/فهرست/استخراج PKG، exFAT،
  LZ4، ZSTD و ZIP با مقایسه‌ی byte-exact — همه سبز. گزارش کامل در [VERIFICATION.md](VERIFICATION.md)
- **ممیزی forensic مستقل** (2026-12-24): بلاب GUI در ELF اصلی در آفست 0x779a40 بازتولید و
  BYTE-EXACT تأیید شد (رمزگذاری و رمزگشایی معکوس)؛ کلید/IV مستقیماً از VAهای خود باینری
  (0x555f10 / 0x554e60) خوانده و تأیید شدند؛ آیکون و param.json مخزن BYTE-EXACT داخل ELF
  یافت شدند؛ SHA3-256 و AES-XTS در برابر hashlib/pycryptodome مستقلاً EXACT تأیید شدند؛
  ۴۵۰ درخواست ورودی مخرب/fuzz زیر AddressSanitizer → صفر خطا (یک double-free واقعی در
  مسیر خطای RAR کشف و **رفع** شد)؛ zip-slip و path traversal مسدود.
- اعتبارسنجی مستقل ساختاری PKG و exFAT با پایتون (خواندن خام بایت‌ها بدون کد C خودمان) — سبز.
- ساخت PS5 با **SDK داخل خود پروژه** (`make sdk && make ps5`) آزموده شد: OS/ABI=FreeBSD و
  **هر ۹ NEEDED باینری اصلی** (VideoOut/Pad/UserService/SystemService/AppInstUtil/Ipmi/
  kernel_web/LibcInternal/Net — تطبیق کامل، اثبات‌شده با readelf در ممیزی نهایی).
- هر دو هدف (`make ps5` و `make host`) بدون خطا کامپایل می‌شوند — اما «بدون هشدار» نیست:
  چند هشدار بی‌خطرِ -Wformat-truncation/-Wunused-function در کامپایلرهای جدیدتر دیده می‌شود
  (ممیزی نهایی: ادعای «صفر warning» نسخه‌ی قبلی VERIFICATION.md دقیق نبود و اصلاح شد).
- ELF خروجی: ELF64 PIE x86-64؛ ساخت از zip تمیز **بایت‌به‌بایت تکرارپذیر** است.

## 📂 ساختار

```
onix-hub/
├── .github/workflows/build.yml   ← ساخت خودکار onix-hub.elf در GitHub Actions
├── Makefile                      ← make ps5 | make host | make smoke
├── src/                          ← سورس C بازسازی‌شده (۱۱ فایل + بلاب GUI)
│   ├── main.c                    ← راه‌اندازی (مطابق 0x1c9cd0 اصلی)
│   ├── httpd.c                   ← وب‌سرور با دسترسی مستقیم LAN
│   ├── api.c                     ← روتر کامل API سازگار با GUI اصلی
│   ├── pair.c                    ← endpointهای legacy مربوط به pairing (اختیاری)
│   ├── crypto.c                  ← XOR رشته‌ها + AES-128-CBC (عین اصلی)
│   ├── fm.c                      ← فایل‌منیجر
│   ├── settings.c / notify.c / util.c / platform_ps5.c
│   └── embed_gui_blob.c          ← GUI اصلی، رمز‌شده با کلیدهای اصلی
├── webui/index.html              ← GUI رمزگشایی‌شده‌ی اصلی (2.1MB)
├── assets/ app/                  ← آیکون و param.json اصلی + ۸ آیکون استخراج‌شده‌ی UI در assets/extracted-elf/
└── tools/                        ← embed_gui.py, obf_str.py, smoke_test.sh
```

## 🙏 سپاس و سلب مسئولیت

نرم‌افزار اصلی «ONIX HUB» اثر `abasow` است. این پروژه صرفاً بازسازی آموزشی/
پژوهشی از روی باینری منتشرشده‌ی عمومی است؛ هیچ کد اصلی سونی در آن نیست و با
ps5-payload-sdk متن‌باز ساخته می‌شود. برای جزئیات مهندسی معکوس، مخزن
`onix-hub-v18-reconstructed` را ببینید.


## اتصال مستقیم با IP و پورت (بدون کد تأیید)

در این نسخه، صفحه‌ی درخواست کد Pairing حذف شده و محدودیت احراز هویت از API برداشته شده است.
کافی است IP کنسول و پورت HTTP را در مرورگر وارد کنید:

```text
http://192.168.1.2:9021/
```

IP نمونه است؛ IP واقعی کنسول و پورت واقعی نمایش‌داده‌شده در اعلان را جایگزین کنید.
این حالت فقط برای LAN خصوصی و مورد اعتماد طراحی شده است و **هیچ احراز هویت یا رمزگذاری
شبکه‌ای برای API ندارد**. آن را روی اینترنت، شبکه‌ی عمومی یا شبکه‌ای که دستگاه‌های
ناشناس به آن متصل‌اند منتشر نکنید.
