/**
 * Real binary analysis primitives that run entirely in the browser.
 * No pre-baked results: every field is parsed from bytes supplied by the user.
 */

/* ------------------------------------------------------------------ SHA-256 */

const K = new Uint32Array([
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]);

/** Pure-JS SHA-256 so hashing works even outside a secure context. */
export function sha256(bytes: Uint8Array): string {
  const h = new Uint32Array([
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
  ]);
  const len = bytes.length;
  const bitLen = len * 8;
  const padded = new Uint8Array(((len + 9 + 63) >> 6) << 6);
  padded.set(bytes);
  padded[len] = 0x80;
  const dv = new DataView(padded.buffer);
  dv.setUint32(padded.length - 8, Math.floor(bitLen / 0x100000000));
  dv.setUint32(padded.length - 4, bitLen >>> 0);
  const w = new Uint32Array(64);
  for (let off = 0; off < padded.length; off += 64) {
    for (let i = 0; i < 16; i++) w[i] = dv.getUint32(off + i * 4);
    for (let i = 16; i < 64; i++) {
      const s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3);
      const s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
    }
    let [a, b, c, d, e, f, g, hh] = h;
    for (let i = 0; i < 64; i++) {
      const S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const ch = (e & f) ^ (~e & g);
      const t1 = (hh + S1 + ch + K[i] + w[i]) >>> 0;
      const S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const maj = (a & b) ^ (a & c) ^ (b & c);
      const t2 = (S0 + maj) >>> 0;
      hh = g; g = f; f = e; e = (d + t1) >>> 0;
      d = c; c = b; b = a; a = (t1 + t2) >>> 0;
    }
    h[0] = (h[0] + a) >>> 0; h[1] = (h[1] + b) >>> 0; h[2] = (h[2] + c) >>> 0; h[3] = (h[3] + d) >>> 0;
    h[4] = (h[4] + e) >>> 0; h[5] = (h[5] + f) >>> 0; h[6] = (h[6] + g) >>> 0; h[7] = (h[7] + hh) >>> 0;
  }
  return Array.from(h).map((x) => x.toString(16).padStart(8, "0")).join("");
}

const rotr = (x: number, n: number) => (x >>> n) | (x << (32 - n));

export function hex(bytes: Uint8Array, limit = 32): string {
  const n = Math.min(bytes.length, limit);
  let s = "";
  for (let i = 0; i < n; i++) s += bytes[i].toString(16).padStart(2, "0");
  return s + (bytes.length > limit ? "…" : "");
}

export function u64(dv: DataView, off: number): number {
  if (off + 8 > dv.byteLength) return NaN;
  // little-endian: low word first, high word second
  const lo = dv.getUint32(off, true);
  const hi = dv.getUint32(off + 4, true);
  return hi * 0x100000000 + lo;
}

/** Identify a file from its leading bytes, regardless of its extension. */
export function sniffMagic(head: Uint8Array): string {
  const h = (i: number) => head[i] ?? 0;
  if (h(0) === 0x7f && h(1) === 0x45 && h(2) === 0x4c && h(3) === 0x46) return "ELF";
  if (h(0) === 0x89 && h(1) === 0x50 && h(2) === 0x4e && h(3) === 0x47) return "PNG";
  if (h(0) === 0x4f && h(1) === 0x54 && h(2) === 0x54 && h(3) === 0x4f) return "OpenType/TrueType font";
  if (h(0) === 0 && h(1) === 1 && h(2) === 0 && h(3) === 0) return "OpenType/TrueType font";
  if (h(0) === 0x4f && h(1) === 0x15 && h(2) === 0x3d && h(3) === 0x1d) return "SCE container (PS5 eboot, 0x1D3D154F)";
  if (h(0) === 0x54 && h(1) === 0x14 && h(2) === 0xf5 && h(3) === 0xee) return "SCE container (PS5 PRX, 0xEEF51454)";
  if (h(0) === 0x50 && h(1) === 0x4b && h(2) === 0x03 && h(3) === 0x04) return "ZIP archive";
  if (h(0) === 0x28 && h(1) === 0xb5 && h(2) === 0x2f && h(3) === 0xfd) return "Zstandard frame";
  if (h(0) === 0x1f && h(1) === 0x8b && h(2) === 0x08) return "gzip stream";
  let ascii = head.length > 0;
  for (let i = 0; i < head.length; i++) {
    const c = head[i];
    if (c !== 0 && (c < 9 || (c > 13 && c < 32))) { ascii = false; break; }
  }
  return ascii ? "UTF-8 text" : "binary";
}

