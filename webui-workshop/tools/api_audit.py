#!/usr/bin/env python3
"""Audit the API surface of sarbazips-del/UpdatePkg against the reference.

Every classification is derived from the C sources and the web UI of the target
repository: which endpoints exist in C, which only exist as UI strings, which
answer with HTTP 501, and which return a constant (mock) body.
"""
import json, os, re, glob

REPO = "/home/user/repos/UpdatePkg"
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "data", "api_audit.json")

EP_RE = re.compile(r'"(/api/[a-z0-9/_-]+)"')


def main():
    files = sorted(glob.glob(os.path.join(REPO, "src", "**", "*.c"), recursive=True)) + \
        sorted(glob.glob(os.path.join(REPO, "src", "**", "*.h"), recursive=True))
    texts = {os.path.relpath(f, REPO): open(f, encoding="utf-8", errors="replace").read() for f in files}
    ui = open(os.path.join(REPO, "webui", "index.html"), encoding="utf-8", errors="replace").read()

    in_src: dict[str, list[str]] = {}
    for f, t in texts.items():
        for m in EP_RE.finditer(t):
            in_src.setdefault(m.group(1), []).append(f)
    in_ui = set(re.findall(r"(/api/[a-z0-9/_-]+)", ui))

    stubs: dict[str, str] = {}
    for f, t in texts.items():
        for m in re.finditer(r"onix_send_error\(req,\s*501", t):
            start = t.rfind("if (!strcmp(req->path", 0, m.start())
            window = ""
            if start >= 0:
                w = t[start:m.start()]
                if w.count("{") <= 1 and len(w) < 3000:
                    window = w
                else:
                    last = t.rfind("strcmp(req->path", 0, m.start())
                    window = t[max(start, last - 200):m.start()] if last >= 0 else w
            for e in EP_RE.findall(window):
                stubs[e] = f"{f} → HTTP 501"
            if not EP_RE.findall(window):
                # block guarded by a helper call, not a literal strcmp
                for e in re.findall(r"onix_path_is\(req,\s*\"(/api/[a-z0-9/_-]+)\"\)", window):
                    stubs[e] = f"{f} → HTTP 501"

    # explicit "not reconstructed" answers
    not_recon: dict[str, str] = {}
    for f, t in texts.items():
        for m in re.finditer(r'"(/api/[a-z0-9/_-]+)"', t):
            tail = t[m.end():m.end() + 700]
            if "not reconstructed" in tail or "needs the original patch-chain engine" in tail or \
               "patch-chain keys" in tail:
                not_recon[m.group(1)] = f"{f} → پاسخ «بازسازی نشده»"
            elif '\\"new\\":false' in tail or '"new":false' in tail:
                not_recon.setdefault(m.group(1), f"{f} → پاسخ ثابت (Mock)")

    endpoints = sorted(set(in_src) | in_ui)
    rows = []
    for e in endpoints:
        if e in stubs:
            status, note = "stub", stubs[e]
        elif e in not_recon:
            status, note = "mock", not_recon[e]
        elif e in in_src:
            status, note = "implemented", "دارای handler در C"
        else:
            status, note = "ui_only", "فقط در webui/index.html؛ handlerی در C نیست"
        rows.append(dict(path=e, status=status, note=note,
                         files=sorted(set(in_src.get(e, []))), in_ui=e in in_ui))

    summary = {}
    for r in rows:
        summary[r["status"]] = summary.get(r["status"], 0) + 1

    out = dict(endpoints=rows, summary=summary,
               total=len(rows),
               reference_visible=sorted(json.load(open(os.path.join(os.path.dirname(OUT), "analysis.json")))["api_strings"]))
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
    print("wrote", OUT, os.path.getsize(OUT), "bytes")
    print("summary:", summary)
    print("stubs:", sorted(stubs))
    print("mock/not-reconstructed:", sorted(not_recon))


if __name__ == "__main__":
    main()
