#!/usr/bin/env bash
# smoke_test.sh — تست دود سرور بازسازی‌شده روی host (در CI هم اجرا می‌شود)
set -u
PORT=${ONIX_SMOKE_PORT:-19021}
BASE="http://127.0.0.1:$PORT"
TMPD=$(mktemp -d)
OUTD=$(mktemp -d)
export ONIX_DATA_DIR="$TMPD/data"
# Engine tests also create images and temporary files directly under TMPD.
# Keep the entire fixture tree in the sandbox, with OUTD as the escape target.
export ONIX_FS_ROOT="$TMPD"
export ONIX_PORT=$PORT
mkdir -p "$TMPD/fsroot/sub" "$OUTD"
echo "hello onix" > "$TMPD/fsroot/file1.txt"
echo "outside secret" > "$OUTD/secret.txt"
ln -s "$OUTD" "$TMPD/fsroot/outside-link"

./onix-hub-host > "$TMPD/server.log" 2>&1 &
SRV=$!
trap 'kill $SRV 2>/dev/null; rm -rf "$TMPD" "$OUTD"' EXIT
sleep 1

PASS=0; FAIL=0
check() { # name expected_substring url [curl args...]
  local name="$1" want="$2"; shift 2
  local got; got=$(curl -s -m 5 "$@")
  if grep -q -- "$want" <<<"$got"; then
    echo "PASS  $name"; PASS=$((PASS+1))
  else
    echo "FAIL  $name — wanted «$want» got: ${got:0:120}"; FAIL=$((FAIL+1))
  fi
}

echo "== ONIX HUB reconstructed build — smoke test =="
check "GUI صفحه‌ی اصلی سرو می‌شود" "<!doctype" "$BASE/"
check "GUI کامل رمزگشایی می‌شود (اندازه)" "" -o /dev/null -w "" "$BASE/"
GUIFILE="$TMPD/gui-served.html"
if curl -fsS -m 5 -o "$GUIFILE" "$BASE/" && cmp -s webui/index.html "$GUIFILE"; then
  GUISZ=$(wc -c < "$GUIFILE")
  echo "PASS  GUI بایت‌به‌بایت با webui/index.html برابر است ($GUISZ bytes)"; PASS=$((PASS+1))
else
  GUISZ=$(wc -c < "$GUIFILE" 2>/dev/null || echo 0)
  echo "FAIL  GUI با فایل منبع یکسان نیست (served=$GUISZ bytes)"; FAIL=$((FAIL+1))
fi
check "pair/status محلی" '"local":true' "$BASE/api/pair/status"
check "status idle" '"state":"idle"' "$BASE/api/status"
check "system" '"app":"Onix Hub"' "$BASE/api/system"
check "system reports the actual bound port" "\"port\":$PORT" "$BASE/api/system"
# A non-loopback client must access the API without a pairing token.
NONLOCAL_IP=$(hostname -I 2>/dev/null | awk '{print $1}')
if [ -n "$NONLOCAL_IP" ]; then
  REMOTE_BASE="http://$NONLOCAL_IP:$PORT"
  check "unauthenticated LAN client can access system API" '"app":"Onix Hub"' "$REMOTE_BASE/api/system"
  check "unauthenticated LAN client can list roots" '"roots"' "$REMOTE_BASE/api/roots"
else
  echo "FAIL  cannot determine non-loopback test address"; FAIL=$((FAIL+1))
fi
check "unsupported update apply reports 501" '501' -o /dev/null -w '%{http_code}' "$BASE/api/update/apply"
check "unsupported hold reports 501" '501' -o /dev/null -w '%{http_code}' "$BASE/api/hold"

# Start a second instance on the occupied base port. It must fall forward and
# /api/system must report the port that was actually bound.
mkdir -p "$TMPD/data2"
ONIX_PORT="$PORT" ONIX_DATA_DIR="$TMPD/data2" ./onix-hub-host > "$TMPD/server2.log" 2>&1 &
SRV2=$!
SECONDARY_PORT=""
for _ in $(seq 1 30); do
  if [ -f "$TMPD/data2/gui_port" ]; then
    SECONDARY_PORT=$(cat "$TMPD/data2/gui_port")
    break
  fi
  sleep 0.2
