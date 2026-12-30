# Onix Hub v18 — Reverse-Engineering & Reconstruction Report

**Target:** Onix Hub v18 for PS5 (title `PPSA01959`, payload `onix-hub.elf`)
**This tree:** a from-scratch, buildable reconstruction that reproduces the
reference server's HTTP API, its image/archive engines and its update flow,
verified by a 189-check smoke suite on host and a structurally valid PS5 ELF.

---

## 1. Sources and acquisition status

| Source | Status |
|---|---|
| Reference `onix-hub.elf` (12,758,744 B, sha256 `a7d72676…77768` per feed) | **Not obtained.** Every route to `release-assets.githubusercontent.com` fails at TLS handshake in the sandbox (`gh release download`, Assets API, direct curl — all `EOF`/`SSL_ERROR_SYSCALL`). `github.com`/`api.github.com` are reachable. |
| Reference `PPSA01959.zip` (28,051,066 B) | Not obtained (same CDN block). |
| Live `update.json` via GitHub API | ✅ Read (v18 feed: version/name/notes/url/app_url/sha256/size). |
| Reference repo (`abasow/onix-hub`) README + screenshots | ✅ Read (no binaries in repo). |
| GUI (`webui/index.html`, embedded) | ✅ Source of truth for all 74 API contracts; this tree serves it byte-for-byte. |
| Prior disassembly notes (in-tree comments: string addresses `call@0xa1a7`, error-code table, phase strings) | ✅ Carried from the earlier RE pass; reused as behavioural ground truth. |

Because the reference ELF itself could not be diffed, fidelity claims rest on
(1) the GUI's own contracts, (2) in-tree disassembly notes, and (3) the live
feed. Anything that could not be confirmed is marked **[INFERRED]** or listed
under *Known gaps* (§10) — nothing is silently faked.

## 2. Architecture

```
browser (webui/index.html, embedded blob)
   │  HTTP/JSON (74 endpoints)
httpd.c ── auth (local bypass / pairing token cookie) ── Range downloads
   ├─ api.c        system/pair/settings/fs/installs/status/update routing
   ├─ api_eng.c    build/unpack/fmls/pkginfo/batch worker/patchmap/playgo/lz4trace
   ├─ api_extra.c  size/info/image/arclist/dirs/… GUI-compat helpers
   ├─ job.c        live job state (progress/hold/cancel), resume journal, imgcache, DLC scan
   ├─ installq.c   background PKG-install queue
   ├─ update.c     update feed/apply/local/dismiss + autoload
   ├─ fm.c         file manager ops (worker + /api/fs/job) and mounts
   └─ engine/      exfat · pkg (FIH/PFS/CNT) · pack (LZ4/ZSTD) · zip · rar · sha3/sha256
platform_ps5.c    notify, SceAppInstUtil install/uninstall, user-id, home tile
```

Jobs run synchronously in the request thread (same response shapes as the
reference), but every engine reports progress through a shared callback, so
`/api/status` (served from other threads) is genuinely live.

## 3. Job system (status / hold / cancel)

- `eng_progress_cb` returns `int` (1 = continue, 0 = abort). All engines
  (exFAT, pack, PKG build/extract, ZIP, RAR) honour abort and remove partial
  outputs, failing with `err="cancelled"`.
- `/api/status` returns the live snapshot: `state, percent, stage, kind,
  result, pkg, elapsed_ms, log[], log_ts, held, held_idle, held_safe,
  src_changed, error_code, install/install_result, lastconv{seq,src,dst,ok,ms,result}`.
