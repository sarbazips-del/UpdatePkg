import { useCallback, useRef, useState } from "react";
import analysis from "../data/analysis.json";
import {
  enrichZip,
  extractStrings,
  findEndpoints,
  formatBytes,
  parseElf,
  parseZip,
  sha256,
  type ElfInfo,
  type ZipInfo,
} from "../lib/binary";
import { Badge, Card, Code, Mono, Stat, Td, Th } from "../components/ui";

interface Result {
  name: string;
  size: number;
  sha: string;
  verdict: string;
  elf: ElfInfo | null;
  zip: ZipInfo | null;
  stringCount: number;
  endpoints: string[];
  featureHits: { key: string; hits: number; reference: number }[];
  ms: number;
}

const EXPECTED = new Map(analysis.artifacts.map((a) => [a.sha256, a.name]));
const REFERENCE_HITS = new Map(
  Object.entries(analysis.feature_evidence).map(([k, v]) => [k, v])
);

const tick = () => new Promise<void>((r) => setTimeout(r, 30));

export default function AnalyzerView() {
  const [res, setRes] = useState<Result | null>(null);
  const [stage, setStage] = useState<string>("");
  const [error, setError] = useState<string>("");
  const [busy, setBusy] = useState(false);
  const inputRef = useRef<HTMLInputElement>(null);

  const analyze = useCallback(async (file: File) => {
    setBusy(true);
    setError("");
    setRes(null);
    const t0 = performance.now();
    try {
      setStage(`خواندن ${file.name} (${formatBytes(file.size)})…`);
      await tick();
      const buf = await file.arrayBuffer();
      const bytes = new Uint8Array(buf);

      setStage("محاسبه‌ی SHA-256 با پیاده‌سازی مستقل جاوااسکریپت…");
      await tick();
      const sha = sha256(bytes);
      const verdict = EXPECTED.get(sha) ?? null;

      setStage("تلاش برای پارس هدر ELF…");
      await tick();
      const elf = parseElf(buf);

      setStage("تلاش برای پارس Central Directory آرشیو ZIP…");
      await tick();
      const zip = parseZip(buf);
      if (zip) {
        setStage("بازگشایی ورودی‌های فشرده‌ی ZIP برای تشخیص نوع واقعی…");
        await tick();
        await enrichZip(bytes, zip);
      }

      setStage("استخراج رشته‌ها و جستجوی Endpoint…");
      await tick();
      const strs = extractStrings(bytes, 6, 200000);
      const endpoints = findEndpoints(strs);

      setStage("شمارش نشانه‌های قابلیت و مقایسه با مرجع…");
      await tick();
      const lowered = strs.map((s) => s.toLowerCase());
      const featureHits: Result["featureHits"] = [];
      for (const [key, ref] of REFERENCE_HITS) {
        let hits = 0;
        for (const kw of ref.keywords) {
          const k = kw.toLowerCase();
          for (const s of lowered) if (s.includes(k)) hits++;
        }
        if (hits > 0 || ref.reference_hits > 0) featureHits.push({ key, hits, reference: ref.reference_hits });
      }
      featureHits.sort((a, b) => b.hits - a.hits);

      setRes({
        name: file.name,
        size: file.size,
        sha,
        verdict: verdict ? `مطابق ${verdict}` : "در فهرست فایل‌های مرجع v18 نیست",
        elf,
        zip,
        stringCount: strs.length,
        endpoints,
        featureHits,
        ms: Math.round(performance.now() - t0),
      });
      setStage("");
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }, []);

  const onDrop = (e: React.DragEvent) => {
    e.preventDefault();
    const f = e.dataTransfer.files?.[0];
    if (f) void analyze(f);
  };

  return (
    <div className="space-y-5">
      <Card
        title="تحلیل‌گر زنده (کاملاً داخل مرورگر)"
        subtitle="فایل خودتان را بدهید: هش، هدر ELF، فهرست ZIP، رشته‌ها و Endpointها از همان بایت‌ها محاسبه می‌شود — هیچ نتیجه‌ی ازپیش‌ذخیره‌شده‌ای استفاده نمی‌شود."
      >
        <div
          onDragOver={(e) => e.preventDefault()}
          onDrop={onDrop}
          className="rounded-2xl border border-dashed border-white/15 bg-black/20 px-5 py-8 text-center transition hover:border-sky-400/40"
        >
          <div className="text-[13px] text-slate-300">فایل را اینجا رها کنید (مثلاً <Mono>onix-hub.elf</Mono> یا <Mono>PPSA01959.zip</Mono>)</div>
          <div className="mt-3">
            <button
              onClick={() => inputRef.current?.click()}
              disabled={busy}
              className="rounded-xl bg-sky-500/15 px-4 py-2 text-[12.5px] font-medium text-sky-200 ring-1 ring-inset ring-sky-400/30 transition hover:bg-sky-500/25 disabled:opacity-50"
            >
              انتخاب فایل…
            </button>
            <input
              ref={inputRef}
              type="file"
              className="hidden"
              onChange={(e) => {
                const f = e.target.files?.[0];
                if (f) void analyze(f);
                e.target.value = "";
              }}
            />
          </div>
          <p className="mt-3 text-[11.5px] leading-5 text-slate-500">
            پردازش محلی است؛ فایل به هیچ سروری فرستاده نمی‌شود. برای فایل ۱۲ مگابایتی، کل تحلیل چند ثانیه طول می‌کشد.
          </p>
        </div>
        {busy && (
          <div className="mt-4 flex items-center gap-3 rounded-xl border border-sky-400/20 bg-sky-500/5 px-4 py-3">
            <span className="h-3.5 w-3.5 animate-spin rounded-full border-2 border-sky-400/30 border-t-sky-300" />
            <span className="text-[12px] text-sky-200">{stage || "در حال پردازش…"}</span>
          </div>
        )}
        {error && (
          <div className="mt-4 rounded-xl border border-rose-400/25 bg-rose-500/10 px-4 py-3 text-[12px] text-rose-200">
            خطا: {error}
          </div>
        )}
      </Card>

      {res && (
        <>
          <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
            <Stat label="SHA-256 (بازمحاسبه‌شده)" value={<span className="break-all text-[11px]">{res.sha}</span>} hint={res.verdict} />
            <Stat label="حجم" value={formatBytes(res.size)} hint={`${res.size.toLocaleString("en-US")} bytes`} />
            <Stat label="رشته‌ها" value={res.stringCount.toLocaleString("en-US")} hint={`زمان کل: ${res.ms} ms`} />
            <Stat
              label="Endpoint یافت‌شده"
              value={res.endpoints.length}
              hint={res.elf ? "ELF شناسایی شد" : res.zip ? "ZIP شناسایی شد" : "فرمت شناخته‌شده نبود"}
            />
          </div>

          {res.elf && (
            <Card title="هدر ELF (پارس‌شده در مرورگر)" subtitle={res.name}>
              <div className="grid gap-x-8 gap-y-1 sm:grid-cols-2 lg:grid-cols-3">
                {[
                  ["Class", res.elf.cls],
                  ["Endianness", res.elf.endian],
                  ["OS/ABI", res.elf.osabi],
                  ["Type", res.elf.type],
                  ["Machine", res.elf.machine],
                  ["Entry", `0x${res.elf.entry.toString(16)}`],
                  ["Sections", String(res.elf.sections.length)],
                  ["Segments", String(res.elf.segments.length)],
                  ["Imports", String(res.elf.imports.length)],
                  ["Exports", String(res.elf.exports.length)],
                  ["Build ID", res.elf.buildId ?? "—"],
                ].map(([k, v]) => (
                  <div key={k} className="flex items-baseline justify-between gap-3 border-b border-white/5 py-1.5">
                    <span className="text-[11.5px] text-slate-400">{k}</span>
                    <Mono className="text-slate-200">{v}</Mono>
                  </div>
                ))}
              </div>
              <div className="mt-3 flex flex-wrap gap-1.5">
                {res.elf.needed.map((n) => (
                  <Badge key={n} tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">{n}</Badge>
                ))}
              </div>
              <div className="mt-4 max-h-64 overflow-auto rounded-xl border border-white/8">
                <table className="w-full text-right">
                  <thead>
                    <tr>
                      <Th>Section</Th>
                      <Th>Type</Th>
                      <Th>Addr</Th>
                      <Th>Offset</Th>
                      <Th>Size</Th>
                    </tr>
                  </thead>
                  <tbody>
                    {res.elf.sections.map((s, i) => (
                      <tr key={i}>
                        <Td><Mono className="text-slate-100">{s.name || "—"}</Mono></Td>
                        <Td><Mono>{s.type}</Mono></Td>
                        <Td><Mono>0x{s.addr.toString(16)}</Mono></Td>
                        <Td><Mono>0x{s.offset.toString(16)}</Mono></Td>
                        <Td><Mono>{s.size.toLocaleString("en-US")}</Mono></Td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </Card>
          )}

          {res.zip && (
            <Card title="فهرست ZIP (Central Directory)" subtitle={`${res.zip.count} ورودی · ${formatBytes(res.zip.totalSize)} غیرفشرده`}>
              <div className="max-h-72 overflow-auto rounded-xl border border-white/8">
                <table className="w-full text-right">
                  <thead>
                    <tr>
                      <Th>Path</Th>
                      <Th>نوع واقعی</Th>
                      <Th>Method</Th>
                      <Th>Size</Th>
                      <Th>CRC32</Th>
                    </tr>
                  </thead>
                  <tbody>
                    {res.zip.entries.slice(0, 200).map((e) => (
                      <tr key={e.name}>
                        <Td><Mono className="text-slate-200">{e.name}</Mono></Td>
                        <Td>
                          <Badge tone="bg-white/5 text-slate-300 ring-white/10"><span dir="ltr">{e.magic || (e.isDir ? "dir" : "?")}</span></Badge>
                        </Td>
                        <Td><Mono>{e.isDir ? "—" : e.methodName}</Mono></Td>
                        <Td><Mono>{e.isDir ? "—" : e.size.toLocaleString("en-US")}</Mono></Td>
                        <Td><Mono className="text-slate-500">{e.isDir ? "—" : e.crc.toString(16).padStart(8, "0")}</Mono></Td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
              <p className="mt-2 text-[11.5px] text-slate-500">
                Zip-Slip: {res.zip.entries.filter((e) => e.unsafe).length === 0 ? "هیچ مسیر ناامنی یافت نشد" : `${res.zip.entries.filter((e) => e.unsafe).length} مسیر ناامن`}
                {" · "}ELFهای تو‌در‌تو: {res.zip.entries.filter((e) => e.nestedElf).length}
                {" · "}ZIP64: {res.zip.zip64 ? "بله" : "خیر"}
              </p>
            </Card>
          )}

          <div className="grid gap-5 lg:grid-cols-2">
            <Card title="Endpointهای یافت‌شده در فایل شما" subtitle="regex روی رشته‌های استخراج‌شده">
              {res.endpoints.length === 0 ? (
                <p className="text-[12px] text-slate-400">هیچ رشته‌ی شبیه Endpoint یافت نشد.</p>
              ) : (
                <div className="flex max-h-64 flex-wrap gap-1.5 overflow-auto">
                  {res.endpoints.map((e) => (
                    <Badge key={e} tone="bg-sky-500/10 text-sky-300 ring-sky-400/30"><span dir="ltr" className="font-mono">{e}</span></Badge>
                  ))}
                </div>
              )}
            </Card>

            <Card
              title="مقایسه‌ی نشانه‌های قابلیت با مرجع"
              subtitle="شمارش همان کلیدواژه‌ها روی فایل شما، در برابر شمارش مرجع (تفاضلی)"
            >
              <div className="max-h-64 overflow-auto rounded-xl border border-white/8">
                <table className="w-full text-right">
                  <thead>
                    <tr>
                      <Th>ویژگی</Th>
                      <Th>فایل شما</Th>
                      <Th>مرجع v18</Th>
                      <Th>وضعیت</Th>
                    </tr>
                  </thead>
                  <tbody>
                    {res.featureHits.slice(0, 40).map((f) => {
                      const diff = Math.abs(f.hits - f.reference);
                      const same = diff / Math.max(1, f.reference) < 0.05;
                      return (
                        <tr key={f.key}>
                          <Td><Mono>{f.key}</Mono></Td>
                          <Td><Mono>{f.hits}</Mono></Td>
                          <Td><Mono className="text-slate-500">{f.reference}</Mono></Td>
                          <Td>
                            <Badge tone={same ? "bg-emerald-500/10 text-emerald-300 ring-emerald-400/30" : "bg-amber-500/10 text-amber-300 ring-amber-400/30"}>
                              {same ? "هم‌خوان" : `Δ ${diff}`}
                            </Badge>
                          </Td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              </div>
              <div className="mt-3">
                <Code>{`// اگر فایل ورودی همان onix-hub.elf نسخه ۱۸ باشد،\n// ستون «فایل شما» و «مرجع» باید دقیقاً برابر باشند؛\n// این یعنی خط لوله‌ی تحلیل این صفحه قابل بازتولید است.`}</Code>
              </div>
            </Card>
          </div>
        </>
      )}
    </div>
  );
}