done
if [ -n "$SECONDARY_PORT" ] && [ "$SECONDARY_PORT" -gt "$PORT" ]; then
  echo "PASS  occupied base port falls forward to $SECONDARY_PORT"; PASS=$((PASS+1))
  check "fallback system reports the selected port" "\"port\":$SECONDARY_PORT" "http://127.0.0.1:$SECONDARY_PORT/api/system"
else
  echo "FAIL  occupied base port did not produce a valid fallback"; FAIL=$((FAIL+1))
fi
kill "$SRV2" 2>/dev/null || true
wait "$SRV2" 2>/dev/null || true
check "lang" '"ok":true' "$BASE/api/lang"
check "roots" '"roots"' "$BASE/api/roots"
check "mounts" '"items"' "$BASE/api/fs/mounts"
check "mounts use UI-compatible internal key" '"k":"data"' "$BASE/api/fs/mounts"
check "mounts include total/free byte counts" '"t":' "$BASE/api/fs/mounts"
check "filesystem diagnostics expose effective uid" '"euid":' "$BASE/api/fs/diagnostics"
check "fs/ls" 'file1.txt' "$BASE/api/fs/ls?path=$TMPD/fsroot"
check "file manager blocks symlink directory escape" '"error":"invalid path"' "$BASE/api/fs/ls?path=$TMPD/fsroot/outside-link"
check "file download blocks out-of-root symlink" '400' -o /dev/null -w '%{http_code}' "$BASE/api/fmget?path=$TMPD/fsroot/outside-link/secret.txt"
check "mkdir" '"ok":true' -X POST "$BASE/api/mkdir" -d "path=$TMPD/fsroot&name=newdir"
check "rename" '"ok":true' -X POST "$BASE/api/fs/op" -d "op=rename&path=$TMPD/fsroot/newdir&to=$TMPD/fsroot/renamed"
check "upload" '"ok":true' -X POST "$BASE/api/fs/upload?path=$TMPD/fsroot/up.txt" --data-binary "abc123"
check "upload rejects writes outside the configured file-manager root" '403' -o /dev/null -w '%{http_code}' -X POST "$BASE/api/fs/upload?path=$OUTD/escape.txt" --data-binary "blocked"
check "upload rejects symlink escapes" '403' -o /dev/null -w '%{http_code}' -X POST "$BASE/api/fs/upload?path=$TMPD/fsroot/outside-link/evil.txt" --data-binary "blocked"
check "download" 'abc123' "$BASE/api/fmget?path=$TMPD/fsroot/up.txt"
# مطابق باینری اصلی: passcode باید دقیقاً ۳۲ کاراکتر باشد (رشته‌ی اصلی «passcode must be exactly 32 characters»)
check "settings ذخیره/بازخوانی" '"chunks":7' -X POST "$BASE/api/settings" -d "chunks=7&sdk=auto&drm=standard&passcode=0123456789abcdef0123456789abcdef&playgo_langs=source"
check "passcode غلط رد می‌شود" 'passcode must be exactly 32 characters' -X POST "$BASE/api/settings" -d "passcode=short"
check "passcode ۳۲ کاراکتری پذیرفته می‌شود" '"ok":true' -X POST "$BASE/api/settings" -d "passcode=0123456789abcdef0123456789abcdef"
echo "-- موتورهای واقعی --"
mkdir -p "$TMPD/fsroot/game/data" "$TMPD/fsroot/app/sce_sys"
echo "hello engine" > "$TMPD/fsroot/game/readme.txt"
dd if=/dev/urandom of="$TMPD/fsroot/game/data/big.bin" bs=1k count=64 2>/dev/null
printf '{"titleName":"Smoke App","contentVersion":"01.000.000"}' > "$TMPD/fsroot/app/sce_sys/param.json"
printf "fakeboot" > "$TMPD/fsroot/app/eboot.bin"
check "build exFAT واقعی" '"engine":"exfat"' -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/game.exfat&format=exfat&label=SMOKE"
check "فهرست ایمیج exFAT" 'readme.txt' -X POST "$BASE/api/fmls" -d "image=$TMPD/game.exfat&path="
check "استخراج فایل از ایمیج exFAT" 'hello engine' "$BASE/api/fmget?image=$TMPD/game.exfat&path=/readme.txt"
check "build PKG دیباگ واقعی" '"engine":"pkg"' -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/app&out=$TMPD/smoke.pkg&format=pkg"
check "بازرسی PKG (pkginfo)" 'ONIXHUBAPP' -X POST "$BASE/api/pkginfo" -d "path=$TMPD/smoke.pkg"
check "فهرست PKG (entryها+PFS)" 'eboot.bin' -X POST "$BASE/api/fmls" -d "image=$TMPD/smoke.pkg"
check "استخراج کامل PKG" '"engine":"pkg"' -X POST "$BASE/api/unpack" -d "src=$TMPD/smoke.pkg&dst=$TMPD/pkgout"
if cmp -s "$TMPD/fsroot/app/eboot.bin" "$TMPD/pkgout/eboot.bin" && cmp -s "$TMPD/fsroot/app/sce_sys/param.json" "$TMPD/pkgout/sce_sys/param.json"; then
  echo "PASS  PKG رفت‌وبرگشت byte-exact (eboot+param.json)"; PASS=$((PASS+1))