/* ---------------------------------------------------------------------- ELF */

export interface ElfSection {
  name: string;
  type: string;
  addr: number;
  offset: number;
  size: number;
  flags: number;
  entsize: number;
}

export interface ElfSegment {
  type: string;
  flags: string;
  offset: number;
  vaddr: number;
  filesz: number;
  memsz: number;
  align: number;
}

export interface ElfSymbol {
  name: string;
  type: string;
  bind: string;
}

export interface ElfInfo {
  cls: string;
  endian: string;
  osabi: string;
  type: string;
  machine: string;
  entry: number;
  phnum: number;
  shnum: number;
  buildId: string | null;
  sections: ElfSection[];
  segments: ElfSegment[];
  needed: string[];
  imports: ElfSymbol[];
  exports: ElfSymbol[];
  dynamicFlags: string[];
  notes: string[];
}

const SH_TYPES: Record<number, string> = {
  0: "NULL", 1: "PROGBITS", 2: "SYMTAB", 3: "STRTAB", 4: "RELA", 5: "HASH", 6: "DYNAMIC",
  7: "NOTE", 8: "NOBITS", 9: "REL", 11: "DYNSYM", 14: "INIT_ARRAY", 15: "FINI_ARRAY",
  0x6ffffff6: "GNU_HASH", 0x6ffffffe: "VERNEED", 0x6fffffff: "VERSYM",
};

const PT_TYPES: Record<number, string> = {
  1: "LOAD", 2: "DYNAMIC", 3: "INTERP", 4: "NOTE", 6: "PHDR", 7: "TLS", 0x6474e550: "GNU_EH_FRAME",
};

