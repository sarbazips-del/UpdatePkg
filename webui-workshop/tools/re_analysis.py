#!/usr/bin/env python3
"""Extract real, verifiable evidence from the Onix Hub v18 release artifacts.

Outputs JSON consumed by the RE workbench UI. Nothing here is hand-written data:
every field is parsed from the downloaded reference files.
"""
import json, os, struct, subprocess, hashlib, zipfile, datetime, re

REF = "/home/user/ref"
EXTRACT = os.path.join(REF, "extract", "PPSA01959")
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "data", "analysis.json")

EXPECTED = {
    "onix-hub.elf": "a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768",
    "PPSA01959.zip": "5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0",
}


def sha256(path, chunk=1 << 20):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(chunk)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def elf_parse(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"\x7fELF":
        return None
    (e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags,
     e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum,
     e_shstrndx) = struct.unpack_from("<HHIQQQIHHHHHH", data, 16)
    cls = {1: "ELF32", 2: "ELF64"}.get(data[4], "?")
    endian = {1: "little", 2: "big"}.get(data[5], "?")
    abi = {0: "System V", 9: "FreeBSD", 3: "Linux"}.get(data[7], "other(%d)" % data[7])
    etype = {1: "REL", 2: "EXEC", 3: "DYN", 4: "CORE"}.get(e_type, str(e_type))
    mach = {0x3E: "x86-64", 0x3: "x86", 0xB7: "AArch64"}.get(e_machine, hex(e_machine))

    shs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if off + 64 > len(data):
            break
        (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link,
         sh_info, sh_addralign, sh_entsize) = struct.unpack_from("<IIQQQQIIQQ", data, off)
        shs.append(dict(name_off=sh_name, type=sh_type, flags=sh_flags, addr=sh_addr,
                        offset=sh_offset, size=sh_size, link=sh_link, info=sh_info,
                        align=sh_addralign, entsize=sh_entsize))
    strtab = b""
    if 0 <= e_shstrndx < len(shs):
        s = shs[e_shstrndx]
        strtab = data[s["offset"]:s["offset"] + s["size"]]

    def nm(o):
        if o >= len(strtab):
            return ""
        e = strtab.find(b"\0", o)
        return strtab[o:e if e >= 0 else len(strtab)].decode("utf-8", "replace")

    STYPES = {0: "NULL", 1: "PROGBITS", 2: "SYMTAB", 3: "STRTAB", 4: "RELA", 5: "HASH",
              6: "DYNAMIC", 7: "NOTE", 8: "NOBITS", 9: "REL", 11: "DYNSYM",
              14: "INIT_ARRAY", 15: "FINI_ARRAY", 0x6ffffff6: "GNU_HASH"}
    sections = []
    for s in shs:
        sections.append(dict(name=nm(s["name_off"]), type=STYPES.get(s["type"], "0x%x" % s["type"]),
                             addr=s["addr"], offset=s["offset"], size=s["size"],
                             flags=s["flags"], align=s["align"], entsize=s["entsize"],
                             link=s["link"],
                             readable=(s["offset"] + s["size"] <= len(data))))

    needed, dyn_other = [], []
    for s in shs:
        if s["type"] == 6:
            dynstr = b""
            if s["link"] < len(shs):
                d = shs[s["link"]]
                dynstr = data[d["offset"]:d["offset"] + d["size"]]
            off = s["offset"]
            while off + 16 <= len(data) and off < s["offset"] + s["size"]:
                tag, val = struct.unpack_from("<QQ", data, off)
                off += 16
                if tag == 0:
                    break
                if tag == 1:
                    e = dynstr.find(b"\0", val)
                    needed.append(dynstr[val:e].decode("utf-8", "replace"))
                elif tag in (0x1e, 0x6ffffffb, 0x15, 0x6ffffff9, 0x17, 0x2):
                    dyn_other.append(dict(tag=hex(tag), value=val))

    imports, exports = [], []
    for s in shs:
        if s["type"] == 11:
            strs = b""
            if s["link"] < len(shs):
                d = shs[s["link"]]
                strs = data[d["offset"]:d["offset"] + d["size"]]
            n = s["size"] // 24
            for i in range(n):
                off = s["offset"] + i * 24
                if off + 24 > len(data):
                    break
                st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", data, off)
                e = strs.find(b"\0", st_name)
                name = strs[st_name:e].decode("utf-8", "replace")
                if not name:
                    continue
                typ = ["NOTYPE", "OBJECT", "FUNC", "SECTION", "FILE"][st_info & 0xf] if (st_info & 0xf) < 5 else "OTHER"
                bind = ["LOCAL", "GLOBAL", "WEAK"][st_info >> 4] if (st_info >> 4) < 3 else "OTHER"
                rec = dict(name=name, type=typ, bind=bind, size=st_size, value=st_value)
                (imports if st_shndx == 0 else exports).append(rec)

    build_id = None
    for s in shs:
        if s["type"] == 7 and s["offset"] + s["size"] <= len(data):
            blob = data[s["offset"]:s["offset"] + s["size"]]
            if b"GNU" in blob:
                j = blob.find(b"GNU")
                build_id = blob[j + 4:j + 20].hex()

    PTYPES = {1: "LOAD", 2: "DYNAMIC", 3: "INTERP", 4: "NOTE", 6: "PHDR", 7: "TLS"}
    segs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + 56 > len(data):
            break
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = \
            struct.unpack_from("<IIQQQQQQ", data, off)
        segs.append(dict(type=PTYPES.get(p_type, hex(p_type)),
                         flags=("R" if p_flags & 4 else "-") + ("W" if p_flags & 2 else "-") + ("X" if p_flags & 1 else "-"),
                         offset=p_offset, vaddr=p_vaddr, filesz=p_filesz, memsz=p_memsz, align=p_align))

    return dict(path=os.path.basename(path), size=len(data), sha256=sha256(path),
                ident=dict(cls=cls, endian=endian, abi=abi, type=etype, machine=mach,
                           entry=e_entry, phnum=e_phnum, shnum=e_shnum, build_id=build_id),
                sections=sections, segments=segs, needed=needed, imports=imports,
                exports=exports, dyn_other=dyn_other)


def strings_of(path, minlen=6):
    out = subprocess.run(["strings", "-n", str(minlen), path], capture_output=True, text=True).stdout
    return [s for s in out.splitlines() if s]


FEATURES = {
    "build_pkg": ["kraken", "sce_sys/param.json", "contentId", "GP5"],
    "ffpkg_ufs2": ["ffpkg", "ufs2"],
    "exfat_image": ["exfat", "upcase"],
    "ffpfs": ["ffpfs", "pfs"],
    "ffpfsc": ["ffpfsc", "pfsc"],
    "lz4_packs": ["lz4", "ampr_assets.index"],
    "zstd_packs": ["zstd", "ampr_zstd"],
    "oodle_kraken": ["oodle", "kraken"],
    "playgo": ["playgo"],
    "unpack": ["unpack"],
    "converter": ["convert", "xconv"],
    "patch": ["patch"],
    "update_pkg": ["update pkg", "previous update", "updatepkg"],
    "file_manager": ["file manager", "fm_"],
    "image_manager": ["image manager"],
    "game_info": ["cover", "icon0.png", "titlename"],
    "install_queue": ["install queue", "installer"],
    "resume_pause": ["resume", "pause"],
    "history": ["history"],
    "themes": ["theme", "accent"],
    "settings": ["settings.conf"],
    "languages": ["az-az", "tr-tr", "ru-ru", "ar-sa", "ja-jp", "zh-cn"],
    "auto_update": ["update.json", "new release"],
    "pairing": ["pairing", "pair"],
    "browser_capture": ["browser-capture", "ampr"],
    "archive_rar7z": ["rar", "7z", "unrar"],
    "crypto_sha": ["sha256", "sha3"],
    "aes_xts": ["aes-xts", "xts"],
    "ntfs": ["ntfs"],
    "notify_sound": ["scekernelsendnotificationrequest", "chime", "sound"],
    "native_ui": ["native_ui", "scepad"],
    "embedded_gui": ["index.html", "ps5-react", "quickjs"],
    "helper_elves": ["updater.elf", "relauncher", "pkg-installer", "lapy"],
    "sdk_pad": ["sdk_pad_on"],
    "sha_verify": ["verified", "verify"],
    "free_space": ["free space", "statfs"],
    "fat32": ["fat32"],
    "zip_archive": ["zip", "unzip"],
}

PATHS_RE = r"^/(?:data|mnt|user|app0|system|dev|tmp)[A-Za-z0-9/_.%-]*$"


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    elf_path = os.path.join(REF, "onix-hub.elf")
    zip_path = os.path.join(REF, "PPSA01959.zip")

    artifacts = []
    for name, p in (("onix-hub.elf", elf_path), ("PPSA01959.zip", zip_path)):
        h = sha256(p)
        artifacts.append(dict(name=name, size=os.path.getsize(p), sha256=h,
                              expected=EXPECTED[name], match=(h == EXPECTED[name])))

    main_elf = elf_parse(elf_path)
    strs = strings_of(elf_path)
    low = [s.lower() for s in strs]

    feature_evidence = {}
    for key, kws in FEATURES.items():
        hits, samples = 0, []
        for k in kws:
            kl = k.lower()
            for i, s in enumerate(low):
                if kl in s:
                    hits += 1
                    if len(samples) < 4 and strs[i] not in samples and len(strs[i]) < 200:
                        samples.append(strs[i])
        feature_evidence[key] = dict(hits=hits, keywords=kws, samples=samples)

    api_strings = sorted({m for s in strs for m in re.findall(r"[A-Za-z0-9_./-]*api/[A-Za-z0-9_./-]+", s)})
    path_strings = sorted({s for s in strs if re.match(PATHS_RE, s)})
    lang_strings = sorted({s for s in strs if re.match(r"^[a-z]{2}-[A-Z]{2}$", s)})
    compiler = sorted({s for s in strs if re.search(r"(prospero|clang|LLVM|SONY|SIE|prospero-llvm)", s, re.I)})[:24]

    entries = []
    with zipfile.ZipFile(zip_path) as z:
        for i, info in enumerate(z.infolist()):
            dt = "%04d-%02d-%02d %02d:%02d:%02d" % info.date_time
            kind = "dir" if info.is_dir() else "file"
            magic, nested = "", None
            if kind == "file":
                fp = os.path.join(EXTRACT, info.filename.split("/", 1)[-1])
                if os.path.isfile(fp):
                    with open(fp, "rb") as f:
                        head = f.read(16)
                    if head[:4] == b"\x7fELF":
                        magic = "ELF"
                    elif head[:8] == b"\x89PNG\r\n\x1a\n":
                        magic = "PNG"
                    elif head[:4] in (b"OTTO", b"\x00\x01\x00\x00", b"true", b"ttcf"):
                        magic = "OpenType/TrueType font"
                    elif head[:4] == b"\x4f\x15\x3d\x1d":
                        magic = "SCE container (PS5 eboot, 0x1D3D154F)"
                    elif head[:4] == b"\x54\x14\xf5\xee":
                        magic = "SCE container (PS5 PRX, 0xEEF51454)"
                    else:
                        with open(fp, "rb") as f:
                            chunk = f.read(1024)
                        try:
                            chunk.decode("utf-8")
                            magic = "UTF-8 text"
                        except UnicodeDecodeError:
                            magic = "binary"
                if magic == "ELF" and info.filename.split("/", 1)[-1] != "onix-hub.elf":
                    nested = elf_parse(fp)
                    if nested:
                        nested["imports"] = len(nested["imports"])
                        nested["exports"] = len(nested["exports"])
                        nested["sections"] = len(nested["sections"])
                        nested["strings"] = len(strings_of(fp))
                        nested["import_names"] = [s["name"] for s in elf_parse(fp)["imports"]] if False else None
                        nested.pop("import_names", None)
            entries.append(dict(i=i, name=info.filename, kind=kind,
                                method=("stored" if info.compress_type == 0 else "deflate" if info.compress_type == 8 else str(info.compress_type)),
                                comp=info.compress_size, size=info.file_size,
                                crc="%08x" % (info.CRC & 0xffffffff), date=dt,
                                magic=magic, nested=nested))

    unsafe = [e["name"] for e in entries if e["name"].startswith("/") or ".." in e["name"].split("/")]

    out = dict(
        generated=datetime.datetime.utcnow().isoformat() + "Z",
        artifacts=artifacts,
        elf=dict(size=main_elf["size"], sha256=main_elf["sha256"], ident=main_elf["ident"],
                 sections=main_elf["sections"], segments=main_elf["segments"],
                 needed=main_elf["needed"], imports=main_elf["imports"],
                 exports=main_elf["exports"], string_count=len(strs),
                 imports_count=len(main_elf["imports"])),
        feature_evidence=feature_evidence,
        api_strings=api_strings,
        path_strings=path_strings[:140],
        lang_strings=lang_strings,
        compiler=compiler,
        zip=dict(entries=entries, count=len(entries), unsafe=unsafe,
                 files=sum(1 for e in entries if e["kind"] == "file"),
                 dirs=sum(1 for e in entries if e["kind"] == "dir"),
                 total_uncompressed=sum(e["size"] for e in entries),
                 total_compressed=sum(e["comp"] for e in entries)),
    )
    with open(OUT, "w") as f:
        json.dump(out, f, indent=1, ensure_ascii=False)
    print("wrote", OUT, os.path.getsize(OUT), "bytes")
    print("imports", len(main_elf["imports"]), "exports", len(main_elf["exports"]))
    print("api strings", api_strings)
    print("zip entries", len(entries), "unsafe", unsafe)
    print("nested:", [(e["name"].split("/")[-1], e["nested"]["ident"]["abi"], e["nested"]["size"]) for e in entries if e["nested"]])


if __name__ == "__main__":
    main()
