export interface CheckItem {
  id: string;
  label: string;
  done: boolean;
  note: string;
}

export const ACCEPTANCE: CheckItem[] = [
  {
    id: "artifacts",
    label: "دریافت فایل‌های مرجع و تأیید SHA-256",
    done: true,
    note: "هر دو فایل با HTTP 200 دانلود شدند؛ هش هر دو دقیقاً برابر مقدار اعلام‌شده است (onix-hub.elf: a7d72676…77768، PPSA01959.zip: 5aeb0794…d9d0).",
  },
  {
    id: "elf-deep",
    label: "تحلیل ساختاری ELF (هدر، بخش‌ها، سگمنت‌ها، سیمبل‌ها، Build ID)",
    done: true,
    note: "readelf + پارسر مستقل پایتون: ۲۱ بخش، ۴ سگمنت، ۲۴۰ import، ۷ export، ۹ NEEDED، ۴۶٬۹۴۴ رشته.",
  },
  {
    id: "elf-code",
    label: "دیس‌اسمبلی و بازسازی Pseudocode توابع (Ghidra/IDA/r2)",
    done: false,
    note: "هیچ ابزار decompiler در محیط سندباکس موجود نبود (Ghidra/IDA/radare2 نصب نیستند و نصب آن‌ها در بودجه‌ی این نشست ممکن نشد). تحلیل به سطح strings/سیمبل/ساختار محدود ماند.",
  },
  {
    id: "zip",
    label: "بررسی کامل ZIP و تشخیص نوع واقعی فایل‌ها از امضا",
    done: true,
    note: "۷۷ ورودی، ۷۰٬۴۳۵٬۲۲۹ بایت غیرفشرده؛ ۶ ELF، ۲ کانتینر SCE، ۳ فونت، PNGها، صفر مورد Zip-Slip.",
  },
  {
    id: "capabilities",
    label: "فهرست‌کردن قابلیت‌های v18 با شواهد",
    done: true,
    note: "۲۸ ردیف در جدول مقایسه با شواهد رشته‌ای/کدی؛ اما رابط کاربری اصلی داخل بلاب رمز‌شده است و بدون رمزگشایی، فهرست endpoint‌های کامل مرجع به‌دست نیامد.",
  },
  {
    id: "compare",
    label: "مقایسه‌ی کد UpdatePkg با مرجع و شناسایی Mock/ناقص",
    done: true,
    note: "ممیزی خودکار ۷۹ مسیر /api/*: ۵۳ دارای handler، ۲۰ مسیر HTTP 501، ۶ مسیر پاسخ ثابت/بازسازی‌نشده؛ نبود FFPKG/FFPFS/FFPFSC/Oodle/Patch/History/Install queue در کد C.",
  },
  {
    id: "reconstruct",
    label: "بازسازی منطق اصلی قابلیت‌ها در مخزن UpdatePkg",
    done: false,
    note: "بدون دسترسی نوشتن به GitHub (نه توکن، نه gh CLI؛ git push پاسخ «could not read Username» داد) هیچ commit‌ای روی مخزن مقصد انجام نشد. تغییرات کد C نیز بدون SDK/سخت‌افزار PS5 قابل تأیید نبود.",
  },
  {
    id: "api-real",
    label: "اتصال APIها به عملیات واقعی (حذف پاسخ ثابت)",
    done: false,
    note: "نیازمند تغییر کد C در مخزن مقصد بود؛ انجام نشد. فهرست دقیق مسیرهای Mock/501 برای اصلاح مستند شده است.",
  },
  {
    id: "engines-test",
    label: "ساخت و تست موتورهای موجود پروژه",
    done: true,
    note: "make host موفق؛ tools/smoke_test.sh اجرا شد: PASS=112 FAIL=0 (شامل build PKG، pack/unpack، exfat، pair، settings، CLI).",
  },
  {
    id: "rewrite",
    label: "بازنویسی/تغییر زبان در صورت نیاز",
    done: false,
    note: "زبان مخزن مقصد (C) برای هدف PS5 مناسب است؛ تغییری انجام نشد.",
  },
  {
    id: "build",
    label: "Build واقعی هدف PS5",
    done: false,
    note: "prospero-clang از SDK داخلی مخزن در این محیط قابل استخراج/اجرا نشد. فقط build میزبان (gcc) اجرا شد؛ موفقیت Host Build به معنی موفقیت PS5 Build نیست.",
  },
  {
    id: "tests",
    label: "Unit / Integration / Regression / Differential Tests",
    done: false,
    note: "تست‌های موجود پروژه (۱۱۲ تست دود) اجرا و سبز شد، اما تست واحد ماژولی و تست تفاضلی (مقایسه‌ی خروجی با فایل‌های مرجع) ساخته نشد.",
  },
  {
    id: "gh",
    label: "ثبت تغییرات در GitHub و Release",
    done: false,
    note: "دسترسی نوشتن وجود ندارد؛ نه commit و نه Release. گزارش حاضر برای commit دستی آماده شده است.",
  },
];