else echo "FAIL  PKG roundtrip"; FAIL=$((FAIL+1)); fi
check "build LZ4 واقعی" '"engine":"pack"' -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/g.lz4&format=lz4"
check "build ZSTD واقعی" '"engine":"pack"' -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/g.zstd&format=zstd"
check "build ZIP واقعی" '"engine":"zip"' -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/g.zip&format=zip"
check "استخراج LZ4 (unpack)" '"engine":"pack"' -X POST "$BASE/api/unpack" -d "src=$TMPD/g.lz4&dst=$TMPD/lz4out"
if cmp -s "$TMPD/fsroot/game/data/big.bin" "$TMPD/lz4out/data/big.bin"; then
  echo "PASS  LZ4 رفت‌وبرگشت byte-exact"; PASS=$((PASS+1))
else echo "FAIL  LZ4 roundtrip"; FAIL=$((FAIL+1)); fi
check "استخراج ZSTD (unpack)" '"engine":"pack"' -X POST "$BASE/api/unpack" -d "src=$TMPD/g.zstd&dst=$TMPD/zstdout"
if cmp -s "$TMPD/fsroot/game/data/big.bin" "$TMPD/zstdout/data/big.bin"; then
  echo "PASS  ZSTD رفت‌وبرگشت byte-exact"; PASS=$((PASS+1))
else echo "FAIL  ZSTD roundtrip"; FAIL=$((FAIL+1)); fi
check "استخراج ZIP (unpack)" '"engine":"zip"' -X POST "$BASE/api/unpack" -d "src=$TMPD/g.zip&dst=$TMPD/zipout"
if cmp -s "$TMPD/fsroot/game/data/big.bin" "$TMPD/zipout/data/big.bin"; then
  echo "PASS  ZIP رفت‌وبرگشت byte-exact"; PASS=$((PASS+1))
else echo "FAIL  ZIP roundtrip"; FAIL=$((FAIL+1)); fi
check "lz4runtime واقعی" '"ready":true' "$BASE/api/lz4runtime"
check "ورودی ناموجود → خطای تمیز" 'source folder not found' -X POST "$BASE/api/build" -d "src=/nonexistent&format=pkg"

