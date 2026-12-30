import { readFileSync, writeFileSync } from "node:fs";
import { enrichZip, extractStrings, parseZip } from "../src/lib/binary";

const zipRaw = new Uint8Array(readFileSync("/home/user/ref/PPSA01959.zip"));
const zip = parseZip(zipRaw.buffer.slice(zipRaw.byteOffset, zipRaw.byteOffset + zipRaw.byteLength) as ArrayBuffer);
let fails = 0;
const check = (name: string, cond: boolean, info: unknown = "") => {
  if (!cond) fails++;
  console.log(`${cond ? "PASS" : "FAIL"}  ${name}${info !== "" ? "  → " + info : ""}`);
};
if (!zip) {
  console.log("FAIL  zip not parsed");
  process.exit(1);
}
check("77 entries", zip.count === 77, zip.count);
await enrichZip(zipRaw, zip);
const nested = zip.entries.filter((e) => e.nestedElf);
check("6 nested ELFs parsed after inflate", nested.length === 6, nested.map((n) => n.name.split("/").pop()).join(","));
const eboot = zip.entries.find((e) => e.name.endsWith("eboot.bin"));
check("eboot.bin sniffed as SCE", !!eboot && eboot.magic.startsWith("SCE"), eboot?.magic);
const prx = zip.entries.find((e) => e.name.endsWith("libc.prx"));
check("libc.prx sniffed as SCE", !!prx && prx.magic.startsWith("SCE"), prx?.magic);
const fonts = zip.entries.filter((e) => e.name.endsWith(".ttf") || e.name.endsWith(".otf"));
check("3 fonts sniffed", fonts.length === 3 && fonts.every((f) => f.magic.includes("font")), fonts.map((f) => f.magic).join(" | "));
const updater = nested.find((n) => n.name.endsWith("updater.elf"));
check(
  "nested updater.elf NEEDED includes libSceNet.sprx",
  !!updater && (updater.nestedElf?.needed ?? []).includes("libSceNet.sprx"),
  updater?.nestedElf?.needed.join(",")
);
check("no zip-slip entries", zip.entries.filter((e) => e.unsafe).length === 0);
check("total uncompressed", zip.totalSize === 70435229, zip.totalSize);

// Regenerate the reference keyword counts with the SAME pipeline the browser uses,
// so the differential column in the live analyzer is apples-to-apples.
const elfRaw = new Uint8Array(readFileSync("/home/user/ref/onix-hub.elf"));
const strs = extractStrings(elfRaw, 6, 300000).map((s) => s.toLowerCase());
const json = JSON.parse(readFileSync("src/data/analysis.json", "utf8"));
let mismatches = 0;
for (const [key, ev] of Object.entries<any>(json.feature_evidence)) {
  let hits = 0;
  for (const kw of ev.keywords as string[]) {
    const k = kw.toLowerCase();
    for (const s of strs) if (s.includes(k)) hits++;
  }
  ev.reference_hits = hits;
  ev.js_strings_total = strs.length;
  if (Math.abs(hits - ev.hits) > Math.max(5, ev.hits * 0.25)) mismatches++;
  if (hits > 0) console.log(`      ${key.padEnd(20)} py=${String(ev.hits).padStart(4)}  js=${String(hits).padStart(4)}`);
}
json.js_string_count = strs.length;
writeFileSync("src/data/analysis.json", JSON.stringify(json, null, 1));
console.log(`      features whose two counts diverge >25%: ${mismatches}`);
console.log(fails === 0 ? "\nZIP VERIFY OK" : `\nZIP VERIFY FAILED (${fails})`);
process.exit(fails === 0 ? 0 : 1);
