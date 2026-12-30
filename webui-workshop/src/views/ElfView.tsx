import { useMemo, useState } from "react";
import analysis from "../data/analysis.json";
import { Badge, Card, KV, Mono, Td, Th, fmtBytes, fmtNum } from "../components/ui";

const elf = analysis.elf;

export default function ElfView() {
  const [q, setQ] = useState("");
  const [onlySce, setOnlySce] = useState(false);
  const imports = useMemo(() => {
    const s = q.trim().toLowerCase();
    return elf.imports.filter(
      (i) => (!s || i.name.toLowerCase().includes(s)) && (!onlySce || /^(sce|__sce|_sce)/i.test(i.name))
    );
  }, [q, onlySce]);

  const featureRows = Object.entries(analysis.feature_evidence)
    .map(([k, v]) => ({ key: k, hits: v.hits, samples: v.samples, keywords: v.keywords }))
    .filter((r) => r.hits > 0)
    .sort((a, b) => b.hits - a.hits);

  return (
    <div className="space-y-5">
      <Card title="هدر ELF" subtitle="پارس‌شده با readelf و پارسر مستقل؛ مقادیر از خود باینری">
        <div className="grid gap-5 lg:grid-cols-2">
          <div>
            <KV k="Class" v={elf.ident.cls} />
            <KV k="Endianness" v={elf.ident.endian} />
            <KV k="OS/ABI" v={elf.ident.abi} />
            <KV k="Type" v={elf.ident.type} />
            <KV k="Machine" v={elf.ident.machine} />
            <KV k="Entry point" v={`0x${elf.ident.entry.toString(16)}`} />
            <KV k="Program headers" v={elf.ident.phnum} />
            <KV k="Section headers" v={elf.ident.shnum} />
            <KV k="Build ID" v={elf.ident.build_id ?? "—"} />
            <KV k="File size" v={`${fmtNum(elf.size)} B (${fmtBytes(elf.size)})`} />
            <KV k="Export count" v={elf.exports.length} />
          </div>
          <div>
            <div className="mb-2 text-[12px] font-medium text-slate-300">کتابخانه‌های وابسته (DT_NEEDED)</div>
            <div className="flex flex-wrap gap-1.5">
              {elf.needed.map((n) => (
                <Badge key={n} tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">{n}</Badge>
              ))}
            </div>
            <div className="mt-4 mb-2 text-[12px] font-medium text-slate-300">سگمنت‌های قابل بارگذاری</div>
            <div className="overflow-hidden rounded-xl border border-white/8">
              <table className="w-full text-right">
                <thead>
                  <tr>
                    <Th>Type</Th>
                    <Th>Flags</Th>
                    <Th>Offset</Th>
                    <Th>VAddr</Th>
                    <Th>FileSz</Th>
                    <Th>MemSz</Th>
                    <Th>Align</Th>
                  </tr>
                </thead>
                <tbody>
                  {elf.segments.map((s, i) => (
                    <tr key={i}>
                      <Td><Mono>{s.type}</Mono></Td>
                      <Td><Mono>{s.flags}</Mono></Td>
                      <Td><Mono>0x{s.offset.toString(16)}</Mono></Td>
                      <Td><Mono>0x{s.vaddr.toString(16)}</Mono></Td>
                      <Td><Mono>0x{s.filesz.toString(16)}</Mono></Td>
                      <Td><Mono>0x{s.memsz.toString(16)}</Mono></Td>
                      <Td><Mono>0x{s.align.toString(16)}</Mono></Td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
            <p className="mt-2 text-[11.5px] leading-5 text-slate-500">
              سگمنت ۰ هم RWE است (نوشتنی + اجرایی) — الگوی رایج پیلودهای PS5؛ سگمنت ۲ شامل ‎.bss‎ با MemSz بزرگ‎تر از FileSz است.
            </p>
          </div>
        </div>
      </Card>

      <Card title="بخش‌ها (Section Headers)" subtitle="۲۱ بخش استخراج شد">
        <div className="max-h-[420px] overflow-auto rounded-xl border border-white/8">
          <table className="w-full text-right">
            <thead>
              <tr>
                <Th>#</Th>
                <Th>Name</Th>
                <Th>Type</Th>
                <Th>Addr</Th>
                <Th>Offset</Th>
                <Th>Size</Th>
                <Th>Flags</Th>
                <Th>EntSize</Th>
              </tr>
            </thead>
            <tbody>
              {elf.sections.map((s, i) => (
                <tr key={i}>
                  <Td><Mono className="text-slate-500">{i}</Mono></Td>
                  <Td><Mono className="text-slate-100">{s.name || "—"}</Mono></Td>
                  <Td><Mono>{s.type}</Mono></Td>
                  <Td><Mono>0x{s.addr.toString(16)}</Mono></Td>
                  <Td><Mono>0x{s.offset.toString(16)}</Mono></Td>
                  <Td><Mono>{fmtNum(s.size)}</Mono></Td>
                  <Td>
                    <Mono>
                      {(s.flags & 4 ? "X" : "-") + (s.flags & 2 ? "W" : "-") + (s.flags & 1 ? "A" : "-")}
                      {s.flags & 0x20 ? "M" : ""}
                    </Mono>
                  </Td>
                  <Td><Mono>{s.entsize}</Mono></Td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </Card>

      <Card
        title="نمادهای وارداتی (Dynamic Symbols)"
        subtitle={`${elf.imports.length} نماد UND — هر کدام یک وابستگی واقعی به libc یا SCE است`}
        right={
          <div className="flex items-center gap-2">
            <button
              onClick={() => setOnlySce((v) => !v)}
              className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
                onlySce ? "bg-sky-500/15 text-sky-300 ring-sky-400/40" : "bg-white/5 text-slate-400 ring-white/10 hover:text-slate-200"
              }`}
            >
              فقط Sce*
            </button>
            <input
              value={q}
              onChange={(e) => setQ(e.target.value)}
              placeholder="جستجوی نماد…"
              dir="ltr"
              className="w-44 rounded-lg border border-white/10 bg-black/30 px-2.5 py-1 font-mono text-[11.5px] text-slate-200 outline-none placeholder:text-slate-600 focus:border-sky-400/40"
            />
          </div>
        }
      >
        <div className="max-h-[360px] overflow-auto rounded-xl border border-white/8">
          <table className="w-full text-right">
            <thead>
              <tr>
                <Th>Symbol</Th>
                <Th>Type</Th>
                <Th>Bind</Th>
              </tr>
            </thead>
            <tbody>
              {imports.map((s, i) => (
                <tr key={`${s.name}-${i}`}>
                  <Td><Mono className="text-slate-200">{s.name}</Mono></Td>
                  <Td><Mono>{s.type}</Mono></Td>
                  <Td><Mono>{s.bind}</Mono></Td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
        <p className="mt-2 text-[11.5px] text-slate-500">
          {imports.length} از {elf.imports.length} نماد نمایش داده شد. importهای SCE نشان می‌دهند موتور مستقیماً با
          <span dir="ltr" className="font-mono"> libkernel_web</span>، <span dir="ltr" className="font-mono">libScePad</span> و
          <span dir="ltr" className="font-mono"> libSceAppInstUtil</span> کار می‌کند.
        </p>
      </Card>

      <div className="grid gap-5 lg:grid-cols-2">
        <Card title="نشانه‌های قابلیت در رشته‌ها" subtitle="شمارش کلیدواژه‌ها روی ۴۶٬۹۴۴ رشته‌ی استخراج‌شده">
          <div className="max-h-[380px] space-y-2 overflow-auto pr-1">
            {featureRows.map((r) => (
              <div key={r.key} className="rounded-xl border border-white/6 bg-white/[0.015] p-2.5">
                <div className="flex items-center justify-between gap-2">
                  <Mono className="text-slate-200">{r.key}</Mono>
                  <Badge tone={r.hits > 50 ? "bg-emerald-500/10 text-emerald-300 ring-emerald-400/30" : "bg-amber-500/10 text-amber-300 ring-amber-400/30"}>
                    {r.hits} برخورد
                  </Badge>
                </div>
                {r.samples[0] && (
                  <div dir="ltr" className="mt-1.5 truncate font-mono text-[11px] text-slate-500" title={r.samples[0]}>
                    {r.samples[0]}
                  </div>
                )}
              </div>
            ))}
          </div>
        </Card>

        <div className="space-y-5">
          <Card title="مسیرهای API یافت‌شده در ELF" subtitle="استخراج با regex روی رشته‌ها؛ بقیه‌ی مسیرها داخل بلاب رمز‌شده‌ی GUI هستند">
            <div className="flex flex-wrap gap-1.5">
              {analysis.api_strings.map((s) => (
                <Badge key={s} tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">
                  <span dir="ltr" className="font-mono">{s}</span>
                </Badge>
              ))}
            </div>
            <p className="mt-3 text-[11.5px] leading-5 text-slate-500">
              نکته‌ی مهم: <span dir="ltr" className="font-mono">/api/shuH</span>، <span dir="ltr" className="font-mono">/api/staH</span> و
              <span dir="ltr" className="font-mono"> /api/control/quit</span> به‌صورت تکه‌ای در حافظه‌ی رشته‌ها ظاهر می‌شوند؛ این‌ها نشانه‌ی
              مسیرهای واقعی <span dir="ltr" className="font-mono">/api/shutdown</span>، <span dir="ltr" className="font-mono">/api/status</span> و
              <span dir="ltr" className="font-mono"> /api/control/quit</span> در مرجع هستند.
            </p>
          </Card>

          <Card title="مسیرهای فایل‌سیستم مرجع" subtitle="نمونه‌های شاخص از ۱۴۰ مسیر استخراج‌شده">
            <div className="max-h-52 overflow-auto rounded-xl border border-white/8 bg-black/20 p-2">
              {analysis.path_strings.map((p) => (
                <div key={p} dir="ltr" className="truncate font-mono text-[11px] leading-5 text-slate-400">{p}</div>
              ))}
            </div>
            <p className="mt-2 text-[11.5px] leading-5 text-slate-500">
              داده‌های پایدار در <span dir="ltr" className="font-mono">/data/onixhub/</span> (cache، imgcache، settings.conf،
              app_mode، relaunch.txt) و برنامه در <span dir="ltr" className="font-mono">/data/homebrew/PPSA01959</span>.
            </p>
          </Card>
        </div>
      </div>
    </div>
  );
}