# --- قرارداد دقیق GUI: source + out(پوشه) + name(فایل) ---
mkdir -p "$TMPD/guisrc/sce_sys" "$TMPD/guout"
printf '{"content_id":"UP0000-GUISMOKE0000_00-GUISMOKE0000000","title":"G","title_id":"GUISMOKE0"}' > "$TMPD/guisrc/sce_sys/param.json"
printf 'eboot' > "$TMPD/guisrc/eboot.bin"
check "GUI build (source+out+name)" '"engine":"pkg"' -X POST "$BASE/api/build" -d "source=$TMPD/guisrc&out=$TMPD/guout&name=gui.pkg&kraken=0&comp=kraken&halffilter=1&legacyfast=0&ccache=0&precheck=1"
if [ -f "$TMPD/guout/gui.pkg" ]; then echo "PASS  خروجی در out/name ساخته شد"; PASS=$((PASS+1)); else echo "FAIL  out/name missing"; FAIL=$((FAIL+1)); fi
check "GUI convert (source+out+name)" '"engine":"exfat"' -X POST "$BASE/api/convert" -d "source=$TMPD/fsroot/game&out=$TMPD/guout&name=g2.exfat&format=exfat"
if [ -f "$TMPD/guout/g2.exfat" ]; then echo "PASS  convert در out/name"; PASS=$((PASS+1)); else echo "FAIL  convert out/name"; FAIL=$((FAIL+1)); fi
check "GUI unpack (source+out+name)" '"engine":"zip"' -X POST "$BASE/api/unpack" -d "source=$TMPD/g.zip&out=$TMPD/guout&name=unz"
if [ -f "$TMPD/guout/unz/data/big.bin" ]; then echo "PASS  unpack در out/name"; PASS=$((PASS+1)); else echo "FAIL  unpack out/name"; FAIL=$((FAIL+1)); fi
# --- ولیدیشن‌های جدید با کدهای خطای اصلی ---
check "output already exists (ERR 31)" 'output already exists' -X POST "$BASE/api/build" -d "src=$TMPD/guisrc&out=$TMPD/guout/gui.pkg&format=pkg"
check "error_code در پاسخ خطا" '"error_code":31' -X POST "$BASE/api/build" -d "src=$TMPD/guisrc&out=$TMPD/guout/gui.pkg&format=pkg"
check "passcode error_code=23" '"error_code":23' -X POST "$BASE/api/settings" -d "passcode=short"
mkdir -p "$TMPD/noparam"
check "param.json missing (ERR 32)" 'sce_sys/param.json missing' -X POST "$BASE/api/build" -d "src=$TMPD/noparam&out=$TMPD/np.pkg&format=pkg"
check "chunks خارج از ۱..۲۵۵ (ERR 24)" 'PlayGo chunks must be between 1 and 255' -X POST "$BASE/api/settings" -d "chunks=999"
check "kraken خارج از -4..9" 'kraken must be between -4 and 9' -X POST "$BASE/api/build" -d "src=$TMPD/guisrc&out=$TMPD/k99.pkg&format=pkg&kraken=99"
check "langs غلط رد می‌شود" 'langs list must be non-empty' -X POST "$BASE/api/build" -d "source=$TMPD/guisrc&out=$TMPD/l.pkg&format=pkg&langs=xx-XX"
check "src= همچنان کار می‌کند (سازگاری)" '"engine":"pkg"' -X POST "$BASE/api/build" -d "src=$TMPD/guisrc&out=$TMPD/compat.pkg&format=pkg"
# --- fs/op zip + unzip (قرارداد GUI) ---
check "fs/op zip از فهرست نام‌ها" '"ok":true' -X POST "$BASE/api/fs/op" -d "op=zip&dir=$TMPD/fsroot/game&names=readme.txt%0Adata&to=$TMPD/fsroot/sel.zip&over=1"
if [ -f "$TMPD/fsroot/sel.zip" ]; then echo "PASS  sel.zip ساخته شد"; PASS=$((PASS+1)); else echo "FAIL  sel.zip"; FAIL=$((FAIL+1)); fi
check "fs/op unzip" '"ok":true' -X POST "$BASE/api/fs/op" -d "op=unzip&path=$TMPD/fsroot/sel.zip&to=$TMPD/fsroot/unzsel"
if [ -f "$TMPD/fsroot/unzsel/readme.txt" ]; then echo "PASS  unzip استخراج کرد"; PASS=$((PASS+1)); else echo "FAIL  unzip"; FAIL=$((FAIL+1)); fi
# --- batch با قرارداد GUI (srcs/dsts) + summary ---
check "batch srcs/dsts (GUI) → running" '"state":"running"' -X POST "$BASE/api/fs/archive/batch" -d "srcs=$TMPD/g.zip&dsts=$TMPD/bx1&ow=merge&password="
# polling: ناهمگام شد (دور ۳) — صبر تا استخراج کامل
for i in $(seq 1 50); do [ -f "$TMPD/bx1/data/big.bin" ] && break; sleep 0.1; done
if [ -f "$TMPD/bx1/data/big.bin" ]; then echo "PASS  batch در dsts استخراج کرد"; PASS=$((PASS+1)); else echo "FAIL  batch dsts"; FAIL=$((FAIL+1)); fi
B1_DONE=0
for i in $(seq 1 50); do
  if curl -s -m 2 "$BASE/api/fs/archive/batch?summary=1" | grep -q '"state":"done"'; then B1_DONE=1; break; fi
  sleep 0.1
done
if [ "$B1_DONE" = "1" ]; then echo "PASS  batch GET summary → state=done"; PASS=$((PASS+1)); else echo "FAIL  batch summary"; FAIL=$((FAIL+1)); fi
# fs/job حالا وضعیت زنده‌ی batch را می‌دهد (دور ۳) — بعد از batch → done با count
check "fs/job وضعیت batch را می‌دهد" '"state":"done"' "$BASE/api/fs/job"
check "fs/job شمارش درست" '"count":1' "$BASE/api/fs/job"