export function parseElf(buf: ArrayBuffer): ElfInfo | null {
  const bytes = new Uint8Array(buf);
  if (bytes.length < 64) return null;
  if (!(bytes[0] === 0x7f && bytes[1] === 0x45 && bytes[2] === 0x4c && bytes[3] === 0x46)) return null;
  const dv = new DataView(buf);
  const cls = bytes[4] === 2 ? "ELF64" : bytes[4] === 1 ? "ELF32" : `class=${bytes[4]}`;
  const is64 = bytes[4] === 2;
  const le = bytes[5] !== 2;
  const endian = le ? "little" : "big";
  const OSABI: Record<number, string> = { 0: "System V", 3: "Linux", 9: "FreeBSD" };
  const ETYPE: Record<number, string> = { 1: "REL", 2: "EXEC", 3: "DYN (PIE)", 4: "CORE" };
  const EMACH: Record<number, string> = {
    3: "x86", 0x3e: "x86-64", 0xb7: "AArch64", 0x14: "PowerPC", 0x28: "ARM", 0xf3: "RISC-V",
  };
  const u16 = (o: number) => (le ? dv.getUint16(o, true) : dv.getUint16(o, false));
  const u32 = (o: number) => (le ? dv.getUint32(o, true) : dv.getUint32(o, false));
  const u64v = (o: number) => {
    if (!le) return dv.getUint32(o, false) * 0x100000000 + dv.getUint32(o + 4, false);
    return u64(dv, o);
  };
  const eType = u16(16), eMachine = u16(18);
  const eEntry = is64 ? u64v(24) : u32(24);
  const ePhoff = is64 ? u64v(32) : u32(28);
  const eShoff = is64 ? u64v(40) : u32(32);
  const ePhentsize = u16(is64 ? 54 : 42);
  const ePhnum = u16(is64 ? 56 : 44);
  const eShentsize = u16(is64 ? 58 : 46);
  const eShnum = u16(is64 ? 60 : 48);
  const eShstrndx = u16(is64 ? 62 : 50);

  const sections: ElfSection[] = [];
  for (let i = 0; i < eShnum; i++) {
    const off = eShoff + i * eShentsize;
    if (off + (is64 ? 64 : 40) > bytes.length) break;
    const type = u32(off + 4);
    const addr = is64 ? u64v(off + 16) : u32(off + 12);
    const offset = is64 ? u64v(off + 24) : u32(off + 16);
    const size = is64 ? u64v(off + 32) : u32(off + 20);
    const flags = is64 ? u64v(off + 8) : u32(off + 8);
    const entsize = is64 ? u64v(off + 56) : u32(off + 36);
    sections.push({ name: "", type: SH_TYPES[type] ?? `0x${type.toString(16)}`, addr, offset, size, flags, entsize });
  }
  const shstr = sections[eShstrndx];
  const strAt = (base: number, size: number, off: number) => {
    if (!(off >= 0 && off < size)) return "";
    let end = base + off;
    const limit = base + size;
    while (end < limit && bytes[end] !== 0) end++;
    return new TextDecoder().decode(bytes.subarray(base + off, end));
  };
  if (shstr) {
    for (let i = 0; i < eShnum; i++) {
      const off = eShoff + i * eShentsize;
      if (off + 4 > bytes.length) break;
      sections[i].name = strAt(shstr.offset, shstr.size, u32(off));
    }
  }

  const segments: ElfSegment[] = [];
  for (let i = 0; i < ePhnum; i++) {
    const off = ePhoff + i * ePhentsize;
    if (off + 56 > bytes.length) break;
    const pType = u32(off);
    const pFlags = is64 ? u32(off + 4) : u32(off + 24);
    segments.push({
      type: PT_TYPES[pType] ?? `0x${pType.toString(16)}`,
      flags: (pFlags & 4 ? "R" : "-") + (pFlags & 2 ? "W" : "-") + (pFlags & 1 ? "X" : "-"),
      offset: is64 ? u64v(off + 8) : u32(off + 4),
      vaddr: is64 ? u64v(off + 16) : u32(off + 8),
      filesz: is64 ? u64v(off + 32) : u32(off + 16),
      memsz: is64 ? u64v(off + 40) : u32(off + 20),
      align: is64 ? u64v(off + 48) : u32(off + 28),
    });
  }

  const needed: string[] = [];
  const dynamicFlags: string[] = [];
  const notes: string[] = [];
  let buildId: string | null = null;
  const imports: ElfSymbol[] = [];
  const exports: ElfSymbol[] = [];

  // Prefer .dynsym for imports/exports; falling back to .symtab only when no
  // .dynsym exists (counting both double-counts UND on unstripped binaries —
  // validated first-hand against readelf on our own unstripped build).
  const hasDynsym = sections.some((s) => s.type === "DYNSYM");

  for (const s of sections) {
    if (s.offset + s.size > bytes.length) continue;
    if (s.type === "DYNAMIC") {
      // locate the linked strtab through raw sh_link
      const idx = sections.indexOf(s);
      const rawOff = eShoff + idx * eShentsize;
      const link = u32(rawOff + (is64 ? 40 : 24));
      const strSec = sections[link];
      for (let o = s.offset; o + 16 <= s.offset + s.size; o += 16) {
        const tag = u64v(o);
        const val = u64v(o + 8);
        if (tag === 0) break;
        if (tag === 1 && strSec) needed.push(strAt(strSec.offset, strSec.size, val));
        else if (tag === 0x1e) dynamicFlags.push("BIND_NOW");
        else if (tag === 0x6ffffffb) dynamicFlags.push("FLAGS_1:" + val.toString(16));
      }
    }
    if (s.type === "DYNSYM" || (!hasDynsym && s.type === "SYMTAB")) {
      const idx = sections.indexOf(s);
      const rawOff = eShoff + idx * eShentsize;
      const link = u32(rawOff + (is64 ? 40 : 24));
      const strSec = sections[link];
      if (!strSec) continue;
      const step = is64 ? 24 : 16;
      for (let o = s.offset; o + step <= s.offset + s.size; o += step) {
        const nameOff = u32(o);
        const info = bytes[o + (is64 ? 4 : 12)];
        const shndx = is64 ? u16(o + 6) : u16(o + 14);
        const name = strAt(strSec.offset, strSec.size, nameOff);
        if (!name) continue;
        const type = ["NOTYPE", "OBJECT", "FUNC", "SECTION", "FILE"][info & 0xf] ?? "OTHER";
        const bind = ["LOCAL", "GLOBAL", "WEAK"][info >> 4] ?? "OTHER";
        const rec = { name, type, bind };
        if (shndx === 0) imports.push(rec);
        else exports.push(rec);
      }
    }
    if (s.type === "NOTE") {
      const blob = bytes.subarray(s.offset, s.offset + s.size);
      const text = new TextDecoder().decode(blob);
      if (text.includes("GNU")) {
        const j = text.indexOf("GNU");
        if (j + 4 + 16 <= blob.length) buildId = hex(blob.subarray(j + 4, j + 20));
        notes.push("NT_GNU_BUILD_ID");
      }
      if (text.includes("Android")) notes.push("Android ident");
    }
  }

  return {
    cls,
    endian,
    osabi: OSABI[bytes[7]] ?? `other(${bytes[7]})`,
    type: ETYPE[eType] ?? String(eType),
    machine: EMACH[eMachine] ?? `0x${eMachine.toString(16)}`,
    entry: eEntry,
    phnum: ePhnum,
    shnum: eShnum,
    buildId,
    sections: sections.filter((s) => s.name !== "" || s.size > 0),
    segments,
    needed,
    imports,
    exports,
    dynamicFlags,
    notes,
  };
}

