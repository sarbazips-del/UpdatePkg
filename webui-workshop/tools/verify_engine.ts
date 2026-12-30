import { readFileSync } from "node:fs";
import { parseElf, parseZip, sha256, extractStrings, findEndpoints } from "../src/lib/binary";

function toAB(u8: Uint8Array): ArrayBuffer {
  return u8.buffer.slice(u8.byteOffset, u8.byteOffset + u8.byteLength) as ArrayBuffer;
}
let fails = 0;
const check = (name: string, cond: boolean, info: unknown = "") => {
  if (!cond) fails++;
  console.log(`${cond ? "PASS" : "FAIL"}  ${name}${info !== "" ? "  → " + info : ""}`);
};

const elfRaw = new Uint8Array(readFileSync("/home/user/ref/onix-hub.elf"));
const elfSha = sha256(elfRaw);
check("sha256(onix-hub.elf)",
  elfSha === "a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768", elfSha);

const elf = parseElf(toAB(elfRaw));
check("ELF parsed", !!elf);
if (elf) {
  check("ELF64", elf.cls === "ELF64");
  check("OS/ABI FreeBSD", elf.osabi === "FreeBSD", elf.osabi);
  check("machine x86-64", elf.machine === "x86-64", elf.machine);
  check("type DYN (PIE)", elf.type.startsWith("DYN"), elf.type);
  check("build-id", elf.buildId === "702b67b4f2f1ca696100c90243fb2c8d", elf.buildId);
  check("9 NEEDED libs", elf.needed.length === 9, elf.needed.length);
  check("libSceIpmi present", elf.needed.includes("libSceIpmi.sprx"));
  check("imports > 200", elf.imports.length > 200, elf.imports.length);
  check("exports > 0", elf.exports.length > 0, elf.exports.length);
  check("section names resolved (.text present)", elf.sections.some((s) => s.name === ".text"));
  check("sections == 20 (NULL section excluded)", elf.sections.length === 20, elf.sections.length);
  check("segments == 4", elf.segments.length === 4, elf.segments.length);
  const strs = extractStrings(elfRaw, 6, 300000);
  console.log("     strings:", strs.length);
  const eps = findEndpoints(strs);
  console.log("     endpoints:", eps.join(", "));
  check("endpoints found >= 6", eps.length >= 6, eps.length);
}

const zipRaw = new Uint8Array(readFileSync("/home/user/ref/PPSA01959.zip"));
const zipSha = sha256(zipRaw);
check("sha256(PPSA01959.zip)", zipSha === "5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0", zipSha);
const zip = parseZip(toAB(zipRaw));
check("ZIP parsed", !!zip);
if (zip) {
  check("77 entries", zip.count === 77, zip.count);
  check("no zip-slip", zip.entries.filter((e) => e.unsafe).length === 0);
  check("total uncompressed matches", zip.totalSize === 70435229, zip.totalSize);
  const onix = zip.entries.find((e) => e.name === "PPSA01959/onix-hub.elf");
  check("onix-hub.elf entry size", onix?.size === 12758744, onix?.size);
}
console.log(fails === 0 ? "\nENGINE VERIFY OK" : `\nENGINE VERIFY FAILED (${fails})`);
process.exit(fails === 0 ? 0 : 1);