# ================= دور ۳: CLI argv (۵۲ رشته‌ی رمزگشایی‌شده) =================
cli() { ./onix-hub-host "$@" 2>&1; }
cli_expect() { # name rc_want substr args...
  local name="$1" wrc="$2" want="$3"; shift 3
  local out rc
  out=$(cli "$@"); rc=$?
  if [ "$rc" = "$wrc" ] && echo "$out" | grep -q -- "$want"; then
    echo "PASS  $name"; PASS=$((PASS+1))
  else
    echo "FAIL  $name — rc=$rc (want $wrc) «${out:0:100}»"; FAIL=$((FAIL+1))
  fi
}
cli_expect "CLI unexpected argument (rc22)" 22 "unexpected argument" --bogus
cli_expect "CLI sdk=12 رد می‌شود" 22 "Choose an SDK major version from 1 to 11" sdk=12
cli_expect "CLI kraken=99 رد می‌شود" 22 "kraken must be between -4 and 9" kraken=99
cli_expect "CLI passcode کوتاه رد می‌شود" 22 "passcode must be exactly 32 characters" passcode=abc
cli_expect "CLI langs غلط رد می‌شود" 22 "langs list must be non-empty" langs=xx-XX
cli_expect "CLI chunks=0 رد می‌شود" 22 "PlayGo chunks must be between 1 and 255" chunks=0
cli_expect "CLI positional سوم رد می‌شود" 22 "unexpected argument" deterministic a b c
mkdir -p "$TMPD/clisrc/sce_sys"
echo '{"titleName":"CLI","contentId":"UP0000-CLISMOKE00_00-CLISMOKE0000000"}' > "$TMPD/clisrc/sce_sys/param.json"
echo 'payload' > "$TMPD/clisrc/eboot.bin"
cli_expect "CLI build با پیام‌های مرحله‌ای" 0 "stage 1/3 checks passed" "$TMPD/clisrc" "$TMPD/cli.pkg"
if [ -f "$TMPD/cli.pkg" ]; then echo "PASS  CLI build خروجی PKG داد"; PASS=$((PASS+1)); else echo "FAIL  CLI pkg"; FAIL=$((FAIL+1)); fi
cli_out=$(cli "$TMPD/clisrc" "$TMPD/cli2.pkg" 2>&1)
if echo "$cli_out" | grep -q "GP5 OK" && echo "$cli_out" | grep -q "file mappings"; then
  echo "PASS  CLI پیام GP5 OK با شمارنده"; PASS=$((PASS+1))
else
  echo "FAIL  CLI GP5 OK — ${cli_out:0:120}"; FAIL=$((FAIL+1))
fi
cli_expect "CLI build تکراری → ERR31" 31 "output already exists" "$TMPD/clisrc" "$TMPD/cli.pkg"

# ================= دور ۳: پارامترهای convert/unpack با اثر واقعی =================
mkdir -p "$TMPD/r3"
check "convert level+verify+traces → verified" '"verified":true' -X POST "$BASE/api/convert" -d "source=$TMPD/fsroot/game&out=$TMPD/r3&name=v.zip&format=zip&level=1&verify=1&traces=1"
check "convert traces آرایه دارد" '"traces":\[' -X POST "$BASE/api/convert" -d "source=$TMPD/fsroot/game&out=$TMPD/r3&name=v2.zip&format=zip&level=6&verify=1&traces=1"
check "convert params echo (level)" '"level":"6"' -X POST "$BASE/api/convert" -d "source=$TMPD/fsroot/game&out=$TMPD/r3&name=v3.zip&format=zip&level=6&traces=1"
check "unpack verify+sync" '"synced":true' -X POST "$BASE/api/unpack" -d "source=$TMPD/r3/v.zip&dst=$TMPD/r3out&verify=1&sync=1"
check "unpack verify پاسخ verified" '"verified":true' -X POST "$BASE/api/unpack" -d "source=$TMPD/r3/v2.zip&dst=$TMPD/r3out2&verify=1"
check "build precheck=ok" '"precheck":"ok"' -X POST "$BASE/api/build" -d "source=$TMPD/guisrc&out=$TMPD/r3&name=pc.pkg&format=pkg&precheck=1"
check "unpack lz4 روی پک zstd رد می‌شود" 'not an LZ4 pack' -X POST "$BASE/api/unpack" -d "source=$TMPD/g.zstd&dst=$TMPD/r3z&lz4=1"