- `/api/cancel` sets the abort flag; the engine stops at the next callback and
  the job finishes with `error_code 60` (the GUI's CANCELLED class).
- `/api/hold` really pauses the job inside the progress callback
  (condition variable). Before pausing, a fingerprint of the source tree
  (total bytes, max mtime, file count) is taken; on `/api/unhold` the source
  is re-fingerprinted — if it changed, the job aborts with
  `src_changed:true` instead of building stale data (the GUI's "3 → 1" flow).
  `held_safe` is true while the worker is parked in the callback.
- Only one job runs at a time; a second build/unpack gets
  `409 "another job is already running"` (`error_code 60`).

## 4. Engines and formats

| Engine | Format produced/read | Notes |
|---|---|---|
| `pkg.c` | PS5 PKG: FIH header (0x10000) + PFS image + embedded CNT + SI with `playgo-chunk.crc` (CRC-32C/64 KiB) | CNT entries 0x20/0x80/0x100/0x200/0x1/0x10; SHA3-256 imagedigs; CBC entry decryption on extract; refuses encrypted/signed PFS. **Debug profile only** (see gaps). |
| `exfat.c` | exFAT image (writer from scratch) | Sparse-sized output, FAT reserved entries, upcase table + checksum `EXFAT_UPCASE_CHECKSUM`, boot checksum skipping sectors 106/107/112, backup boot sector. |
| `pack.c` | `ONIXLZP1` (LZ4) / `ONIXZSP1` (ZSTD) pack folders: `ampr_assets.index` + `ampr_assets-vol00.pak`, one frame per file | **Not byte-compatible with the reference AMPR container** (proprietary, no source). Round-trips perfectly with itself; `sce_sys` stays raw. |
| `zip.c` / `rar.c` | ZIP (miniz) create/extract/list/verify; RAR extract/list (dmc_unrar) | ZIP/RAR now have progress+abort variants; path-traversal guarded on extract. |
| `sha3.c` | SHA3-256 + SHA-256 (FIPS 180-4, vector-verified) | Used by PKG digests and update verification. |

## 5. Endpoint inventory (74 GUI routes)

**Real (fully functional):** build/xconv/convert, unpack, dlcbuild (separate
PKG per DLC + `DLC packages: N built…` result lines), fmls, pkginfo, info
(with real `dlc[]`), fmget (+image), fs ls/mkdir/op/upload/download/view/
read/size/dsz/image/imginfo/arclist/imgdl/pkginfo/pkgicon/staleparts/
mounts/roots/dirs/diagnostics/job, async archive batch (with cancel),
status (live), cancel/hold/unhold/logclear, installs queue, pair/settings/
lang/devices, shutdown, patchmap (real listing-based mapping), playgo
(language mask), lz4trace (real pack-index counts), imgcache
(store/clear/drop/list), resume journal (info/latest/drop/cache),
update (feed/apply/local/dismiss), autoload, dlstatus/fmgetstatus/
patchstatus shapes, fs/cancel, fmgetcancel.

**Honest non-implementations (documented, not faked):**
- `/api/patch` is **real at content level**: async worker extracts the
  image (dir/ZIP/RAR/PKG/exFAT), classifies each patch file against the
  image listing (exact archive-root prefix, suffix-vote prefix,
  by-basename fallback; same `/api/patchmap` core), applies
  replace/add (or dry-run counts, `strict`/`exact` gates), rebuilds the
  image in its original kind, and probes/verifies the result unless
  `noverify`. `/api/patchstatus` reports the same live counters/log the
  GUI polls; cancel works. What is **not** reproduced is the reference's
  proprietary frame-level delta chain (trusted keys/format) — inputs
  carrying `repack`/`lih` parameters are logged as ignored, never
  silently faked.
- Oodle compression (`comp=oodle`, `kraken` level): validated (−4..9) and
  echoed with an explicit `note`, but not applied — Oodle SDK is proprietary.
  LZ4/ZSTD are applied for real.
- Console-side update download: **http:// via raw sockets; https:// on
  the PS5 build via SceHttp2** (`libSceHttp2`/`libSceSsl`, signatures
  taken from the vendored SDK's own `samples/http2_get`, manual 3xx
  Location following for GitHub's redirecting release URLs). The PS5
  HTTPS path is implemented but **not verified on hardware** (none
  available) — every step checks return codes and fails honestly.
  The host build has no TLS: https gets an honest error and the GUI
  falls back to its browser-upload path, which works end-to-end here
  (`/api/fs/upload` → `/api/update/local` with sha256 check).
- NTFS/UFS2/FFPKG readers: not reproduced (documented in-tree).
- PKG signing profile: debug only; retail-signed output is out of scope.
- PlayGo chunk *count* of a source is reported as 0 = unknown (GUI then uses
  the settings fallback). The language mask is real.
- Autoload target directories (`/data/Y2JB`, `/data/homebrew/payloads`) are
  **[INFERRED]** conventions of the PS5 loaders, overridable via
  `ONIX_AL_Y2JB`/`ONIX_AL_PM` env vars. The mechanism (copy ELF + append
  `onix-hub.elf` to `autoload.txt`, GUI error codes −1..−6, already-exists
  code 1) follows the GUI strings exactly.

## 6. Update service

- The browser fetches `update.json` from GitHub and POSTs the raw text to
  `/api/update/feed`; the server parses version/name/notes/url/app_url/
  sha256/size, persists dismiss state, and computes `available` (feed
  version > running version), `forced` (dismissals ≥ server-side
  `maxDismiss = 3` for that version), `notesL` (raw localized object),
  `alTargets/alInstalled/alMissing` bits (1 = Y2JB, 2 = Payload Manager).
- `state`: 0 none · 1 available · 4 applying · 5 ready (`appDone` in app mode).
- `/api/update/local`: verifies the staged `<datadir>/onix-hub.elf.new`
  against the feed sha256 → state 5 (mismatch rejects and deletes the file).
- `/api/update/apply` (ELF): http download to the staged path + sha256 check
  in a worker thread. `?mode=app&delicon=1`: downloads `PPSA01959.zip`,
  extracts into the homebrew folder, optionally deletes the ELF-created
  home tile (`/user/app/ONIXH0001`) so the real app opens.
- After state 5 in ELF mode the GUI reloads expecting a fresh payload; in
  this build the staged file is the deliverable and the operator/loader
  re-sends it (no self-re-exec is faked).

## 7. Resume journal & image cache

- With `ccache=1`, a build/unpack writes `<datadir>/cache/journal-<kind>-<sha256(kind␊source)>.json`
  containing `{kind, source, out, name, t, body}` (raw form body). Success
  deletes it; failure/cancel keeps it so the GUI can offer resume.
- `/api/resumeinfo|resumelatest|resumedrop` read/drop these; `jobraw` is the
  JSON string the GUI replays field-by-field. `/api/resumecache` reports
  journal + partial-output bytes; `clear` refuses (409) while a job runs and
  only deletes partial outputs inside our own data dir.
- PKG icons extracted for `/api/fs/pkgicon` and `/api/image` are stored in
  `<datadir>/imgcache` keyed by sha256(path|size|mtime); later hits skip the
  full extraction. `/api/imgcache[/clear|/drop]` manage it.

## 8. Builds

| Target | Command | Result |
|---|---|---|
| Host | `make host` | `onix-hub-host` (gcc, Linux) |
| PS5 (normal) | `make ps5` with a working prospero-clang/LLVM bindir | `onix-hub.elf` |
| PS5 (fallback) | `make ps5` auto-falls back to Zig when prospero's LLVM is unusable (`PS5_USE_ZIG=yes\|no` to force) | see below |

The Zig fallback compiles objects with `zig cc -target x86_64-freebsd -fPIC
-fno-stack-protector -fno-plt -femulated-tls`, then links with `zig ld.lld`,
the SDK linker script, exactly one SDK `crt1.o`, `-z max-page-size=0x4000`,
`--hash-style=gnu`, and patches `EI_OSABI=9` (FreeBSD). Gotchas found the
hard way: zig's one-shot link drags in a conflicting `crt1`; non-PIC objects
fail the SDK script; including `crt1.o` twice duplicates `payload_exit`;
the multi-MB generated GUI blob must be compiled at `-O0` (zig cc segfaults
at `-O2` on it); locale ctype macros pull `_ThreadRuneLocale` TLS — payload
code avoids them (ASCII-only casing in `fpt_hash`).

**Current PS5 artifact:** 9,157,928 B, ELF64 x86-64, OSABI FreeBSD (9),
PIE, sha256 `30b45944f0ed0f0d7d7ba967e098fe428c4685350d97e37647523a9bb9476cd8`.
Reference (feed): 12,758,744 B, sha256 `a7d72676…77768` — *not obtained.*
Hardware execution is **unproven** (no PS5 available in the sandbox);
structural properties (headers, imports, entry) were verified with
readelf/nm.

## 9. Verification

- `make host && bash tools/smoke_test.sh` → **PASS=189 FAIL=0**, covering:
  GUI byte-exact serving; pairing (incl. LAN unauth rules, notify-failure
  paths, second-instance port fallback); settings validation (chunks,
  32-char passcode); engine round-trips (exFAT/PKG/LZ4/ZSTD/ZIP/RAR, CRC
  verify); **live job tests** (status during a 2.5 GiB exFAT build, hold
  freezes percent, unhold resumes, cancel stops with cleanup + error 60,
  resume journal lifecycle); DLC build + SKIP on re-run; imgcache hit/drop;
  install queue; update feed/dismiss/forced/local/console-http-apply/
  autoload; patchmap exact/prefix/exFAT; playgo mask; lz4trace counts;
  **real patch apply** (dry-run counts, no-touch guarantee, dir
  replace+add, auto-prefix, by-name fallback with explicit-prefix
  precedence, patchmap `tops`/`files` live-preview fields, exFAT
  rebuild with verify, patchcancel);
  **fmop inside images** (rename/mkdir/delete in exFAT/ZIP/PKG via
  extract → edit → rebuild → atomic replace; `..` escape rejected);
  fs/ls `fast=1` no-stat listing; recursive chmod (`rec=1`); pkgicon
  `pic=0`/`pic=1` (icon0/pic0); `dlcemu` accepted with an honest note;
  **corruption robustness** (truncated exFAT / garbage / broken-ZIP
  inputs get clean errors and the server stays alive); symlink-escape
  and outside-root upload rejections.
- Crypto vectors: `sha256("abc")=ba7816bf…20015ad`,
- **AddressSanitizer + UBSan** full-suite run (`-fsanitize=address,undefined
  -fno-sanitize-recover=all`, leak detection off for the long-running
  server): **PASS=189 FAIL=0**, zero sanitizer reports. It caught one
  real bug the release build tolerated: `qsort(NULL, 0, …)` on empty
  PFS directories in `scan_dir` (pkg.c) — now guarded.
- **Endpoint audit against the GUI source** (`webui/index.html`): all
  73 distinct `/api/...` paths the GUI calls are implemented
  server-side (0 missing). Server-only extras: `/api/system`,
  `/api/fs/diagnostics`, `/api/uninstall`, `/api/fs/uninstall`,
  `/api/control/quit`.
  `sha256("")=e3b0c442…f4c8595`, `sha3-256("abc")=3a985da7…11431532`.

## 10. Known gaps (explicit)

1. Reference binaries unavailable (CDN TLS block) — no byte-level diff was
   possible; all formats above are reconstructions from GUI/disassembly notes.
2. AMPR container not reproduced (proprietary); replaced by documented
   ONIXLZP1/ONIXZSP1 which round-trips with itself only.
3. Oodle Kraken/Mermaid/Leviathan not reproduced (validated + noted only).
4. The reference's proprietary frame-level delta-patch chain
   (trusted keys/format) is not reproduced; content-level patching
   (extract → classify → replace/add → rebuild → verify) is real.
5. TLS exists only in the PS5 build (SceHttp2), implemented but not
   hardware-verified; the host build is http-only and https gets an
   honest error with the browser-upload path as fallback.
6. NTFS reader, UFS2/FFPKG image support: not reproduced.
7. PKG output is debug-profile only.
8. PlayGo source chunk-count unknown (0); language mask is real.
9. Autoload directory constants are inferred (env-overridable).
10. No PS5 hardware test; PS5 ELF verified structurally only.
11. No native-UI rewrite (reference UI is the embedded web GUI, kept).
12. `dlcemu=0` game-PKG DLC-emulator stripping is accepted and noted in
    the build response, not reproduced (the exact exclusion set lives
    in the unavailable reference binary).

## 11. Reproduce

```sh
pip install --break-system-packages -r requirements-build.txt   # pycryptodome (GUI blob)
pip install --break-system-packages ziglang                      # PS5 fallback toolchain
make sdk && make ps5                                             # -> onix-hub.elf
make host && bash tools/smoke_test.sh                            # -> PASS=189 FAIL=0
```
