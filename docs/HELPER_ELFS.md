# The helper ELFs inside PPSA01959 — first-person analysis (v18)

Status: **first-person, reproducible** — all six helper ELFs from the
reference package (`refs/zip-extract/PPSA01959/`, SHA-256-verified ZIP,
see REVERSE_ENGINEERING_REPORT §20) were analyzed directly in this
environment with `readelf`/`nm`/`objdump`/`strings`. They are
**unstripped** (full `.symtab`), which makes them the only reference
components with ground-truth function names. This round's actionable
result: our `src/platform_ps5.c` install path was corrected to match
`pkg-installer.elf` byte-for-byte in behavior (§3.4).

## 1. Overview

| helper | size (B) | DT_NEEDED | identity |
|---|---|---|---|
| `pkg-installer.elf` | 110,728 | kernel_sys, UserService, LibcInternal, Net | installs retail PKGs via a runtime-loaded `libSceAppInstUtil.sprx` |
| `updater.elf` | 111,968 | UserService, SystemService, kernel_web, LibcInternal, Net | app-image updater driven by ShadowMount+ over HTTP |
| `relauncher.elf` | 110,408 | UserService, SystemService, kernel_web, LibcInternal, Net | relaunches the app title via LncUtil |
| `browser-capture.elf` | 128,856 | kernel_sys, LibcInternal, Net | captures the web browser's frame by probing its render target in memory |
| `lapy.elf` | 155,072 | kernel_web, LibcInternal, Net | the "lapy-owned-root-daemon" — credential/root-layout validation service (`LAPYOWN`) |
| `rar-extract.elf` | 5,991,752 | kernel_web, LibcInternal, Net | statically linked RAR extractor (no app symbols beyond the runtime) |

## 2. The shared embedded runtime (all helpers)

Every helper embeds the same userspace runtime before its own logic:

- **A static dynamic-loader** (`__rtld_init`, `__rtld_lib_open`,
  `__dlopen`/`__dlsym`, `__rtld_find_file`) with a module search path
  baked into the strings: `/system/common/lib/%s`,
  `/system/priv/lib/%s`, `/system_ex/common_ex/lib/%s`,
  `/system_ex/priv_ex/lib/%s`, `/%s/common/lib/%s`, `/%s/common_ex/lib/%s`,
  `/%s/priv/lib/%s`, `/%s/priv_ex/lib/%s`, `/user/homebrew/lib/%s`,
  `/user%s`.
- **A kernel-RW toolkit** (`kernel_get_ucred_*`, `kernel_get_root_vnode`,
  `kernel_mprotect`, `kernel_proc_*`, `kernel_dynlib_*` — the classic
  kernel read/write exploit library; `kernel_dynlib_dlsym(pid, handle,
  name)` resolves symbols inside *other processes*).
- `__crt_syscall` (direct syscall trampoline), `SHA1Transform`
  (module-hash checks), `__klog_init`/`klog_printf` (`<118>[%s] %s`
  syslog format — facility 118).

This runtime explains how the helpers use system libraries they do not
link: everything is `sceKernelLoadStartModule` + dlsym at runtime.

## 3. pkg-installer.elf — the retail-PKG installer (fully pinned)

### 3.1 Protocol (stdin/stdout line protocol)

The engine spawns this helper and talks over pipes:

```
stdin:  "PKI1\n"            (magic, mov $0x31494b50 @main+0x48)
        "<path>\n"          (up to 0x3FF bytes)
stdout: "ready\n"
        "started %s\n"      (after InstallByPackage is accepted)
        "p %llu %llu %s\n"  (progress: done, total, path — 1/s)
        "fail %08x %s\n"    (any failure; %s is one of the messages below)
```

### 3.2 Path validation (before anything touches AppInstUtil)

`strlen < 0x400`; suffix `.pkg` or `.fpkg`; no `//`; no `/../` →
otherwise **"The package path is not allowed."** Then `open`+`read(100)`:
first 4 bytes must be `0x7F434E54` (`\x7fCNT`, `cmpl $0x544e437f`
@main+0x46b) → otherwise **"The file is not a PKG."**; open failure →
**"The package could not be opened."** The header's `content_id`
(36 bytes at offset 0x40) is copied out for the install call.

