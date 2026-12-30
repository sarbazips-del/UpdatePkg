import { useMemo, useState } from "react";
import { CAPABILITIES, GROUPS, STATUS_META, STATUS_COUNTS, type Status } from "../data/capabilities";
import { Badge, Card, Mono } from "../components/ui";

const STATUS_ORDER: Status[] = ["verified", "implemented", "partial", "stub", "missing", "unverified"];

export default function CapabilitiesView() {
  const [group, setGroup] = useState<string>("همه");
  const [status, setStatus] = useState<Status | "all">("all");
  const rows = useMemo(
    () =>
      CAPABILITIES.filter((c) => (group === "همه" || c.group === group) && (status === "all" || c.status === status)),
    [group, status]
  );

  return (
    <div className="space-y-5">
      <Card
        title="جدول مقایسه: Onix Hub v18 در برابر UpdatePkg"
        subtitle="وضعیت هر قابلیت فقط بر پایه‌ی شواهد کد/رشته/تست تعیین شده است؛ ادعای README مخزن مقصد ملاک نبوده."
      >
        <div className="flex flex-wrap items-center gap-2">
          <span className="text-[11.5px] text-slate-500">گروه:</span>
          {["همه", ...GROUPS].map((g) => (
            <button
              key={g}
              onClick={() => setGroup(g)}
              className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
                group === g ? "bg-sky-500/15 text-sky-300 ring-sky-400/40" : "bg-white/5 text-slate-400 ring-white/10 hover:text-slate-200"
              }`}
            >
              {g}
            </button>
          ))}
        </div>
        <div className="mt-2.5 flex flex-wrap items-center gap-2">
          <span className="text-[11.5px] text-slate-500">وضعیت:</span>
          <button
            onClick={() => setStatus("all")}
            className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
              status === "all" ? "bg-white/10 text-slate-100 ring-white/20" : "bg-white/5 text-slate-400 ring-white/10"
            }`}
          >
            همه ({CAPABILITIES.length})
          </button>
          {STATUS_ORDER.map((s) => (
            <button
              key={s}
              onClick={() => setStatus(s)}
              className={`flex items-center gap-1.5 rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
                status === s ? "bg-white/10 text-slate-100 ring-white/20" : "bg-white/5 text-slate-400 ring-white/10"
              }`}
            >
              <span className={`h-1.5 w-1.5 rounded-full ${STATUS_META[s].dot}`} />
              {STATUS_META[s].label} ({STATUS_COUNTS[s]})
            </button>
          ))}
        </div>
      </Card>

      <div className="space-y-3">
        {rows.map((c) => {
          const meta = STATUS_META[c.status];
          return (
            <article key={c.id} className="rounded-2xl border border-white/8 bg-white/[0.025] p-4">
              <div className="flex flex-wrap items-start justify-between gap-3">
                <div className="flex items-start gap-2.5">
                  <span className={`mt-1.5 h-2 w-2 shrink-0 rounded-full ${meta.dot}`} />
                  <div>
                    <h3 className="text-[14px] font-semibold leading-6 text-slate-100">{c.title}</h3>
                    <div className="mt-0.5 text-[11px] text-slate-500">{c.group}</div>
                  </div>
                </div>
                <Badge tone={meta.tone}>{meta.label}</Badge>
              </div>

              <div className="mt-3 grid gap-3 lg:grid-cols-2">
                <div className="rounded-xl border border-white/6 bg-black/20 p-3">
                  <div className="mb-1.5 flex items-center gap-2">
                    <Badge tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">مرجع v18</Badge>
                  </div>
                  <p className="text-[12px] leading-6 text-slate-300">{c.v18}</p>
                </div>
                <div className="rounded-xl border border-white/6 bg-black/20 p-3">
                  <div className="mb-1.5 flex items-center gap-2">
                    <Badge tone="bg-violet-500/10 text-violet-300 ring-violet-400/30">UpdatePkg</Badge>
                  </div>
                  <p className="text-[12px] leading-6 text-slate-300">{c.updatePkg}</p>
                </div>
              </div>

              <details className="mt-2.5 rounded-xl border border-white/6 bg-white/[0.015] px-3 py-2">
                <summary className="cursor-pointer text-[12px] text-slate-400 outline-none select-none">
                  شواهد ({c.evidence.length})
                </summary>
                <ul className="mt-2 space-y-1.5">
                  {c.evidence.map((e, i) => (
                    <li key={i} className="flex gap-2 text-[11.5px] leading-5 text-slate-400">
                      <span className="text-slate-600">—</span>
                      <Mono className="whitespace-pre-wrap break-words text-[11.5px] text-slate-400">{e}</Mono>
                    </li>
                  ))}
                </ul>
              </details>
            </article>
          );
        })}
        {rows.length === 0 && <div className="rounded-2xl border border-white/8 p-8 text-center text-[13px] text-slate-400">موردی با این فیلتر یافت نشد.</div>}
      </div>
    </div>
  );
}
