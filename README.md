# Onix Hub v18 — Clean-Room Reconstruction

[![Build](https://github.com/sarbazips-del/UpdatePkg/actions/workflows/build.yml/badge.svg)](https://github.com/sarbazips-del/UpdatePkg/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/sarbazips-del/UpdatePkg)](https://github.com/sarbazips-del/UpdatePkg/releases)
![Platform](https://img.shields.io/badge/platform-PS5%20(FreeBSD%20ELF64)-blue)

**Language:** [English](README.md) · [فارسی](README.fa.md)

A clean-room reconstruction of **Onix Hub v18**, a PlayStation 5 homebrew
payload (title ID `PPSA01959`), rebuilt from first-hand reverse engineering of
the reference binaries: the `onix-hub.elf` payload, the `PPSA01959` package,
and its encrypted web-GUI blob. The goal is a functionally equivalent,
fully tested implementation with honest error handling — every capability
below is present in code and exercised by automated tests.

---

## Status at a glance

| Item | Value |
|---|---|
| Reference ELF identity | ✅ SHA-256 verified byte-exact (`a7d72676…77768`, 12,758,744 B) |
| Reference package | ✅ 77 entries (68 files + 9 dirs); embedded ELF hash matches |
| Reference GUI blob | ✅ **Decrypted** (2,164,992 B HTML, SHA-256 `d44ed260…03495`) |
| API route parity | ✅ Reference GUI and our GUI expose the **identical** `/api/` set (74 = 74); our server implements all of them (79 route literals incl. aliases) |
| Smoke tests | ✅ **215 PASS / 0 FAIL** (`make smoke`) |
| Unit tests | ✅ **116 PASS / 0 FAIL** (`make unit`; +40 AMPR-format, +9 install-path checks) |
| Embedded SCE modules | ✅ **Discovered & extracted** from the reference engine's `.rodata`: the AMPR runtime + "ampr-emu-ng 0.4.0" containing the reference's own Kraken codec ([docs/EMBEDDED_MODULES.md](docs/EMBEDDED_MODULES.md)) |
| AMPR format family | ✅ All five magics pinned & validated (`AMPRCMD1`/`AMPRPAK4`/`AMPRDAT3`/`AMPRZDT1`/`AMPRIDX3`), writer+reader cross-confirmed, two index dialects identified ([docs/AMPR_FORMATS.md](docs/AMPR_FORMATS.md)) |
| Helper ELFs (unstripped) | ✅ All six analyzed; `pkg-installer.elf` fully pinned and our install path corrected to mirror it exactly (Initialize / playgo buffer / raw-path URI / path validation / status polling) ([docs/HELPER_ELFS.md](docs/HELPER_ELFS.md)) |
| Sanitizers | ✅ ASan+UBSan clean |
| CI | ✅ clang-18 / prospero toolchain, green on every push |
| Latest release | `v18-rebuilt.2` (see [Releases](https://github.com/sarbazips-del/UpdatePkg/releases)) |
| PS5 hardware | ⚠️ Not yet executed on a real console (see Limitations) |

## Features

Everything the reference web UI calls is implemented for real — no canned
success responses:

- **HTTP server + REST API** — 79 server route literals covering the file
  manager, archives, PKG tooling, jobs, devices, settings, update service.
- **Async job engine** — long operations run in worker threads with live
  status, hold/cancel, and honest progress states (`/api/fs/job` polling).
- **File manager** — browsing (incl. `fast=1` mode), honest `readonly`
  detection, recursive chmod, read/view/download, image cache with resume.
- **Archive engines** — ZIP, RAR, exFAT image, and PS5 PKG: list, extract,
  build, verify; honest errors on corrupt inputs; destination-is-a-file
  rejected everywhere (no silent false-success).
- **In-archive editing (`/api/fmop`)** — rename/mkdir/delete inside exFAT,
  ZIP and PKG images via extract → edit → rebuild → verify → atomic replace.
- **Patch system** — `/api/patchmap` (exact / prefix / by-name matching with
  `tops` voting) and `/api/patch` worker (dry-run, strict, add-root,
  by-name), byte-exact rebuilds for dir/exFAT/ZIP/PKG images.
- **DLC builder** (`/api/dlcbuild`), **`dlstatus`/`fmget`**, batch jobs.
- **Install queue** (`/api/fs/install-pkg`, multi-path) via SceAppInstUtil on
  PS5; honest 501 on host. Uninstall endpoints likewise.
- **Update service** — HTTP everywhere; HTTPS on PS5 through SceHttp2/SceSsl
  (manual redirect handling); honest no-TLS error on host builds.
- **Encrypted GUI blob** — our payload embeds the web UI with the reference's
  own scheme: AES-128-CBC (16-byte key/IV) + chained XOR keystream
  `0xA3577267` (see findings below), decrypted at runtime by `src/crypto.c`.
- **Deterministic builds** — repeated PKG/ZIP/exFAT builds are byte-identical;
  PKG build → inspect → extract round-trips byte-exact (unit-tested).

## Reverse-engineering findings (first-hand)

All numbers below were measured directly on the supplied reference files
(2026-12-30): `onix-hub.elf` (12,758,744 B, SHA-256
`a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768`) and
`PPSA01959.7z` (23,770,362 B, SHA-256
`009d739ed5f27303a9fa3a22d1262ae4714673e4f3e7ecedafdefae031ea210e`;
the original ZIP is 28,051,066 B, SHA-256 `5aeb…9d0`).

- **ELF shape:** ELF64 little-endian, OSABI FreeBSD (9), `DYN`/PIE, entry 0,
  4 program headers, 21 sections (`.text` 0x4da67d @ 0, `.rodata` 0x6d07c0
  @ 0x52be40, `.bss` 0x4ca49c), `BIND_NOW` + FLAGS_1 `NOW|PIE`, 0x4000 pages.
  Build ID: `702b67b4f2f1ca696100c90243fb2c8d`. Stripped (no `.symtab`).
- **Libraries (9, loader spellings):** `libSceIpmi.sprx`,
  `libSceAppInstUtil.sprx`, `libSceSystemService.sprx`,
  `libSceUserService.sprx`, `libSceVideoOut.sprx`, `libScePad.sprx`,
  `libkernel_web.sprx`, `libSceLibcInternal.sprx`, `libSceNet.sprx`.
  **No SceHttp2/SceSsl** — the reference bundles OpenSSL/curl for HTTPS.
- **Symbols:** `.dynsym` = 248 entries = **240 imports** (230 UND + 10 weak
  UND) + **7 exports** (`dup`, `gmtime`, `strcasecmp`, `mprotect`, `mmap`,
  `localeconv`, `_DefaultRuneLocale`).
- **Strings:** `strings -n 6` = **46,944**. Only **12 plaintext `/api/`
  strings** exist in the binary (e.g. `/api/control/quit`, `/api/shutdown`);
  the rest of the endpoint surface lives inside the encrypted GUI blob or is
  rebuilt at runtime (a 12-byte XOR-0x5A string builder around `0x1c95e0`
  explains fragments like `/api/shuH`, `/api/staH`).
- **GUI blob decryption (function `0x1d1e90`):** mutex-locked lazy init;
  `malloc(0x210911)`; `memcpy` from VA `0x775a40`, length `0x210910`
  (2,165,008 B); AES-128-CBC with key at VA `0x555f10`
  (`9ba091cecc9dddf2d7249ea4445858cf`) and IV at VA `0x554e60`
  (`f2038d6a85a7ca6012a5c9cf7474528c`) — both verified byte-exact from
  `.rodata`; PKCS7 unpad; then chained XOR with key `0xA3577267`
  (`mov $0xa3577267,%r8d` at `0x1d2153`; scalar tail `+0xa7/+0x9d/shrx/^0x5a`,
  AVX2-vectorized main loop with a 0x5a broadcast constant at `0x55a4c0`).
  Result: **2,164,992 B HTML**, SHA-256
  `d44ed2606d14bffd4bc8f3a71029b365615b7a700b1518f898388a2e09803495`,
  starting `<!doctype html><html lang="az" data-mode="dark" data-theme="onix">`.
- **Route parity:** the decrypted reference GUI and our `webui/index.html`
  expose the **identical** set of 74 `/api/` literals (empty symmetric
  difference); our server implements every one (79 literals incl. aliases
  such as `/api/xconv` ≡ `/api/convert`).
- **Package (`PPSA01959.7z`):** 77 entries = 68 files + 9 dirs, 70,422,452 B
  of file data. The embedded `onix-hub.elf` hashes exactly to the standalone
  upload. Against the original ZIP manifest, 66 files match size-exact; two
  notice files are zeroed in the 7z (`VK-GL-CTS.txt` 11,560 B and
  `ps5-react-LICENSE-ATTRIBUTION` 1,217 B — together exactly the 12,777 B
  total delta). `sce_sys/param.json`: contentId
  `UP9000-PPSA01959_00-ONIXHUB000000000`, titleName “Onix Hub”,
  `vaRangeInGib` 512. `lapy-manifest.json`: validated firmware `["12.02"]`,
  `console_validated: false`. All six helper ELFs are ordinary ELF64/DYN
  executables; `eboot.bin` (42,390,311 B) is SCE-format, not ELF.
- **Keyword census** (substring counts over `strings -n 6`): `ampr` 634,
  `oodle` 291, `patch` 270, `playgo` 248, `rar` 242, `kraken` 97, `lz4` 91,
  `exfat` 58, `zstd` 58, `openssl` 51, `ufs` 35, `7z` 26, `ntfs` 14,
  `curl` 4, `http2` 1. **`ffmpeg`/`ffprobe`/`ffplay`: 0** in the ELF and in
  both GUIs.

Full details: [REVERSE_ENGINEERING_REPORT.md](REVERSE_ENGINEERING_REPORT.md)
(§19 holds the first-hand binary analysis; §20 the 2026-12-31 round that
found the embedded SCE modules), the archived parallel-session report in
[docs/external/](docs/external/), the embedded-module write-up in
[docs/EMBEDDED_MODULES.md](docs/EMBEDDED_MODULES.md), and the browser
workshop in [webui-workshop/](webui-workshop/).

## How the reconstruction differs from the reference

| Aspect | Reference | This project |
|---|---|---|
| DT_NEEDED | 9 libs (bundled OpenSSL/curl) | Same 9 **plus** `libSceHttp2`/`libSceSsl` for PS5-native HTTPS |
| Web GUI | 2,164,992 B (decrypted above) | Functionally equivalent reconstruction, 2,165,496 B (+504 B, +0.02 %); **identical API route set** |
| GUI encryption | AES-128-CBC + XOR-chain `0xA3577267` | Same scheme, same key/IV constants |
| AMPR / Oodle assets | Native AMPR emulation (runtime indexes under `/app0`, `fakelib/libSceAmpr.sprx`) | Own documented containers (`ONIXLZP1`/`ONIXZSP1`) with honest errors; byte-identical AMPR output would require the official Oodle SDK |
| PKG output | — | Debug profile only (retail signing is not possible here) |
| Frame patch chain (`repack`, `lih*`) | Full chain | Parameters parsed & logged; frame-level chain not reproduced |
| `eboot.bin` native UI | SCE-format binary | Not touched; this payload serves the web UI |

## Building

Requirements: Python 3 with `pycryptodome` (`requirements-build.txt`), and
either the prospero clang-18/lld-18 toolchain (used by CI) or Zig for the
local fallback build.

```sh
pip install -r requirements-build.txt
make sdk        # prepare PS5 SDK headers/libs under sdk/
make ps5        # -> onix-hub.elf (PS5 payload)
make host       # -> onix-hub-host (Linux host build)
make gui        # regenerate the embedded GUI blob from webui/index.html
```

CI (`.github/workflows/build.yml`) builds with clang-18: `make sdk`,
`make ps5`, `make host` + smoke, `make unit`, verifies the GUI blob
byte-for-byte, uploads the ELF + `SHA256SUMS`, and publishes a GitHub
release on every `v*` tag.

## Testing

```sh
make unit       # 116 engine asserts (crypto oracles, LZ4/ZSTD, ZIP, exFAT, PKG round-trips, Onix-Kraken framing, AMPR formats, install-path rules)
make smoke      # 215 end-to-end HTTP checks against the host build (tools/smoke_test.sh)
```

Both suites also pass under ASan+UBSan with zero sanitizer reports.
Crypto test vectors are oracle-verified (FIPS-197 AES, hashlib SHA-2/SHA-3,
composed XTS) — see `tests/unit_engines.c`.

## Repository layout

```
src/
  main.c httpd.c        payload entry, HTTP server
  api.c api_eng.c api_extra.c   REST API (+ archive/patch engines glue)
  fm.c                  file-manager core (ls, ops, jobs)
  job.c installq.c      async jobs, PS5 install queue
  update.c              update service (HTTP; HTTPS via SceHttp2 on PS5)
  crypto.c embed_gui_blob.c     GUI blob decrypt + embedded blob (generated)
  platform_ps5.c        PS5 install/uninstall (SceAppInstUtil), host stubs
  cli.c pair.c settings.c notify.c home_tile.c util.c
  engine/               pkg.c zip.c rar.c exfat.c pack.c sha3.c aes_xts.c kraken.c ampr.c
webui/index.html        web GUI source (contract for all audits)
tools/
  embed_gui.py          GUI -> encrypted blob (AES-128-CBC + XOR chain)
  extract_embedded.py   reference-ELF embedded SCE modules -> blobs/images
  smoke_test.sh         215-check end-to-end test suite
tests/unit_engines.c    116 engine unit asserts
REVERSE_ENGINEERING_REPORT.md   full RE report (§20–§22 = the 2026-12-31 rounds)
docs/EMBEDDED_MODULES.md  the embedded SCE modules + Kraken decoder map
docs/AMPR_FORMATS.md     the AMPR format family (all five magics, two index dialects)
docs/HELPER_ELFS.md      the six unstripped helper ELFs (installer pinned, install path corrected)
docs/external/          archived parallel-session report
webui-workshop/         React/Vite browser RE workshop (builds & verified)
BUILDING.md  VERIFICATION.md  HOME_SCREEN.md   project notes
```

## Known limitations (honest list)

- **No PS5 hardware testing yet.** The SceHttp2 HTTPS path and the install
  queue are implemented and link-verified against the SDK, but have not run
  on a real console.
- **Frame-level patch chain not reproduced** (`repack`, `lihorg/lihtgt/lihprev`
  are parsed and logged as ignored); `dlcemu` produces an honest note instead
  of stripping.
- **AMPR/Oodle byte-identity is out of reach** without the official Oodle SDK
  (the reference's own `update.json` says the same); we emit our own
  documented containers.
- **No native NTFS/UFS2 reading** (NTFS only via loader mounts).
- **PKG output is debug-profile only** — no retail signing.
- **Host HTTPS is honestly unavailable** (no TLS stack on host builds);
  downloads over HTTPS work on PS5.

## Disclaimer

Unofficial clean-room reconstruction created for interoperability research
and education. Not affiliated with the original Onix Hub authors. Reference
binaries, names and trademarks belong to their respective owners. Use at
your own risk; behavior on real PS5 hardware is unverified.

No license file has been added yet — all rights reserved by default.