/* ---------------------------------------------------------------------- ZIP */

export interface ZipEntry {
  name: string;
  method: number;
  methodName: string;
  crc: number;
  comp: number;
  size: number;
  localOffset: number;
  date: string;
  magic: string;
  isDir: boolean;
  unsafe: boolean;
  nestedElf: ElfInfo | null;
}

export interface ZipInfo {
  entries: ZipEntry[];
  comment: string;
  count: number;
  totalSize: number;
  totalComp: number;
  eocdOffset: number;
  zip64: boolean;
}

const METHOD: Record<number, string> = { 0: "stored", 8: "deflate", 9: "deflate64", 12: "bzip2", 14: "lzma", 93: "zstd", 99: "AES" };

export function parseZip(buf: ArrayBuffer): ZipInfo | null {
  const bytes = new Uint8Array(buf);
  const dv = new DataView(buf);
  const n = bytes.length;
  if (n < 22) return null;
  let eocd = -1;
  const min = Math.max(0, n - 22 - 65535);
  for (let i = n - 22; i >= min; i--) {
    if (dv.getUint32(i, true) === 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) return null;
  let count = dv.getUint16(eocd + 10, true);
  let cdOff = dv.getUint32(eocd + 16, true);
  const commentLen = dv.getUint16(eocd + 20, true);
  const comment = commentLen ? new TextDecoder().decode(bytes.subarray(eocd + 22, eocd + 22 + commentLen)) : "";
  let zip64 = false;
  let cdCount = dv.getUint16(eocd + 10, true);
  if (count === 0xffff || cdOff === 0xffffffff || cdCount === 0xffff) {
    const loc = eocd - 20;
    if (loc >= 0 && dv.getUint32(loc, true) === 0x07064b50) {
      const z64 = u64(dv, loc + 8);
      if (z64 >= 0 && z64 + 56 <= n && dv.getUint32(z64, true) === 0x06064b50) {
        zip64 = true;
        count = u64(dv, z64 + 32);
        cdOff = u64(dv, z64 + 48);
      }
    }
  }
  cdCount = count;
  const entries: ZipEntry[] = [];
  let p = cdOff;
  for (let i = 0; i < cdCount; i++) {
    if (p + 46 > n || dv.getUint32(p, true) !== 0x02014b50) break;
    const method = dv.getUint16(p + 10, true);
    const crc = dv.getUint32(p + 16, true);
    let comp = dv.getUint32(p + 20, true);
    let size = dv.getUint32(p + 24, true);
    const nameLen = dv.getUint16(p + 28, true);
    const extraLen = dv.getUint16(p + 30, true);
    const cmtLen = dv.getUint16(p + 32, true);
    const time = dv.getUint16(p + 12, true);
    const dateRaw = dv.getUint16(p + 14, true);
    let localOffset = dv.getUint32(p + 42, true);
    const name = new TextDecoder().decode(bytes.subarray(p + 46, p + 46 + nameLen));
    // ZIP64 extra field
    let e = p + 46 + nameLen;
    const eEnd = e + extraLen;
    while (e + 4 <= eEnd && eEnd <= n) {
      const id = dv.getUint16(e, true);
      const sz = dv.getUint16(e + 2, true);
      if (id === 0x0001) {
        let q = e + 4;
        if (size === 0xffffffff) { size = u64(dv, q); q += 8; }
        if (comp === 0xffffffff) { comp = u64(dv, q); q += 8; }
        if (localOffset === 0xffffffff) { localOffset = u64(dv, q); q += 8; }
      }
      e += 4 + sz;
    }
    const year = ((dateRaw >> 9) & 0x7f) + 1980;
    const month = (dateRaw >> 5) & 0xf;
    const day = dateRaw & 0x1f;
    const hh = (time >> 11) & 0x1f, mm = (time >> 5) & 0x3f, ss = (time & 0x1f) * 2;
    const pad = (x: number) => String(x).padStart(2, "0");
    const dt = `${year}-${pad(month)}-${pad(day)} ${pad(hh)}:${pad(mm)}:${pad(ss)}`;
    const isDir = name.endsWith("/");
    const unsafe = name.startsWith("/") || name.split("/").includes("..");

    // peek the stored payload to identify the real file type
    let magic = "";
    let nestedElf: ElfInfo | null = null;
    if (!isDir && localOffset + 30 <= n && dv.getUint32(localOffset, true) === 0x04034b50) {
      const ln = dv.getUint16(localOffset + 26, true);
      const le = dv.getUint16(localOffset + 28, true);
      const start = localOffset + 30 + ln + le;
      if (method === 0 && start + 16 <= n) {
        magic = sniffMagic(bytes.subarray(start, start + 16));
        if (magic === "ELF" && start + size <= n) {
          nestedElf = parseElf(buf.slice(start, start + size));
        }
      }
      // deflate-compressed entries are sniffed after decompression in enrichZip()
    }
    entries.push({
      name, method, methodName: METHOD[method] ?? `#${method}`, crc, comp, size, localOffset,
      date: dt, magic, isDir, unsafe, nestedElf,
    });
    p += 46 + nameLen + extraLen + cmtLen;
  }
  return {
    entries,
    comment,
    count: entries.length,
    totalSize: entries.reduce((a, e) => a + e.size, 0),
    totalComp: entries.reduce((a, e) => a + e.comp, 0),
    eocdOffset: eocd,
    zip64,
  };
}

/* ------------------------------------------------- async ZIP entry enrichment */

async function inflatePrefix(comp: Uint8Array, maxBytes: number): Promise<Uint8Array | null> {
  if (typeof DecompressionStream === "undefined") return null;
  try {
    const ds = new DecompressionStream("deflate-raw");
    const writer = ds.writable.getWriter();
    const input = new Uint8Array(comp.byteLength);
    input.set(comp);
    void writer.write(input).catch(() => undefined);
    void writer.close().catch(() => undefined);
    const reader = ds.readable.getReader();
    const parts: Uint8Array[] = [];
    let total = 0;
    while (total < maxBytes) {
      const { done, value } = await reader.read();
      if (done) break;
      if (value && value.length) {
        parts.push(value);
        total += value.length;
      }
    }
    await reader.cancel().catch(() => undefined);
    const out = new Uint8Array(Math.min(total, maxBytes));
    let o = 0;
    for (const p of parts) {
      const take = Math.min(p.length, out.length - o);
      out.set(p.subarray(0, take), o);
      o += take;
      if (o >= out.length) break;
    }
    return out;
  } catch {
    return null;
  }
}

export interface EnrichOptions {
  /** largest entry that is fully decompressed and, if ELF, parsed */
  maxFull?: number;
  /** bytes inflated for larger entries, used only for type sniffing */
  sniffBytes?: number;
}

/**
 * Deflate-compressed entries cannot be identified from their stored bytes.
 * This inflates each one (fully when small, otherwise just a prefix) and
 * fills in the real file type — and, for stored-sized ELF helpers, the full
 * ELF header/section/dynamic tables.
 */
export async function enrichZip(bytes: Uint8Array, zip: ZipInfo, opts: EnrichOptions = {}): Promise<ZipInfo> {
  const maxFull = opts.maxFull ?? 8 * 1024 * 1024;
  const sniffBytes = opts.sniffBytes ?? 64 * 1024;
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  for (const e of zip.entries) {
    if (e.isDir || e.method === 0 || e.magic) continue;
    if (e.method !== 8) {
      e.magic = `method ${e.methodName}`;
      continue;
    }
    const lo = e.localOffset;
    if (lo + 30 > bytes.length || dv.getUint32(lo, true) !== 0x04034b50) continue;
    const nl = dv.getUint16(lo + 26, true);
    const el = dv.getUint16(lo + 28, true);
    const start = lo + 30 + nl + el;
    const comp = bytes.subarray(start, Math.min(bytes.length, start + e.comp));
    const full = e.size <= maxFull;
    const data = await inflatePrefix(comp, full ? e.size : sniffBytes);
    if (!data || data.length === 0) continue;
    e.magic = sniffMagic(data);
    if (full && e.magic === "ELF") {
      const ab = data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength) as ArrayBuffer;
      e.nestedElf = parseElf(ab);
    }
  }
  return zip;
}

