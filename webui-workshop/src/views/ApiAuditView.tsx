import { useMemo, useState } from "react";
import audit from "../data/api_audit.json";
import { Badge, Card, Mono, Stat, Td, Th } from "../components/ui";

type Row = (typeof audit.endpoints)[number];

const STATUS: Record<string, { label: string; tone: string }> = {
  implemented: { label: "دارای handler واقعی", tone: "bg-emerald-500/10 text-emerald-300 ring-emerald-400/30" },
  stub: { label: "HTTP 501", tone: "bg-rose-500/10 text-rose-300 ring-rose-400/30" },
  mock: { label: "پاسخ ثابت / بازسازی‌نشده", tone: "bg-fuchsia-500/10 text-fuchsia-300 ring-fuchsia-400/30" },
  ui_only: { label: "فقط در UI", tone: "bg-amber-500/10 text-amber-300 ring-amber-400/30" },
};

const ORDER = ["stub", "mock", "ui_only", "implemented"];

export default function ApiAuditView() {
  const [status, setStatus] = useState<string>("all");
  const [q, setQ] = useState("");
  const rows = useMemo<Row[]>(() => {
    const s = q.trim().toLowerCase();
    return audit.endpoints
      .filter((r) => (status === "all" || r.status === status) && (!s || r.path.includes(s)))
      .sort((a, b) => ORDER.indexOf(a.status) - ORDER.indexOf(b.status) || a.path.localeCompare(b.path));
  }, [status, q]);

  const stubRows = audit.endpoints.filter((r) => r.status === "stub" || r.status === "mock");
  const refVisible = audit.reference_visible.filter((e) => e.startsWith("/api/"));

  return (
    <div className="space-y-5">
      <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
        <Stat label="کل مسیرهای /api/*" value={audit.total} hint="استخراج‌شده از src و webui مخزن مقصد" />
        <Stat label="handler واقعی" value={audit.summary.implemented ?? 0} hint="وجود handler در C" />
        <Stat label="HTTP 501" value={audit.summary.stub ?? 0} hint="عملیات واقعاً انجام نمی‌شود" />
        <Stat label="پاسخ ثابت / بازسازی‌نشده" value={audit.summary.mock ?? 0} hint="بدنه‌ی ثابت یا اعلام صریح نبود قابلیت" />
      </div>

      <Card
        title="ممیزی سطح API مخزن مقصد"
        subtitle="هر ردیف از خود کد C استخراج شده است؛ این جدول مبنای بند «اتصال API به عملیات واقعی» در گزارش است."
      >
        <div className="flex flex-wrap items-center gap-2">
          <button
            onClick={() => setStatus("all")}
            className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
              status === "all" ? "bg-white/10 text-slate-100 ring-white/20" : "bg-white/5 text-slate-400 ring-white/10"
            }`}
          >
            همه ({audit.total})
          </button>
          {ORDER.map((s) => (
            <button
              key={s}
              onClick={() => setStatus(s)}
              className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
                status === s ? "bg-white/10 text-slate-100 ring-white/20" : "bg-white/5 text-slate-400 ring-white/10"
              }`}
            >
              {STATUS[s].label} ({audit.endpoints.filter((r) => r.status === s).length})
            </button>
          ))}
          <input
            value={q}
            onChange={(e) => setQ(e.target.value)}
            placeholder="/api/…"
            dir="ltr"
            className="ms-auto w-40 rounded-lg border border-white/10 bg-black/30 px-2.5 py-1 font-mono text-[11.5px] text-slate-200 outline-none placeholder:text-slate-600 focus:border-sky-400/40"
          />
        </div>

        <div className="mt-3 max-h-[540px] overflow-auto rounded-xl border border-white/8">
          <table className="w-full text-right">
            <thead>
              <tr>
                <Th>Endpoint</Th>
                <Th>وضعیت</Th>
                <Th>فایل</Th>
                <Th>توضیح</Th>
                <Th>در UI</Th>
              </tr>
            </thead>
            <tbody>
              {rows.map((r) => (
                <tr key={r.path} className="hover:bg-white/[0.02]">
                  <Td><Mono className="text-slate-100">{r.path}</Mono></Td>
                  <Td>
                    <Badge tone={STATUS[r.status]?.tone ?? ""}>{STATUS[r.status]?.label ?? r.status}</Badge>
                  </Td>
                  <Td><Mono className="text-[11px] text-slate-500">{r.files.join(", ") || "—"}</Mono></Td>
                  <Td><span className="text-[11.5px] text-slate-400">{r.note}</span></Td>
                  <Td>{r.in_ui ? <span className="text-emerald-300">✓</span> : <span className="text-slate-600">—</span>}</Td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </Card>

      <div className="grid gap-5 lg:grid-cols-2">
        <Card
          title={`مسیرهایی که باید به عملیات واقعی وصل شوند (${stubRows.length})`}
          subtitle="فهرست کار مشخص برای ادامه‌ی بازسازی"
        >
          <div className="max-h-72 overflow-auto rounded-xl border border-white/8 bg-black/20 p-3">
            {stubRows.map((r) => (
              <div key={r.path} className="flex items-baseline justify-between gap-3 border-b border-white/5 py-1.5 last:border-0">
                <Mono className="text-slate-200">{r.path}</Mono>
                <Badge tone={STATUS[r.status].tone}>{r.status === "stub" ? "501" : "ثابت"}</Badge>
              </div>
            ))}
          </div>
          <p className="mt-3 text-[11.5px] leading-6 text-slate-500">
            این‌ها همان قابلیت‌هایی هستند که در مرجع v18 وجود دارند (Resume/Pause، Install queue، Patch/Update PKG،
            Auto-update، کاور/کش تصویر) اما در مخزن مقصد فقط پاسخ ثابت یا خطای 501 می‌دهند.
          </p>
        </Card>

        <Card title="مقایسه با مسیرهای قابل‌مشاهده در باینری مرجع" subtitle="فقط مسیرهایی که در رشته‌های ELF دیده می‌شوند">
          <div className="space-y-1.5">
            {refVisible.map((e) => {
              const hit = audit.endpoints.find((r) => r.path === e);
              return (
                <div key={e} className="flex items-center justify-between gap-3 border-b border-white/5 py-1.5 last:border-0">
                  <Mono className="text-slate-200">{e}</Mono>
                  {hit ? (
                    <Badge tone={STATUS[hit.status].tone}>{STATUS[hit.status].label}</Badge>
                  ) : (
                    <Badge tone="bg-zinc-500/10 text-zinc-300 ring-zinc-500/30">در مخزن مقصد نیست</Badge>
                  )}
                </div>
              );
            })}
          </div>
          <p className="mt-3 text-[11.5px] leading-6 text-slate-500">
            بقیه‌ی <span dir="ltr" className="font-mono">/api/</span>های مرجع داخل بلاب رمز‌شده‌ی وب‌GUI هستند و استخراج نشدند؛ پس این جدول
            «پوشش سطح بازسازی‌شده» را می‌سنجد، نه برابری کامل با مرجع.
          </p>
        </Card>
      </div>
    </div>
  );
}