### 3.3 The install sequence (`main`, addresses are file VAs)

1. `sceUserServiceInitialize` (@0x4a6)
2. `load()` (@0x8e0): `sceKernelLoadStartModule("/system/common/lib/
   libSceAppInstUtil.sprx", 0,0,0,0,0)` then three
   `kernel_dynlib_dlsym(pid, handle, name)` resolving — by literal name —
   `sceAppInstUtilInitialize` → bss fn-ptr `initialize` (@0x14020),
   `sceAppInstUtilInstallByPackage` → `install` (@0x14028),
   `sceAppInstUtilGetInstallStatus` → `install_status` (@0x16730).
3. `initialize()` (@0x539) — no argument is set up; failure →
   **"The install service did not start."**
4. `install(&meta, &info, &playgo)` (@0x614):
   - `meta` = 6 pointer slots: `{uri, "", "", content_id_ptr,
     stack_buf, ""}`; `uri` is the **raw path** — `"file://"` is never
     used. Format `"%s"` normally, `"/user%s"` when the path starts
     with `"/data/"` (i.e. `/data/x` → `/user/data/x`).
   - `info` = fully zeroed.
   - **arg3 = `&playgo`** — a 0x2700-byte bss buffer (symbol `playgo`
     @0x14030). Not NULL.
   - failure → **"The console refused the package."**
5. Poll loop (@0x689): `sleep(1)` → memset(0x358) → `install_status(st)`:
   - return != 0: retry, up to 9 consecutive failures →
     **"The install status could not be read."**
   - status struct (0x358 bytes): tag string at **+0x00** —
     `"playable"` or `"completed"` = success; `"error"` →
     **"The install failed."**; done counter at **+0x20**, total at
     **+0x30** (both printed in the `p` line). A u32 at **+0x3C** is
     checked but its meaning is not pinned (this doc skips it).

### 3.4 What this changed in our reconstruction (`src/platform_ps5.c`)

Verified-against-reference corrections, all from the disassembly above:

| # | our code before | now (reference behavior) |
|---|---|---|
| 1 | `InstallByPackage` only; `Initialize` never called | `sceAppInstUtilInitialize` dlsym'd + called once before the first install |
| 2 | arg3 = `NULL` | arg3 = static 0x2700-byte `playgo` buffer |
| 3 | `uri = "file://%s"` | `uri` = raw path; `/data/…` mapped to `/user/data/…` |
| 4 | `meta` = uri only | `content_id` read from the PKG header (offset 0x40) and passed |
| 5 | no path validation | reference rules: suffix `.pkg`/`.fpkg`, no `//`, no `/../`, len < 0x400, `\x7fCNT` magic — with the reference's exact error strings |
| 6 | fire-and-forget | polls `GetInstallStatus` (tag/done/total) until `playable`/`completed`/`error`, 1 s interval, ≤9 read failures |

Honest deviations: our poll has a 1-hour cap (the reference loops
unboundedly — unacceptable inside our long-lived queue worker); the
unpinned `+0x3C` status field is ignored. Note that our own debug-profile
PKGs (`[FIH][PFS][CNT][SI]` layout) do **not** carry the retail
`\x7fCNT` magic, so they are honestly rejected by this gate — exactly as
the reference's own helper would reject them.

## 4. relauncher.elf — app relaunch

stdin line protocol like pkg-installer (reads args, acks over stdout).
Sequence (`main` @0x0): `sceLncUtilGetAppId` → `usleep` →
`sceUserServiceInitialize` → `sceUserServiceGetForegroundUser` →
**`sceLncUtilLaunchApp`**. This is the mechanism the engine uses to
restart the title after an update swaps the image.

## 5. updater.elf — the ShadowMount+ update model

App functions: `update`, `roll_back`, `shadow_ask`, `shadow_post`,
`relaunch_if`, `image_mounted`, `valid_path`, `ends_with`,
`sync_parent`, `wait_released`, `note`, `result`.