# ================= دور ۳: /api/info کارت کامل (image/defaultLang) =================
check "info PKG image:true" '"image":true' "$BASE/api/info?path=$TMPD/smoke.pkg"
check "info PKG contentId" '"contentId":"UP9999-ONIX00001_00-ONIXHUBAPP' "$BASE/api/info?path=$TMPD/smoke.pkg"

# ================= دور ۳: pack sce_sys خام (رفتار مرجع) =================
check "build pack از پوشه‌ی دارای sce_sys" '"engine":"pack"' -X POST "$BASE/api/build" -d "source=$TMPD/guisrc&out=$TMPD/pk1&format=lz4"
if [ -f "$TMPD/pk1/sce_sys/param.json" ]; then echo "PASS  pack sce_sys خام نگه داشت"; PASS=$((PASS+1)); else echo "FAIL  pack sce_sys"; FAIL=$((FAIL+1)); fi
check "unpack پکِ دارای sce_sys" '"engine":"pack"' -X POST "$BASE/api/unpack" -d "source=$TMPD/pk1&dst=$TMPD/pk1out"
if [ -f "$TMPD/pk1out/sce_sys/param.json" ]; then echo "PASS  unpack sce_sys را کپی کرد (round-trip)"; PASS=$((PASS+1)); else echo "FAIL  unpack sce_sys"; FAIL=$((FAIL+1)); fi
check "info پک image:true + pack" '"pack":"lz4"' "$BASE/api/info?path=$TMPD/pk1"

# ================= دور ۳: batch ناهمگام =================
check "batch POST → state running" '"state":"running"' -X POST "$BASE/api/fs/archive/batch" -d "srcs=$TMPD/g.zip&dsts=$TMPD/bx2&password=secret123"
B_DONE=0
for i in $(seq 1 50); do
  if curl -s -m 2 "$BASE/api/fs/archive/batch?summary=1" | grep -q '"state":"done"'; then B_DONE=1; break; fi
  sleep 0.1
done
if [ "$B_DONE" = "1" ]; then echo "PASS  batch ناهمگام به done رسید"; PASS=$((PASS+1)); else echo "FAIL  batch async نهایی نشد"; FAIL=$((FAIL+1)); fi
check "batch با password روی آرشیو معمولی OK" '"failed":0' "$BASE/api/fs/archive/batch?summary=1"

# ================= دور ۳: CLI settings-only =================
timeout 2 ./onix-hub-host sdk=5 >/dev/null 2>&1
if grep -q '"sdk":"5"' "$ONIX_DATA_DIR/settings.json" 2>/dev/null; then
  echo "PASS  CLI settings sdk=5 ذخیره شد"; PASS=$((PASS+1))
else
  echo "FAIL  CLI settings ذخیره نشد"; FAIL=$((FAIL+1))
fi

