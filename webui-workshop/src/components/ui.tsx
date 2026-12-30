import type { ReactNode } from "react";

export function Card({
  children,
  className = "",
  title,
  subtitle,
  right,
}: {
  children?: ReactNode;
  className?: string;
  title?: ReactNode;
  subtitle?: ReactNode;
  right?: ReactNode;
}) {
  return (
    <section className={`rounded-2xl border border-white/8 bg-white/[0.025] shadow-[0_1px_0_0_rgba(255,255,255,0.04)_inset] ${className}`}>
      {(title || right) && (
        <header className="flex flex-wrap items-start justify-between gap-3 border-b border-white/8 px-5 py-4">
          <div>
            {title && <h3 className="text-[15px] font-semibold text-slate-100">{title}</h3>}
            {subtitle && <p className="mt-1 text-xs leading-5 text-slate-400">{subtitle}</p>}
          </div>
          {right}
        </header>
      )}
      <div className="px-5 py-4">{children}</div>
    </section>
  );
}

export function Badge({
  children,
  tone = "bg-white/5 text-slate-300 ring-white/10",
  className = "",
}: {
  children: ReactNode;
  tone?: string;
  className?: string;
}) {
  return (
    <span
      className={`inline-flex items-center gap-1 rounded-full px-2 py-0.5 text-[11px] font-medium ring-1 ring-inset ${tone} ${className}`}
    >
      {children}
    </span>
  );
}

export function Stat({ label, value, hint }: { label: string; value: ReactNode; hint?: string }) {
  return (
    <div className="rounded-xl border border-white/8 bg-gradient-to-b from-white/[0.05] to-white/[0.01] px-4 py-3">
      <div className="text-[11px] tracking-wide text-slate-400">{label}</div>
      <div className="mt-1 font-mono text-lg leading-tight text-slate-100">{value}</div>
      {hint && <div className="mt-1 text-[11px] text-slate-500">{hint}</div>}
    </div>
  );
}

export function Mono({ children, className = "" }: { children: ReactNode; className?: string }) {
  return <span dir="ltr" className={`inline-block font-mono text-[12px] ${className}`}>{children}</span>;
}

export function Code({ children }: { children: ReactNode }) {
  return (
    <pre dir="ltr" className="max-h-72 overflow-auto rounded-xl border border-white/8 bg-black/40 p-3 font-mono text-[11.5px] leading-5 text-slate-300">
      {children}
    </pre>
  );
}

export function KV({ k, v }: { k: string; v: ReactNode }) {
  return (
    <div className="flex items-baseline justify-between gap-3 border-b border-white/5 py-1.5 last:border-0">
      <span className="shrink-0 text-[11.5px] text-slate-400">{k}</span>
      <span className="text-left font-mono text-[12px] text-slate-200" dir="ltr">
        {v}
      </span>
    </div>
  );
}

export function Th({ children, className = "" }: { children?: ReactNode; className?: string }) {
  return (
    <th className={`sticky top-0 z-10 whitespace-nowrap bg-[#0b1120] px-3 py-2 text-right text-[11px] font-medium tracking-wide text-slate-400 ${className}`}>
      {children}
    </th>
  );
}

export function Td({ children, className = "" }: { children?: ReactNode; className?: string }) {
  return <td className={`border-t border-white/5 px-3 py-2 align-top text-[12px] text-slate-300 ${className}`}>{children}</td>;
}

export function fmtNum(n: number): string {
  return n.toLocaleString("en-US");
}

export function fmtBytes(n: number): string {
  if (!isFinite(n)) return "—";
  if (n < 1024) return `${n} B`;
  if (n < 1048576) return `${(n / 1024).toFixed(1)} KiB`;
  if (n < 1073741824) return `${(n / 1048576).toFixed(2)} MiB`;
  return `${(n / 1073741824).toFixed(2)} GiB`;
}