export interface LogEntry {
  step: string;
  title: string;
  detail: string;
  result: "ok" | "info" | "fail";
  output?: string[];
}

export const SESSION_LOG: LogEntry[] = [
  {
    step: "01",
    title: "آماده‌سازی محیط و بررسی ابزارها",
    detail: "دسترسی شبکه به github.com برقرار بود. ابزارهای موجود: git, curl, unzip, python3, readelf, objdump, nm, strings, sha256sum. ابزارهای غایب: Ghidra, radare2, IDA, file, xxd.",
    result: "info",
  },
  {
    step: "02",
    title: "دریافت فایل‌های Release v18",
    detail: "دانلود مستقیم از GitHub Releases با کد ۲۰۰ انجام شد.",
    result: "ok",
    output: [
      "onix-hub.elf   12,758,744 bytes",
      "a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768  onix-hub.elf   ✓ مطابق انتظار",
      "PPSA01959.zip  28,051,066 bytes",
      "5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0  PPSA01959.zip  ✓ مطابق انتظار",
    ],
  },
  {
    step: "03",
    title: "تحلیل هدر و ساختار ELF",
    detail: "ELF64، little-endian، x86-64، PIE (DYN)، OS/ABI=FreeBSD، ورودی 0x0، ۴ program header، ۲۱ section header، Build ID 702b67b4f2f1ca696100c90243fb2c8d، ۹ کتابخانه‌ی SCE در NEEDED، ۲۴۰ نماد وارداتی و ۷ نماد صادراتی.",
    result: "ok",
    output: [
      "NEEDED: libSceIpmi libSceAppInstUtil libSceSystemService libSceUserService libSceVideoOut libScePad libkernel_web libSceLibcInternal libSceNet",
      ".text 0x4da67d | .rodata 0x6d07c0 | .bss 0x4ca49c | .rela.dyn 0x1fbf0",
      "compiler fingerprint: %SCE_PROSPERO_SDK_DIR%\\host_tools\\bin\\prospero-llvm-readelf.exe → prospero-clang",
    ],
  },
  {
    step: "04",
    title: "استخراج شواهد قابلیت‌ها از رشته‌ها",
    detail: "۴۶٬۹۴۴ رشته استخراج شد؛ کلیدواژه‌های هر قابلیت شمارش و نمونه‌ها ذخیره شد. موتور مرجع شامل Oodle/Kraken، PlayGo، FFPKG/FFPFS/FFPFSC، exFAT، LZ4/ZSTD، RAR/ZIP، SHA-256/SHA-3، AES-XTS است.",
    result: "ok",
    output: [
      "oodle/kraken: 335 | ffpfs: 400 | playgo: 241 | patch: 256 | build_pkg: 133 | ffpfsc: 126 | lz4: 104",
      "api strings: /api/status /api/system /api/pair /api/shutdown /api/shuH /api/staH + 'api/fs/'",
    ],
  },
  {
    step: "05",
    title: "تلاش برای بازیابی بلاب وب‌GUI",
    detail: "کلید AES در آفست 0x559f10، IV در 0x558e60 و ثابت XOR در 0x1d6155 باینری اصلی وجود دارند. سه استراتژی اسکن (تراز ۱۶ در .rodata، کل فایل تراز ۴، کل فایل تراز ۸ با هر دو ترتیب لایه) هیچ بلوکی که به HTML/JS رمزگشایی شود پیدا نکرد.",
    result: "fail",
    output: [
      "scanned 446,587 offsets (.rodata, 16-aligned) → 0 hits",
      "scanned whole file (4-aligned) → 0 hits",
      "8-aligned, both layer orders → 0 valid plaintext candidates",
    ],
  },
  {
    step: "05b",
    title: "تأیید دیس‌اسمبلی آدرس‌های ادعاشده در مخزن مقصد",
    detail: "با objdump روی باینری اصلی: در VA 0x1c9650 تابعی با معنای «بایت اول = src[0] ^ کلید ^ 0x5A» و سپس حلقه‌ی برداری وجود دارد که دقیقاً با الگوریتم مستندشده در tools/embed_gui.py مخزن مقصد یکی است؛ در VA 0x1d2153 نیز دستور mov $0xa3577267,%r8d وجود دارد. کلید AES در VA 0x555f10 و IV در VA 0x554e60 قرار دارند که با کامنت‌های همان فایل (va 0x555f10 و 0x554e60) مطابقت دارد. یعنی ادعای مهندسی معکوس رمزنگاری در مخزن مقصد برای این آدرس‌ها معتبر است — اما بلاب متناظر پیدا نشد.",
    result: "ok",
    output: [
      "1c9650: movzbl (%rdi),%r8d / xor %dl,%r8b / xor $0x5a,%r8b / mov %r8b,(%rax)",
      "1d2153: mov $0xa3577267,%r8d",
      "AES key bytes @ file 0x559f10 → VA 0x555f10 (مطابق کامنت مخزن مقصد)",
      "AES IV  bytes @ file 0x558e60 → VA 0x554e60 (مطابق کامنت مخزن مقصد)",
      "اسکن بلاب: ۱۶/۸/۴-تراز، هر دو ترتیب لایه، مَجیک‌های HTML/JS/gzip/zstd/xz/lz4/bzip2/ZIP → ۰ نتیجه",
    ],
  },
  {
    step: "06",
    title: "تحلیل ZIP و کانتینرهای تو‌در‌تو",
    detail: "unzip -t بدون خطا. ۷۷ ورودی (۷۰ فایل، ۷ دایرکتوری)، ۷۰٬۴۳۵٬۲۲۹ بایت غیرفشرده، بدون مسیر ناامن. eboot.bin و libc.prx کانتینر SCE هستند (مَجیک 0x1D3D154F و 0xEEF51454) و ELF قابل‌خواندن نیستند. onix-hub.elf داخل ZIP همان هش نسخه‌ی Release را دارد.",
    result: "ok",
    output: [
      "6 ELF: browser-capture, lapy, pkg-installer, rar-extract, relauncher, updater",
      "SCE containers: eboot.bin (42,390,311 B), sce_module/libc.prx (1,284,674 B)",
      "zip-slip audit: [] (هیچ مسیر مطلق یا .. یافت نشد)",
    ],
  },
  {
    step: "07",
    title: "بررسی مخزن مقصد و اجرای واقعی تست‌ها",
    detail: "مخزن UpdatePkg (C، پیلود PS5) کلون شد. نصب pycryptodome لازم بود چون tools/embed_gui.py به آن وابسته است. سپس make host و tools/smoke_test.sh اجرا شد.",
    result: "ok",
    output: [
      "python3 -m pip install pycryptodome → OK",
      "make host → [+] built onix-hub-host (3,343,744 bytes)",
      "bash tools/smoke_test.sh → PASS=112 FAIL=0 → SMOKE TEST OK ✓",
    ],
  },
  {
    step: "08",
    title: "ممیزی شکاف‌ها در کد C مخزن مقصد",
    detail: "ffpkg/ffpfs/ffpfsc/ufs2 در src → ۰ فایل (فقط رشته‌ی UI). ۲۲ مسیر /api/* پاسخ 501 می‌دهند. /api/update پاسخ ثابت برمی‌گرداند. /api/patch و /api/patchmap صریحاً «reconstructed نشده» اعلام می‌کنند. 7z و history در کد وجود ندارند.",
    result: "ok",
    output: [
      "grep -ril ffpkg src → 0 | ffpfs → 0 | ffpfsc → 0 | ufs2 → 0",
      "grep -c 501 src/api.c → 5 محل، شامل ۲۰+ مسیر",
      "src/api.c:385 {\"ok\":true,\"new\":false}  ← پاسخ ثابت",
    ],
  },
  {
    step: "08b",
    title: "کشف منابع رسمی به‌روزرسانی در باینری",
    detail: "سه نشانی در رشته‌های ELF اصلی وجود دارد: فید update.json روی raw.githubusercontent، متادیتای Releases API گیت‌هاب، و نشانی دانلود مستقیم onix-hub.elf. فایل update.json مخزن مرجع (version=18) همان sha256 تأییدشده‌ی فایل Release را دارد و در یادداشت نسخه می‌گوید v18 گزینه‌ی Oodle SDK را اضافه کرده و خروجی «byte-for-byte identical» با SDK رسمی Oodle است.",
    result: "ok",
    output: [
      "https://raw.githubusercontent.com/abasow/onix-hub/main/update.json",
      "https://api.github.com/repos/abasow/onix-hub/releases/latest",
      "https://github.com/abasow/onix-hub/releases/latest/download/onix-hub.elf",
      "update.json: version=18, sha256=a7d72676…77768, size=12.2",
    ],
  },
  {
    step: "09",
    title: "تلاش برای ثبت تغییرات در GitHub",
    detail: "git push --dry-run با GIT_TERMINAL_PROMPT=0 اجرا شد؛ نه توکن/credential در محیط بود و نه gh CLI نصب است. بنابراین هیچ commit‌ای به مخزن مقصد اضافه نشد.",
    result: "fail",
    output: ["fatal: could not read Username for 'https://github.com': terminal prompts disabled"],
  },
];
