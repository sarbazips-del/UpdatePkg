import { useState } from "react";
import Overview from "./views/Overview";
import ElfView from "./views/ElfView";
import ZipView from "./views/ZipView";
import CapabilitiesView from "./views/CapabilitiesView";
import ApiAuditView from "./views/ApiAuditView";
import AnalyzerView from "./views/AnalyzerView";
import ReportView from "./views/ReportView";

type TabId = "overview" | "elf" | "zip" | "caps" | "api" | "live" | "report";

const TABS: { id: TabId; label: string; hint: string; icon: string }[] = [
  { id: "overview", label: "نمای کلی", hint: "وضعیت مأموریت و شواهد", icon: "◎" },
  { id: "elf", label: "تحلیل ELF", hint: "ساختار، نمادها، رشته‌ها", icon: "⌗" },
  { id: "zip", label: "تحلیل ZIP", hint: "۷۷ ورودی و ELFهای تو‌در‌تو", icon: "▤" },
  { id: "caps", label: "مقایسه", hint: "v18 در برابر UpdatePkg", icon: "⇄" },
  { id: "api", label: "ممیزی API", hint: "۷۹ مسیر: واقعی / ۵۰۱ / Mock", icon: "⇉" },
  { id: "live", label: "تحلیل زنده", hint: "فایل خودت را بده", icon: "▶" },
  { id: "report", label: "گزارش نهایی", hint: "REVERSE_ENGINEERING_REPORT.md", icon: "✎" },
];

export default function App() {
  const [tab, setTab] = useState<TabId>("overview");

  return (
    <div className="min-h-screen bg-[#060a12] text-slate-200 selection:bg-sky-500/30">
      <div className="pointer-events-none fixed inset-0 -z-10 bg-[radial-gradient(80%_60%_at_50%_-10%,rgba(56,189,248,0.12),transparent_70%)]" />
      <header className="sticky top-0 z-30 border-b border-white/8 bg-[#060a12]/85 backdrop-blur">
        <div className="mx-auto flex max-w-7xl flex-wrap items-center justify-between gap-3 px-4 py-3 sm:px-6">
          <div className="flex items-center gap-3">
            <div className="flex h-9 w-9 items-center justify-center rounded-xl bg-gradient-to-br from-sky-400 to-blue-700 font-mono text-[13px] font-bold text-white shadow-lg shadow-sky-900/40">
              OX
            </div>
            <div>
              <div className="text-[13.5px] font-semibold leading-5 text-slate-50">کارگاه مهندسی معکوس Onix Hub</div>
              <div className="font-mono text-[10.5px] text-slate-500">v18 · PPSA01959 · target: sarbazips-del/UpdatePkg</div>
            </div>
          </div>
          <div className="flex items-center gap-2 text-[11px]">
            <span className="inline-flex items-center gap-1.5 rounded-full bg-emerald-500/10 px-2.5 py-1 text-emerald-300 ring-1 ring-inset ring-emerald-400/25">
              <span className="h-1.5 w-1.5 rounded-full bg-emerald-400" />
              هش مرجع‌ها تأیید شد
            </span>
            <span className="hidden items-center gap-1.5 rounded-full bg-white/5 px-2.5 py-1 text-slate-400 ring-1 ring-inset ring-white/10 sm:inline-flex">
              داده‌ها از باینری واقعی، نه نمونه‌ی ساختگی
            </span>
          </div>
        </div>
      </header>

      <div className="mx-auto flex max-w-7xl flex-col gap-5 px-4 py-5 sm:px-6 lg:flex-row">
        <nav className="lg:sticky lg:top-[70px] lg:h-fit lg:w-60 lg:shrink-0">
          <div className="flex gap-2 overflow-x-auto pb-1 lg:flex-col lg:overflow-visible lg:pb-0">
            {TABS.map((t) => {
              const active = tab === t.id;
              return (
                <button
                  key={t.id}
                  onClick={() => setTab(t.id)}
                  className={`group flex shrink-0 items-start gap-2.5 rounded-xl border px-3 py-2.5 text-right transition lg:w-full ${
                    active
                      ? "border-sky-400/30 bg-sky-500/10"
                      : "border-white/8 bg-white/[0.02] hover:border-white/15 hover:bg-white/[0.04]"
                  }`}
                >
                  <span className={`mt-0.5 font-mono text-[12px] ${active ? "text-sky-300" : "text-slate-500"}`}>{t.icon}</span>
                  <span>
                    <span className={`block text-[12.5px] font-medium leading-5 ${active ? "text-sky-100" : "text-slate-300"}`}>{t.label}</span>
                    <span className="mt-0.5 block whitespace-nowrap text-[10.5px] text-slate-500 lg:whitespace-normal">{t.hint}</span>
                  </span>
                </button>
              );
            })}
          </div>
          <div className="mt-4 hidden rounded-xl border border-white/8 bg-white/[0.02] p-3 lg:block">
            <div className="text-[11px] font-medium text-slate-300">وضعیت مأموریت</div>
            <p className="mt-1.5 text-[11px] leading-5 text-slate-500">
              تحلیل و مقایسه انجام شد؛ بازسازی کد در مخزن مقصد و تست PS5 انجام <span className="text-rose-300">نشد</span>. جزئیات در تب «نمای کلی».
            </p>
          </div>
        </nav>

        <main className="min-w-0 flex-1 pb-10">
          {tab === "overview" && <Overview />}
          {tab === "elf" && <ElfView />}
          {tab === "zip" && <ZipView />}
          {tab === "caps" && <CapabilitiesView />}
          {tab === "api" && <ApiAuditView />}
          {tab === "live" && <AnalyzerView />}
          {tab === "report" && <ReportView />}
        </main>
      </div>

      <footer className="border-t border-white/8 px-4 py-5 text-center text-[11px] leading-6 text-slate-600 sm:px-6">
        Onix Hub v18 reverse-engineering workbench · تمام اعداد این صفحه از پارس فایل‌های Release استخراج شده‌اند
        <span className="mx-2 text-slate-700">|</span>
        هیچ قابلیت تأییدنشده‌ای «تکمیل‌شده» علامت نخورده است
      </footer>
    </div>
  );
}