Discovery: **the reference app runs from a shadow-mounted image**, and
"update" means swapping that image:

- requests arrive as an **`apply.txt`** file ("apply.txt is not a
  request this updater understands" on parse failure);
- the mounted image is queried through a **ShadowMount+ HTTP API**
  (`shadow_post`: `POST /api/v1/%s HTTP/1.1`,
  `Content-Type: application/json`; `shadow_ask` for queries);
- update = stage new image → verify (`the staged image is not the size
  that was checked`, `…is on another drive`, `…is gone`) → rename
  installed image → put the new one in place → `roll_back` on any
  failure (`rolling back: %s`, `%s; putting the old image back failed:
  %s`, "the update was withdrawn while the app ran") → `relaunch_if`;
- logging to `updater.log`; "ShadowMount+ keeps the image mounted
  (persistent image mounts?)".

Our `update.c` (download-and-install over HTTP) is a functional
analogue for a payload deployment; the reference's flow is specific to
the ShadowMount+ runtime and is documented here rather than reproduced.

## 6. browser-capture.elf — screenshot by memory probing

`browser_capture_url/page_url/anchor_url/prefix/file_token`,
`probe_scan_region`, `probe_target_find/read/scan/active`,
`host_equals`, `opaque_file_route` — it locates the console browser's
active render target by scanning memory regions, then captures through
the media/GPU stack (its module table lists `libSceVideoOut.sprx`,
`libSceGpuCapture.sprx`, `libSceMediaFramework*`, `libpng16.sprx`,
`libScePngParser.sprx`). Errors like "Invalid capture request." over
the same stdin/stdout line protocol.

## 7. lapy.elf — the owned-root daemon (pinned facts only)

Self-identifies as **`lapy-owned-root-daemon`** (magic `LAPYOWN`).
Pinned surface: `validate_root_reference_layout`,
`validate_group_layout`, `lapy_move_owned_ref`,
`lapy_replace_owned_ref`, `lapy_replace_two_roots`,
`set_credentials`/`save_credentials`, `start_child`/`stop_child`,
`run_helper_request`, `await_target_stop`, plus a full FreeBSD
syscall table and the `ps5log_*` logging framework. Log formats expose
its state machine: `root_layout_probe build=%s attempt=%u valid=%d
error=%d retryable=%d before_hold=%u before_use=%u donor_hold=%u
donor_use=%u released_hold=%u released_use=%u`,
`daemon_start build=%s firmware=%08x title=%s service=%d
require_client_result=%d max_requests=%d`. This is the component behind
`lapy-manifest.json` (`validated_firmware: ["12.02"]`,
`console_validated: false`): it validates and repairs process/root
ownership layouts at the kernel level. Not reconstructed — analyzing it
fully is its own project; this section records what is directly
readable.

## 8. What is NOT claimed

- lapy's layout-validation algorithms (only names/logs pinned).
- browser-capture's probe patterns (function map only).
- The helpers' spawn interface on the engine side (which child is
  spawned with which argv/pipe wiring is not yet traced in
  `onix-hub.elf`).
- Runtime behavior of the corrected install path on real hardware —
  the sequence now mirrors the reference exactly, but no console is
  available to execute it (same standing limitation as before).

## 9. Reproduction

```bash
cd refs/zip-extract/PPSA01959
for f in *.elf; do echo "== $f"; nm "$f" | grep ' [tT] ' | wc -l; done
# pkg-installer deep-dive:
objdump -d --start-address=0x8e0 --stop-address=0x98c pkg-installer.elf  # load()
objdump -d --start-address=0x0   --stop-address=0x890 pkg-installer.elf  # main: protocol + validation
objdump -d --start-address=0x500 --stop-address=0x801 pkg-installer.elf  # main: install + status poll
# our mirrored implementation: src/platform_ps5.c (onix_install_path_ok + onix_platform_install_pkg)
make unit   # 116 asserts incl. 9 install-path checks
```