/* ------------------------------------------------------------------ strings */

export function extractStrings(bytes: Uint8Array, minLen = 6, maxStrings = 120000): string[] {
  const out: string[] = [];
  let start = -1;
  for (let i = 0; i < bytes.length; i++) {
    const c = bytes[i];
    const printable = c >= 32 && c < 127;
    if (printable) {
      if (start < 0) start = i;
    } else {
      if (start >= 0 && i - start >= minLen) {
        out.push(new TextDecoder().decode(bytes.subarray(start, i)));
        if (out.length >= maxStrings) return out;
      }
      start = -1;
    }
  }
  if (start >= 0 && bytes.length - start >= minLen) out.push(new TextDecoder().decode(bytes.subarray(start)));
  return out;
}

export function findEndpoints(strings: string[]): string[] {
  const set = new Set<string>();
  const re = /[A-Za-z0-9_./-]*api\/[A-Za-z0-9_./-]+/g;
  for (const s of strings) {
    const m = s.match(re);
    if (m) for (const x of m) set.add(x);
  }
  return [...set].sort();
}

export function formatBytes(n: number): string {
  if (!isFinite(n)) return "—";
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KiB`;
  if (n < 1024 ** 3) return `${(n / 1048576).toFixed(2)} MiB`;
  return `${(n / 1073741824).toFixed(2)} GiB`;
}
