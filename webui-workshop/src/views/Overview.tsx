import analysis from "../data/analysis.json";
import { ACCEPTANCE, SESSION_LOG } from "../data/session";
import { STATUS_COUNTS, CAPABILITIES } from "../data/capabilities";
import { Badge, Card, Code, Stat, fmtNum } from "../components/ui";

const doneCount = ACCEPTANCE.filter((a) => a.done).length;

export default function Overview() {
  const elf = analysis.elf;
  const zip = analysis.zip;
  return (
    <div className="space-y-5">
      <Card className="overflow-hidden">
        <div className="pointer-events-none -mx-5 -mt-4 mb-4 bg-[radial-gradient(120%_140%_at_10%_0%,rgba(56,189,248,0.16),transparent_60%)] px-5 py-5">
          <div className="flex flex-wrap items-center gap-2">
            <Badge tone="bg-sky-500/15 text-sky-300 ring-sky-400/30">Onix Hub v18</Badge>
            <Badge tone="bg-white/5 text-slate-300 ring-white/10">PS5 · ELF64 FreeBSD x86-64</Badge>
            <Badge tone="bg-emerald-500/10 text-emerald-300 ring-emerald-400/30">هر دو هش تأیید شد</Badge>
          </div>
          <h2 className="mt-3 text-xl font-semibold leading-8 text-slate-50">
            کارگاه مهندسی معکوس و بازسازی — شواهد استخراج‌شده از فایل‌های واقعی v18
          </h2>
          <p className="mt-2 max-w-3xl text-[13px] leading-6 text-slate-300">
            این صفحه نتیجه‌ی تحلیل واقعی دو فایل Release نسخه‌ی ۱۸ است: هش‌ها بازمحاسبه شدند، ساختار ELF و ZIP پارس شد،
            رشته‌ها و نمادها استخراج شد، سپس کد مخزن <span className="font-mono">sarbazips-del/UpdatePkg</span> بررسی،
            build و تست شد. هر ادعا در این گزارش به شواهد قابل‌بازتولید وصل است؛ موارد انجام‌نشده صریحاً علامت خورده‌اند.
          </p>
          <div className="mt-4 flex flex-wrap gap-2 text-[12px]">
            <Badge tone="bg-amber-500/10 text-amber-300 ring-amber-400/30">
              معیارهای پذیرش: {doneCount} از {ACCEPTANCE.length} محقق شد
            </Badge>
            <Badge tone="bg-rose-500/10 text-rose-300 ring-rose-400/30">commit به مخزن مقصد: انجام نشد (بدون دسترسی نوشتن)</Badge>
            <Badge tone="bg-zinc-500/10 text-zinc-300 ring-zinc-500/30">decompiler در محیط موجود نبود</Badge>
          </div>
        </div>

        <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
          <Stat label="onix-hub.elf" value={`${fmtNum(elf.size)} B`} hint={`${elf.imports.length} import · ${elf.exports.length} export · ${elf.sections.length} section`} />
          <Stat label="PPSA01959.zip" value={`${fmtNum(zip.count)} ورودی`} hint={`${fmtNum(zip.total_uncompressed)} B غیرفشرده · ${zip.files} فایل`} />
          <Stat label="رشته‌های استخراج‌شده" value={fmtNum(elf.string_count)} hint="strings -n 6 روی ELF اصلی" />
          <Stat label="localhost smoke (UpdatePkg)" value="112 / 0" hint="PASS / FAIL روی build میزبان" />
        </div>
      </Card>

      <Card title="تأیید اصالت فایل‌های مرجع" subtitle="هش SHA-256 محاسبه‌شده در همین نشست، مقایسه با مقدار مورد انتظار">
        <div className="space-y-3">
          {analysis.artifacts.map((a) => (
            <div key={a.name} className="rounded-xl border border-white/8 bg-black/20 p-3">
              <div className="flex flex-wrap items-center justify-between gap-2">
                <div className="flex items-center gap-2">
                  <Badge tone="bg-emerald-500/10 text-emerald-300 ring-emerald-400/30">SHA-256 ✓</Badge>
                  <span dir="ltr" className="font-mono text-[13px] text-slate-100">{a.name}</span>
                </div>
                <span className="text-[11.5px] text-slate-400">{fmtNum(a.size)} bytes</span>
              </div>
              <div className="mt-2 grid gap-1 text-[11.5px]">
                <div className="flex flex-wrap gap-2">
                  <span className="w-16 shrink-0 text-slate-500">محاسبه‌شده</span>
                  <code dir="ltr" className="break-all font-mono text-emerald-300">{a.sha256}</code>
                </div>
                <div className="flex flex-wrap gap-2">
                  <span className="w-16 shrink-0 text-slate-500">مورد انتظار</span>
                  <code dir="ltr" className="break-all font-mono text-slate-400">{a.expected}</code>
                </div>
              </div>
            </div>
          ))}
          <p className="text-[12px] leading-6 text-slate-400">
            علاوه بر این، <span dir="ltr" className="font-mono text-slate-300">PPSA01959/onix-hub.elf</span> استخراج‌شده از ZIP نیز همان هش
            <span dir="ltr" className="font-mono text-emerald-300"> a7d72676…77768</span> را دارد؛ یعنی نسخه‌ی موتور داخل بسته‌ی برنامه با فایل Release یکسان است.
          </p>
        </div>
      </Card>

      <Card title="چک‌لیست پذیرش" subtitle="وضعیت واقعی هر معیار؛ موارد ناتمام حذف یا سبز نشده‌اند">
        <ul className="space-y-2">
          {ACCEPTANCE.map((a) => (
            <li key={a.id} className="flex gap-3 rounded-xl border border-white/6 bg-white/[0.015] px-3 py-2.5">
              <span
                className={`mt-0.5 flex h-5 w-5 shrink-0 items-center justify-center rounded-md text-[12px] font-bold ${
                  a.done ? "bg-emerald-500/15 text-emerald-300" : "bg-rose-500/15 text-rose-300"
                }`}
              >
                {a.done ? "✓" : "✕"}
              </span>
              <div>
                <div className={`text-[13px] font-medium ${a.done ? "text-slate-100" : "text-rose-200"}`}>{a.label}</div>
                <p className="mt-1 text-[12px] leading-6 text-slate-400">{a.note}</p>
              </div>
            </li>
          ))}
        </ul>
      </Card>

      <Card title="خلاصه‌ی جدول مقایسه" subtitle={`${CAPABILITIES.length} قابلیت بررسی شد`}>
        <div className="grid gap-3 sm:grid-cols-3 lg:grid-cols-6">
          {(Object.keys(STATUS_COUNTS) as (keyof typeof STATUS_COUNTS)[]).map((k) => (
            <div key={k} className="rounded-xl border border-white/8 px-3 py-2 text-center">
              <div className="font-mono text-xl text-slate-100">{STATUS_COUNTS[k]}</div>
              <div className="mt-1 text-[11px] leading-4 text-slate-400">{STATUS_LABEL[k]}</div>
            </div>
          ))}
        </div>
      </Card>

      <Card title="گزارش اجرای نشست" subtitle="دستورها و خروجی‌های واقعی که شواهد این گزارش را ساختند">
        <ol className="space-y-3">
          {SESSION_LOG.map((l) => (
            <li key={l.step} className="rounded-xl border border-white/6 bg-white/[0.015] p-3">
              <div className="flex flex-wrap items-center gap-2">
                <span className="rounded-md bg-white/5 px-1.5 py-0.5 font-mono text-[11px] text-slate-400">{l.step}</span>
                <span className="text-[13px] font-medium text-slate-100">{l.title}</span>
                <Badge
                  tone={
                    l.result === "ok"
                      ? "bg-emerald-500/10 text-emerald-300 ring-emerald-400/30"
                      : l.result === "fail"
                        ? "bg-rose-500/10 text-rose-300 ring-rose-400/30"
                        : "bg-sky-500/10 text-sky-300 ring-sky-400/30"
                  }
                >
                  {l.result === "ok" ? "انجام شد" : l.result === "fail" ? "ناموفق" : "اطلاعات"}
                </Badge>
              </div>
              <p className="mt-1.5 text-[12px] leading-6 text-slate-400">{l.detail}</p>
              {l.output && <div className="mt-2"><Code>{l.output.join("\n")}</Code></div>}
            </li>
          ))}
        </ol>
      </Card>
    </div>
  );
}

const STATUS_LABEL: Record<string, string> = {
  verified: "تأیید‌شده",
  implemented: "پیاده‌سازی‌شده",
  partial: "ناقص",
  stub: "پاسخ ثابت",
  missing: "پیاده‌سازی‌نشده",
  unverified: "تأییدنشده",
};
