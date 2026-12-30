import analysis from "../data/analysis.json";
import { Badge, Card, Code, Mono } from "../components/ui";

function H({ n, children }: { n: number; children: string }) {
  return (
    <h3 className="mt-1 flex items-center gap-2 text-[14px] font-semibold text-slate-100">
      <span className="rounded-md bg-sky-500/10 px-1.5 py-0.5 font-mono text-[11px] text-sky-300">{n}</span>
      {children}
    </h3>
  );
}

function P({ children }: { children: React.ReactNode }) {
  return <p className="text-[12.5px] leading-7 text-slate-300">{children}</p>;
}

export default function ReportView() {
  const elf = analysis.elf;
  return (
    <div className="space-y-5">
      <Card title="REVERSE_ENGINEERING_REPORT.md" subtitle="متن گزارش نهایی؛ همین فایل در ریشه‌ی پروژه هم قرار دارد و آماده‌ی commit به مخزن مقصد است">
        <div className="flex flex-wrap gap-2">
          <Badge tone="bg-emerald-500/10 text-emerald-300 ring-emerald-400/30">هش‌ها تأیید شد</Badge>
          <Badge tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">تحلیل ELF/ZIP انجام شد</Badge>
          <Badge tone="bg-rose-500/10 text-rose-300 ring-rose-400/30">بازسازی/commit انجام نشد</Badge>
        </div>
      </Card>

      <Card>
        <div className="space-y-4">
          <H n={1}>خلاصه‌ی پروژه</H>
          <P>
            مأموریت، مهندسی معکوس Onix Hub v18 (یک پیلود/برنامه‌ی PS5 با موتور پردازش PKG و image) و بازسازی قابلیت‌های آن در مخزن
            <Mono> sarbazips-del/UpdatePkg</Mono> بود. در این نشست، ابتدا اصالت هر دو فایل مرجع تأیید شد، سپس ساختار ELF و ZIP به‌طور واقعی پارس شد و
            رشته‌ها، نمادها، مسیرها و نشانه‌های قابلیت‌ها استخراج شد. در ادامه، مخزن مقصد کلون، build و تست شد و شکاف‌ها با شواهد کد فهرست شد.
            در پایان، یک کارگاه تحلیل زنده در همین صفحه ساخته شد که همان خط لوله‌ی تحلیل را روی هر فایل دلخواه در مرورگر اجرا می‌کند.
          </P>
          <P>
            <span className="text-amber-300">مأموریت تکمیل نشد</span> و این گزارش هم چیزی را پنهان نمی‌کند: بخش «بازسازی کد در مخزن مقصد» به دلیل
            نداشتن دسترسی نوشتن به GitHub و نبود SDK/سخت‌افزار PS5 برای تأیید، انجام نشد. هیچ commit، Workflow یا Release جدیدی ساخته نشد.
          </P>

          <H n={2}>مشخصات فایل‌های مرجع</H>
          <div className="overflow-hidden rounded-xl border border-white/8">
            <table className="w-full text-right">
              <thead className="bg-white/[0.03] text-[11px] text-slate-400">
                <tr>
                  <th className="px-3 py-2">فایل</th>
                  <th className="px-3 py-2">حجم</th>
                  <th className="px-3 py-2">SHA-256</th>
                  <th className="px-3 py-2">تأیید</th>
                </tr>
              </thead>
              <tbody>
                {analysis.artifacts.map((a) => (
                  <tr key={a.name} className="border-t border-white/5">
                    <td className="px-3 py-2"><Mono>{a.name}</Mono></td>
                    <td className="px-3 py-2"><Mono>{a.size.toLocaleString("en-US")}</Mono></td>
                    <td className="px-3 py-2"><Mono className="break-all text-[11px] text-slate-400">{a.sha256}</Mono></td>
                    <td className="px-3 py-2"><Badge tone="bg-emerald-500/10 text-emerald-300 ring-emerald-400/30">مطابق</Badge></td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>

          <H n={3}>نتایج تحلیل ELF</H>
          <P>
            <Mono>ELF64</Mono>، little-endian، <Mono>x86-64</Mono>، نوع <Mono>DYN (PIE)</Mono>، <Mono>OS/ABI = FreeBSD</Mono>،
            <Mono> e_entry = 0x0</Mono>، ۴ program header، ۲۱ section header، Build ID
            <Mono> 702b67b4f2f1ca696100c90243fb2c8d</Mono>. اندازه‌ی بخش‌ها: <Mono>.text 0x4da67d</Mono>،
            <Mono> .rodata 0x6d07c0</Mono>، <Mono>.bss 0x4ca49c</Mono>، <Mono>.rela.dyn 0x1fbf0</Mono>. تعداد importها {elf.imports.length}،
            exportها {elf.exports.length} و رشته‌های استخراج‌شده {elf.string_count.toLocaleString("en-US")} است.
          </P>
          <P>
            وابستگی‌ها: {elf.needed.join("، ")}. اثر انگشت کامپایلر <Mono>prospero-clang</Mono> از SDK رسمی PS5 است (رشته‌ی
            <Mono> %SCE_PROSPERO_SDK_DIR%\host_tools\bin\prospero-llvm-readelf.exe</Mono> و <Mono>libclang_rt.profile-x86_64</Mono>).
          </P>
          <P>
            شواهد قابلیت‌ها: Oodle/Kraken (۳۳۵ برخورد شامل <Mono>OodleLZ_Compressor_*</Mono> و
            <Mono> OodleCore_Plugins_SetJobSystem</Mono>)، FFPFS (۴۰۰)، PlayGo (۲۴۱)، Patch (۲۵۶)، Build/PKG (۱۳۳)،
            FFPFSC (۱۲۶)، LZ4 (۱۰۴)، Convert (۷۳)، Unpack (۶۴)، ZSTD (۶۱)، exFAT (۵۹)، Game info (۷۴)، Theme (۴۶)،
            Pairing (۳۹)، FFPKG (۳۸)، AES-XTS (۲۱). این شمارش‌ها در تب «تحلیل ELF» و با جزئیات نمونه‌ها آمده است.
          </P>
          <P>
            محدودیت مهم: هیچ decompiler‌ای (Ghidra/IDA/radare2) در محیط موجود نبود؛ بنابراین Function Discovery، CFG، Call Graph و
            بازسازی Pseudocode انجام نشد و تحلیل در سطح ساختار/سیمبل/رشته ماند. همچنین <Mono>strings</Mono> نشان داد رابط کاربری وب
            به‌صورت رمز‌شده در باینری است؛ کلید و IV و ثابت XOR در فایل موجودند (به‌ترتیب در آفست‌های <Mono>0x559f10</Mono>،
            <Mono> 0x558e60</Mono>، <Mono>0x1d6155</Mono>) اما با سه استراتژی اسکن، بلوک رمز‌شده‌ای که با آن طرح به HTML/JS تبدیل شود پیدا نشد.
          </P>

          <H n={4}>نتایج تحلیل ZIP</H>
          <P>
            آرشیو <Mono>PPSA01959.zip</Mono> شامل {analysis.zip.count} ورودی ({analysis.zip.files} فایل، {analysis.zip.dirs} دایرکتوری) با
            مجموع {analysis.zip.total_uncompressed.toLocaleString("en-US")} بایت غیرفشرده است. <Mono>unzip -t</Mono> بدون خطا بود و
            هیچ مسیر مطلق یا <Mono>..</Mono> (Zip-Slip) یافت نشد. نوع فایل‌ها از امضای باینری تشخیص داده شد:
          </P>
          <Code>{`ELF (6)                onix-hub.elf, updater.elf, relauncher.elf, pkg-installer.elf,
                       rar-extract.elf (5.99 MB), lapy.elf, browser-capture.elf
SCE containers (2)     eboot.bin (42.39 MB, magic 0x1D3D154F), sce_module/libc.prx (0xEEF51454)
Fonts (3)              NotoSansArabic-Regular.ttf, NotoSansJP-Regular.otf, NotoSansSC-Regular.otf
Images (3)             sce_sys/icon0.png, pic0.png, pic1.png
Metadata               sce_sys/param.json, lapy-manifest.json, notices/* (30+ licenses)`}</Code>
          <P>
            <Mono>onix-hub.elf</Mono> داخل ZIP همان هش نسخه‌ی Release را دارد. <Mono>eboot.bin</Mono> و <Mono>libc.prx</Mono> کانتینر SCE
            هستند و با <Mono>readelf</Mono> قابل خواندن نیستند؛ رمزگشایی آن‌ها نیازمند کلید SCE است و انجام نشد.
          </P>

          <H n={5}>فهرست قابلیت‌های نسخه‌ی v18</H>
          <P>
            از README رسمی + شواهد باینری: Build به PKG (Kraken)، FFPKG (UFS2)، exFAT، FFPFS، FFPFSC، LZ4/ZSTD packs؛ Unpack؛ Converter؛
            Patch/Update روی image و PKG؛ ساخت Update PKG با نسخه‌گذاری خودکار/دستی؛ File manager؛ Image manager؛ کارت اطلاعات بازی؛
            Install queue؛ Resume/Pause؛ History؛ Theme/Settings؛ Auto-update؛ ۱۲ زبان؛ کد Pairing؛ رابط Native با دسته و رابط وب.
          </P>

          <H n={6}>جدول مقایسه‌ی مرجع و UpdatePkg</H>
          <P>
            در تب «مقایسه» ۲۸ ردیف با وضعیت و شواهد آمده است. خلاصه‌ی اندازه‌گیری‌شده: ۶ مورد دارای کد واقعی با تست میزبان (نویسنده‌ی PKG، pack‌های LZ4/ZSTD، exFAT، File manager، Settings، Pairing و رمزنگاری)، ۷ مورد ناقص، ۱ مورد پاسخ ثابت (Auto-update)، ۱۰ مورد پیاده‌سازی‌نشده (FFPKG، FFPFS، FFPFSC، Oodle/Kraken، Patch، Update PKG، Install queue، Resume، History، ELFهای کمکی و بسته‌ی PPSA01959) و ۴ مورد تأییدنشده (سطح API، وب‌GUI، رابط Native، build هدف PS5). ممیزی خودکار API در تب «ممیزی API»: از ۷۹ مسیر، ۵۳ مسیر handler دارد، ۲۰ مسیر HTTP 501 می‌دهد و ۶ مسیر پاسخ ثابت یا اعلام «بازسازی‌نشده» است.
          </P>

          <H n={7}>قابلیت‌های بازسازی‌شده در این نشست</H>
          <P>
            در این نشست کد C مخزن مقصد تغییر نکرد. آنچه ساخته و اجرا شد: خط لوله‌ی استخراج شواهد (<Mono>tools/re_analysis.py</Mono>)،
            کارگاه تحلیل زنده در مرورگر (پارسر ELF، پارسر ZIP شامل ZIP64، استخراج رشته و Endpoint، SHA-256 مستقل جاوااسکریپت) و
            همین گزارش. هر سه روی داده‌های واقعی اجرا شده‌اند.
          </P>

          <H n={8}>فایل‌های اضافه‌شده</H>
          <Code>{`tools/re_analysis.py        استخراج شواهد از فایل‌های مرجع → src/data/analysis.json
src/lib/binary.ts           پارسر ELF/ZIP/رشته + SHA-256 در مرورگر
src/data/capabilities.ts    جدول مقایسه‌ی ۲۹ قابلیت با شواهد
src/data/session.ts         چک‌لیست پذیرش + گزارش اجرای نشست
src/views/*.tsx             نمای تحلیل ELF، ZIP، مقایسه، تحلیل زنده، گزارش
REVERSE_ENGINEERING_REPORT.md  همین گزارش (برای commit به مخزن مقصد)`}</Code>
          <P>هیچ فایلی از مخزن مقصد حذف یا اصلاح نشد؛ فقط clone و build محلی انجام شد.</P>

          <H n={9}>زبان‌های برنامه‌نویسی</H>
          <P>
            مخزن مقصد: C (gnu11) با Makefile؛ مخزن مرجع: C/C++ کامپایل‌شده با prospero-clang (PS5 SDK) به‌همراه وابستگی‌های
            C/C++ (Oodle، libarchive، OpenSSL، curl، unRAR، QuickJS، ps5-react). ابزار این نشست: Python برای تحلیل، TypeScript/React
            برای کارگاه تحلیل. هیچ تغییر زبانی در مخزن مقصد انجام نشد، چون C برای هدف PS5 مناسب است.
          </P>

          <H n={10}>تغییرات معماری</H>
          <P>انجام نشد. پیشنهاد مشخص برای ادامه: افزودن لایه‌ی «image container» با پنج درایور (PKG/exFAT/FFPKG/FFPFS/FFPFSC) پشت یک ABI واحد، و یک لایه‌ی job/cancel واقعی تا endpointهای 501 به عملیات واقعی وصل شوند.</P>

          <H n={11}>نتایج Build</H>
          <Code>{`python3 -m pip install pycryptodome      → OK (tools/embed_gui.py به آن نیاز دارد)
make host                               → [+] built onix-hub-host (3,343,744 bytes)   موفق
make ps5                                → اجرا نشد (prospero-clang / SDK در این محیط در دسترس نبود)`}</Code>
          <P>موفقیت build میزبان به معنی موفقیت build هدف PS5 نیست و به‌عنوان چنین چیزی گزارش نمی‌شود.</P>

          <H n={12}>نتایج تست‌ها</H>
          <Code>{`bash tools/smoke_test.sh
  … ۱۱۲ تست روی سرور واقعی، شامل build/unpack/convert/pack، exfat، pair، settings، CLI
  PASS=112 FAIL=0
  SMOKE TEST OK ✓`}</Code>
          <P>
            علاوه بر آن، تست‌های موتور تحلیل همین صفحه هم اجرا شد: ۲۱ بررسی روی ELF/ZIP/هش/رشته (ENGINE VERIFY OK)، ۸ بررسی روی بازگشایی ورودی‌های فشرده‌ی ZIP و تشخیص ELF/SCE (ZIP VERIFY OK) و رندر همه‌ی ۷ نما (SSR RENDER OK). تست‌های واحد ماژولی مستقل، Regression و Differential روی خروجی موتورهای C ساخته نشدند؛ تست‌های موجود رفتار میزبان را می‌سنجند و جای تست PS5 را نمی‌گیرند.
          </P>

          <H n={13}>مقایسه‌ی خروجی‌ها (Differential)</H>
          <P>
            مقایسه‌ی بیت‌به‌بیت خروجی موتور بازسازی‌شده با مرجع انجام نشد، چون مرجع فقط روی PS5 (با Oodle و کلیدهای SCE) اجرا می‌شود.
            آنچه انجام شد: مقایسه‌ی ساختاری (ELF/فرمت‌ها)، مقایسه‌ی سطح API و شمارش نشانه‌های قابلیت. تب «تحلیل زنده» همین مقایسه را
            برای فایل ورودی کاربر با مرجع‌های ذخیره‌شده انجام می‌دهد.
          </P>

          <H n={14}>محدودیت‌های باقی‌مانده</H>
          <P>
            (۱) نبود decompiler برای بازسازی توابع؛ (۲) نبود دسترسی نوشتن به GitHub؛ (۳) نبود SDK/سخت‌افزار PS5 برای build و تست واقعی؛
            (۴) رمزگشایی‌نشدن بلاب GUI و کانتینرهای SCE؛ (۵) نبود Oodle SDK (بدون آن، خروجی Kraken بیت‌به‌بیت قابل تولید نیست)؛
            (۶) نبود کلیدهای patch-chain برای بازسازی Update PKG.
          </P>

          <H n={15}>موارد تأییدنشده</H>
          <P>
            تطابق بایت‌به‌بایت وب‌GUI بازسازی‌شده با باینری اصلی؛ صحت اجرای هر قابلیت روی PS5؛ درستی حدس‌های مربوط به مسیرهای
            <Mono> /api/shuH</Mono> و <Mono>/api/staH</Mono>؛ محتوای eboot.bin و libc.prx. این موارد «تأییدنشده» علامت خورده‌اند، نه «تکمیل‌شده».
          </P>

          <H n={16}>لینک Commitها</H>
          <P>هیچ commit جدیدی در <Mono>sarbazips-del/UpdatePkg</Mono> ثبت نشد (بدون credential؛ خروجی: <Mono>fatal: could not read Username for 'https://github.com'</Mono>).</P>

          <H n={17}>لینک Workflowهای موفق</H>
          <P>Workflowی اجرا نشد. workflow موجود در مخزن (<Mono>.github/workflows/build.yml</Mono>) فقط با push فعال می‌شود و اجرای آن در این محیط ممکن نبود.</P>

          <H n={18}>Release نهایی</H>
          <P>هیچ Releaseای ساخته نشد. طبق معیارهای پذیرش، بدون build موفق PS5 و تست تأییدشده، انتشار Release مجاز نیست.</P>
        </div>
      </Card>
    </div>
  );
}