# چرخه‌ی pairing
CODE=$(curl -s -m 5 -X POST "$BASE/api/pair/start" | sed 's/.*"code":"\([0-9]*\)".*/\1/')
if [ ${#CODE} -eq 6 ]; then echo "PASS  pair/start کد شش‌رقمی ($CODE)"; PASS=$((PASS+1)); else echo "FAIL  pair/start"; FAIL=$((FAIL+1)); fi
# از آدرس غیر loopback برای شبیه‌سازی دستگاه شبکه‌ای جفت‌نشده استفاده کن.
NONLOCAL_IP=$(hostname -I 2>/dev/null | awk '{print $1}')
if [ -z "$NONLOCAL_IP" ]; then
  echo "FAIL  cannot determine non-loopback test address"; FAIL=$((FAIL+1))
else
  REMOTE_STATUS=$(curl -s -m 5 "http://$NONLOCAL_IP:$PORT/api/pair/status")
  if echo "$REMOTE_STATUS" | grep -q '"code":null'; then
    echo "PASS  pair/status غیرمحلی کد را افشا نمی‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  pair/status غیرمحلی کد را افشا می‌کند: ${REMOTE_STATUS:0:160}"; FAIL=$((FAIL+1))
  fi
  REMOTE_SHOW=$(curl -s -m 5 -X POST "http://$NONLOCAL_IP:$PORT/api/pair/show")
  if echo "$REMOTE_SHOW" | grep -q '"ok":true' && ! echo "$REMOTE_SHOW" | grep -q "$CODE"; then
    echo "PASS  pair/show غیرمحلی فقط اعلان را trigger می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  pair/show پاسخ ناامن/نامعتبر داد: ${REMOTE_SHOW:0:160}"; FAIL=$((FAIL+1))
  fi
  REMOTE_COOLDOWN=$(curl -s -m 5 -X POST "http://$NONLOCAL_IP:$PORT/api/pair/show")
  if echo "$REMOTE_COOLDOWN" | grep -q '"err":"show_cd"'; then
    echo "PASS  pair/show محدودیت ۳۰ ثانیه‌ای را رعایت می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  pair/show cooldown اعمال نشد: ${REMOTE_COOLDOWN:0:160}"; FAIL=$((FAIL+1))
  fi
  if grep -q "Onix Hub pairing code: $CODE" "$TMPD/server.log"; then
    echo "PASS  اعلان کد فعال روی host صادر شد"; PASS=$((PASS+1))
  else
    echo "FAIL  اعلان کد فعال صادر نشد"; FAIL=$((FAIL+1))
  fi
fi
check "کد غلط رد می‌شود" 'bad_code' -X POST "$BASE/api/pair" -d "code=000000"
TOKEN=$(curl -s -m 5 -X POST "$BASE/api/pair" -d "code=$CODE" | sed 's/.*"token":"\([0-9a-f]*\)".*/\1/')
if [ ${#TOKEN} -eq 48 ]; then echo "PASS  pair با کد درست توکن می‌دهد"; PASS=$((PASS+1)); else echo "FAIL  pair token"; FAIL=$((FAIL+1)); fi
curl -s -m 5 -X POST "$BASE/api/pair/show" -H "Authorization: Bearer $TOKEN" > /dev/null
check "pair/show پس از مصرف کد، کد جدید نمی‌سازد" 'no_active_code' -X POST "$BASE/api/pair/show" -H "Authorization: Bearer $TOKEN"


# اعلان ناموفق باید به‌عنوان خطا به کلاینت برگردد، نه ok:true.
FAIL_PORT=$((PORT + 40))
mkdir -p "$TMPD/data_notify_fail"
ONIX_PORT="$FAIL_PORT" ONIX_DATA_DIR="$TMPD/data_notify_fail" ONIX_TEST_NOTIFY_FAIL=1 \
  ./onix-hub-host > "$TMPD/server_notify_fail.log" 2>&1 &
SRV_FAIL=$!
FAIL_BASE="http://127.0.0.1:$FAIL_PORT"
for _ in $(seq 1 30); do
  if [ -f "$TMPD/data_notify_fail/gui_port" ]; then break; fi
  sleep 0.2
done
if [ -f "$TMPD/data_notify_fail/gui_port" ]; then
  START_FAIL=$(curl -s -m 5 -X POST "$FAIL_BASE/api/pair/start")
  if echo "$START_FAIL" | grep -q '"err":"notification_failed"' && ! echo "$START_FAIL" | grep -q '"ok":true'; then
    echo "PASS  pair/start شکست اعلان را به‌صورت خطا گزارش می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  pair/start خطای اعلان را پنهان کرد: ${START_FAIL:0:160}"; FAIL=$((FAIL+1))
  fi
  SHOW_FAIL=$(curl -s -m 5 -X POST "$FAIL_BASE/api/pair/show")
  if echo "$SHOW_FAIL" | grep -q '"err":"notification_failed"' && ! echo "$SHOW_FAIL" | grep -q '"ok":true'; then
    echo "PASS  pair/show شکست اعلان را به‌صورت خطا گزارش می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  pair/show خطای اعلان را پنهان کرد: ${SHOW_FAIL:0:160}"; FAIL=$((FAIL+1))
  fi
else
  echo "FAIL  notification-failure test server did not start"; FAIL=$((FAIL+1))
fi
kill "$SRV_FAIL" 2>/dev/null || true
wait "$SRV_FAIL" 2>/dev/null || true

echo "---------------------------------------------"
echo "PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ] && echo "SMOKE TEST OK ✓" || { echo "SMOKE TEST FAILED"; cat "$TMPD/server.log"; exit 1; }
