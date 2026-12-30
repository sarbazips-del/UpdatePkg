import { useMemo, useState } from "react";
import analysis from "../data/analysis.json";
import { Badge, Card, Mono, Stat, Td, Th, fmtBytes, fmtNum } from "../components/ui";

const zip = analysis.zip;

const MAGIC_TONE: Record<string, string> = {
  ELF: "bg-sky-500/10 text-sky-300 ring-sky-400/30",
  PNG: "bg-violet-500/10 text-violet-300 ring-violet-400/30",
  "OpenType/TrueType font": "bg-emerald-500/10 text-emerald-300 ring-emerald-400/30",
  "UTF-8 text": "bg-amber-500/10 text-amber-300 ring-amber-400/30",
};

export default function ZipView() {
  const [q, setQ] = useState("");
  const [onlyBin, setOnlyBin] = useState(false);
  const entries = useMemo(() => {
    const s = q.trim().toLowerCase();
    return zip.entries.filter(
      (e) => (!s || e.name.toLowerCase().includes(s)) && (!onlyBin || (e.magic && e.magic !== "UTF-8 text"))
    );
  }, [q, onlyBin]);

  const nested = zip.entries.filter((e) => e.nested);
  const sceContainers = zip.entries.filter((e) => e.magic?.startsWith("SCE"));

  return (
    <div className="space-y-5">
      <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
        <Stat label="تعداد ورودی" value={zip.count} hint={`${zip.files} فایل + ${zip.dirs} دایرکتوری`} />
        <Stat label="حجم غیرفشرده" value={fmtBytes(zip.total_uncompressed)} hint={`${fmtNum(zip.total_uncompressed)} B`} />
        <Stat label="حجم فشرده" value={fmtBytes(zip.total_compressed)} hint={`نسبت ${(zip.total_uncompressed / zip.total_compressed).toFixed(2)}×`} />
        <Stat label="Zip-Slip" value={zip.unsafe.length === 0 ? "۰ مورد" : `${zip.unsafe.length} مورد`} hint="بررسی مسیرهای مطلق و .." />
      </div>

      <Card
        title="فهرست کامل آرشیو"
        subtitle="نوع هر فایل از امضای باینری تشخیص داده شد، نه از پسوند"
        right={
          <div className="flex items-center gap-2">
            <button
              onClick={() => setOnlyBin((v) => !v)}
              className={`rounded-lg px-2.5 py-1 text-[11.5px] ring-1 ring-inset transition ${
                onlyBin ? "bg-sky-500/15 text-sky-300 ring-sky-400/40" : "bg-white/5 text-slate-400 ring-white/10 hover:text-slate-200"
              }`}
            >
              فقط باینری‌ها
            </button>
            <input
              value={q}
              onChange={(e) => setQ(e.target.value)}
              placeholder="فیلتر مسیر…"
              dir="ltr"
              className="w-44 rounded-lg border border-white/10 bg-black/30 px-2.5 py-1 font-mono text-[11.5px] text-slate-200 outline-none placeholder:text-slate-600 focus:border-sky-400/40"
            />
          </div>
        }
      >
        <div className="max-h-[520px] overflow-auto rounded-xl border border-white/8">
          <table className="w-full text-right">
            <thead>
              <tr>
                <Th>#</Th>
                <Th>Path</Th>
                <Th>نوع واقعی</Th>
                <Th>Method</Th>
                <Th>Size</Th>
                <Th>Comp</Th>
                <Th>CRC32</Th>
                <Th>Date</Th>
              </tr>
            </thead>
            <tbody>
              {entries.map((e) => (
                <tr key={e.name} className="hover:bg-white/[0.02]">
                  <Td><Mono className="text-slate-600">{e.i}</Mono></Td>
                  <Td>
                    <Mono className={e.kind === "dir" ? "text-slate-500" : "text-slate-200"}>{e.name}</Mono>
                  </Td>
                  <Td>
                    {e.kind === "dir" ? (
                      <span className="text-[11px] text-slate-600">directory</span>
                    ) : (
                      <Badge tone={MAGIC_TONE[e.magic] ?? "bg-white/5 text-slate-300 ring-white/10"}>
                        <span dir="ltr">{e.magic || "?"}</span>
                      </Badge>
                    )}
                  </Td>
                  <Td><Mono className="text-slate-400">{e.kind === "dir" ? "—" : e.method}</Mono></Td>
                  <Td><Mono>{e.kind === "dir" ? "—" : fmtNum(e.size)}</Mono></Td>
                  <Td><Mono className="text-slate-400">{e.kind === "dir" ? "—" : fmtNum(e.comp)}</Mono></Td>
                  <Td><Mono className="text-slate-500">{e.kind === "dir" ? "—" : e.crc}</Mono></Td>
                  <Td><Mono className="text-slate-500">{e.date}</Mono></Td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
        <p className="mt-2 text-[11.5px] text-slate-500">
          {entries.length} از {zip.count} ورودی نمایش داده شد. Test آرشیو با <span dir="ltr" className="font-mono">unzip -t</span> بدون خطا بود.
        </p>
      </Card>

      <Card title="ELFهای تو‌در‌تو" subtitle={`${nested.length} فایل ELF با هدر کامل و کتابخانه‌های وابسته`}>
        <div className="grid gap-3 lg:grid-cols-2">
          {nested.map((e) => {
            const n = e.nested!;
            const ident = n.ident ?? { abi: "", cls: "", machine: "", type: "", endian: "" };
            return (
              <div key={e.name} className="rounded-xl border border-white/8 bg-black/20 p-3">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <Mono className="text-[13px] text-slate-100">{e.name.replace("PPSA01959/", "")}</Mono>
                  <Badge tone="bg-sky-500/10 text-sky-300 ring-sky-400/30">{fmtBytes(e.size)}</Badge>
                </div>
                <div className="mt-2 grid grid-cols-2 gap-x-4 gap-y-1 text-[11.5px]">
                  <Row k="ABI" v={ident.abi} />
                  <Row k="Type" v={ident.type} />
                  <Row k="Machine" v={ident.machine} />
                  <Row k="Class" v={ident.cls} />
                  <Row k="Sections" v={String(n.sections ?? "—")} />
                  <Row k="Imports" v={String(n.imports ?? "—")} />
                  <Row k="Exports" v={String(n.exports ?? "—")} />
                  <Row k="Strings" v={fmtNum(n.strings ?? 0)} />
                </div>
                <div className="mt-2 flex flex-wrap gap-1.5">
                  {(n.needed ?? []).map((lib) => (
                    <Badge key={lib} tone="bg-white/5 text-slate-400 ring-white/10">
                      <span dir="ltr" className="text-[10.5px]">{lib.replace(".sprx", "")}</span>
                    </Badge>
                  ))}
                </div>
              </div>
            );
          })}
        </div>
        <p className="mt-3 text-[12px] leading-6 text-slate-400">
          همه‌ی ELFهای کمکی با <span dir="ltr" className="font-mono">OS/ABI = System V</span> لینک شده‌اند (برخلاف موتور اصلی که FreeBSD است) و
          هر یک فقط زیرمجموعه‌ای از <span dir="ltr" className="font-mono">libkernel_web/libSceNet/libSceLibcInternal</span> را می‌خواهند؛
          یعنی هر کدام یک پیلود مستقل و کم‌وابسته‌اند.
        </p>
      </Card>

      <div className="grid gap-5 lg:grid-cols-2">
        <Card title="کانتینرهای SCE (فرمت اختصاصی PS5)" subtitle="قابل پارس با readelf نیستند">
          {sceContainers.map((e) => (
            <div key={e.name} className="mb-2 rounded-xl border border-white/8 bg-black/20 p-3">
              <div className="flex items-center justify-between gap-2">
                <Mono className="text-slate-100">{e.name.replace("PPSA01959/", "")}</Mono>
                <Badge tone="bg-fuchsia-500/10 text-fuchsia-300 ring-fuchsia-400/30">{fmtBytes(e.size)}</Badge>
              </div>
              <div dir="ltr" className="mt-1.5 font-mono text-[11px] leading-5 text-slate-500">{e.magic}</div>
            </div>
          ))}
          <p className="text-[12px] leading-6 text-slate-400">
            <span dir="ltr" className="font-mono">eboot.bin</span> با ۴۲ مگابایت بزرگ‌ترین عضو بسته و حاوی مَجیک
            <span dir="ltr" className="font-mono"> 0x1D3D154F</span> است؛ <span dir="ltr" className="font-mono">libc.prx</span> مَجیک
            <span dir="ltr" className="font-mono"> 0xEEF51454</span> دارد. رمزگشایی این کانتینرها نیازمند کلیدهای SCE است و در این محیط انجام نشد؛
            بنابراین محتوای واقعی آن‌ها (از جمله احتمالاً موتور React/QuickJS) تحلیل نشده است.
          </p>
        </Card>

        <Card title="منابع و متادیتا" subtitle="شناسایی‌شده در بسته">
          <ul className="space-y-2 text-[12px] leading-6 text-slate-300">
            <li>• <span className="text-slate-100">fonts/</span> — سه فونت Noto (Arabic، JP، SC) برای پوشش RTL/CJK؛ با noticeهای مربوطه.</li>
            <li>• <span className="text-slate-100">sce_sys/param.json</span> — <span dir="ltr" className="font-mono">titleId=PPSA01959</span>،
              <span dir="ltr" className="font-mono"> contentId=UP9000-PPSA01959_00-ONIXHUB000000000</span>، نسخه
              <span dir="ltr" className="font-mono"> 01.000.000</span>.</li>
            <li>• <span className="text-slate-100">lapy-manifest.json</span> — helper با
              <span dir="ltr" className="font-mono"> elf_sha256=25ce6017…6fcb</span>، حالت <span dir="ltr" className="font-mono">elf-helper</span>،
              <span dir="ltr" className="font-mono"> max_requests=1</span>، firmware 12.02.</li>
            <li>• <span className="text-slate-100">notices/</span> — ۳۰+ مجوز و SOURCES.md؛ فهرست وابستگی‌ها: libarchive، liblzma، zstd، OpenSSL، curl،
              unRAR، stb_image، harfbuzz، SheenBidi، QuickJS، ps5-react، Anime4K، ArtCNN، Dear ImGui، Mesa/NanoVG/SDL2…</li>
            <li>• <span className="text-slate-100">sce_sys/icon0.png، pic0.png، pic1.png</span> — منابع گرافیکی برنامه.</li>
          </ul>
        </Card>
      </div>
    </div>
  );
}

function Row({ k, v }: { k: string; v: string }) {
  return (
    <div className="flex items-baseline justify-between gap-2">
      <span className="text-slate-500">{k}</span>
      <Mono className="text-slate-200">{v}</Mono>
    </div>
  );
}
