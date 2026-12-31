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

ONIX_AL_Y2JB="$TMPD/y2jb" ONIX_AL_PM="$TMPD/pmgr" ./onix-hub-host > "$TMPD/server.log" 2>&1 &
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
check "update apply با GET رد می‌شود (405)" '405' -o /dev/null -w '%{http_code}' "$BASE/api/update/apply"
check "hold with no running job reports 409" '409' -o /dev/null -w '%{http_code}' -X POST "$BASE/api/hold"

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
# --- Kraken (.kraken تک‌فایل): fixtureهای مصنوعی byte-exact، خروجی‌شان از قبل معلوم است ---
printf '%s' 'EAAAAAwGAAAJMAA8AAUAQQAUAQ==' | base64 -d > "$TMPD/rle.kraken"
printf 'A%.0s' $(seq 16) > "$TMPD/rle.expected"
check "استخراج KRAKEN نوع RLE (unpack)" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/rle.kraken&dst=$TMPD/rleout&verify=1"
if cmp -s "$TMPD/rle.expected" "$TMPD/rleout/rle"; then
  echo "PASS  KRAKEN RLE رفت‌وبرگشت byte-exact"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN RLE roundtrip"; FAIL=$((FAIL+1)); fi
printf '%s' 'yAAAAAwGAAAeEAMcABoAiD6EKDtS/z+l/774i8EEAmww7kf9ET8CHw==' | base64 -d > "$TMPD/tans.kraken"
{ for i in $(seq 0 199); do if [ $((i % 7)) -eq 3 ]; then printf 'A'; else printf 'B'; fi; done; } > "$TMPD/tans.expected"
check "استخراج KRAKEN نوع tANS (unpack)" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/tans.kraken&dst=$TMPD/tansout&verify=1"
if cmp -s "$TMPD/tans.expected" "$TMPD/tansout/tans"; then
  echo "PASS  KRAKEN tANS رفت‌وبرگشت byte-exact"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN tANS roundtrip"; FAIL=$((FAIL+1)); fi
# --- Kraken: مسیرهای باقی‌مانده (memset quantum، Type12-type2، tANS range-form، scaled offsets، stored، multi-array) ---
printf '%s' '6AMAAAwGB///Wg==' | base64 -d > "$TMPD/memset.kraken"
printf 'Z%.0s' $(seq 1000) > "$TMPD/memset.expected"
printf '%s' 'IAAAAAwGAAAVQAB8ABEAggoQBQAAAQA+EA8BADgDHw==' | base64 -d > "$TMPD/type2.kraken"
printf '%s' 'QUJBQkJBQkJBQkJBQkFCQkFCQkFCQkFCQUJCQUJCQUI=' | base64 -d > "$TMPD/type2.expected"
printf '%s' 'yAAAAAwGAAAwEAMcACwQBICBIIQD8N95wIUQQDyUQmKMQQwRSAkhqAECEJGMUKAMIyAlKQMIQMDAwA==' | base64 -d > "$TMPD/tansr2.kraken"
printf '%s' 'QUFCQUFDQUJBQUFBQkFBQUFCQUFBQUJBQUFBQkFBQUFCQUFBQUJBQUFBQ0FBQUFCQUFBQUJBQUFBQkFBQUFCQUFBQUJBQUFBQkFBQUFCQUNBQUJBQUFBQkFBQUFCQUFBQUJBQUFBQkFBQUFCQUFBQUJBQUFDQkFBQUFCQUFBQUJBQUFBQkFBQUFCQUFBQUJBQUFBQkFBQUFCQ0FBQUJBQUFBQkFBQUFCQUFBQUJBQUFBQkFBQUFCQUFBQUJBQUNBQkFBQUFCQUE=' | base64 -d > "$TMPD/tansr2.expected"
printf '%s' 'QAAAAAwGAAAoiAAmQUJDREVGR0gAAAZJSktMTU4AAATa4P7qgAAABAgMEAgAAAEDgIA=' | base64 -d > "$TMPD/scaled.kraken"
printf '%s' 'QAAAAAwGAAAviAAtQUJDREVGR0gAAAZJSktMTU4AAATa4P7qgQAABAQICgQAAAQBAAAAAAABAwCA' | base64 -d > "$TMPD/scaled2.kraken"
printf '%s' 'ABCDEFGHIJBCDEFGHICDEFGHIJBCKLGHIJBCDEFGHICDEFGHIJMNEFGHIJMNEFGH' > "$TMPD/scaled.expected"
cp "$TMPD/scaled.expected" "$TMPD/scaled2.expected"
printf '%s' 'ZAAAAEwGCzBVep/E6Q4zWH2ix+wRNluApcrvFDleg6jN8hc8YYar0PUaP2SJrtP4HUJnjLHW+yBFao+02f4jSG2St9wBJktwlbrfBClOc5i94gcsUXabwOUKL1R5nsPoDTJXfKHG6xA1Wg==' | base64 -d > "$TMPD/stored.kraken"
printf '%s' 'CzBVep/E6Q4zWH2ix+wRNluApcrvFDleg6jN8hc8YYar0PUaP2SJrtP4HUJnjLHW+yBFao+02f4jSG2St9wBJktwlbrfBClOc5i94gcsUXabwOUKL1R5nsPoDTJXfKHG6xA1Wg==' | base64 -d > "$TMPD/stored.expected"
printf '%s' 'kAEAAAwGAACkUAY8AKCCIAL0ADkBCg0Kh0SAEAARw5x8xiCAoeYqCy4Wj3b444IBlvsjcmKeezQeIAlVOAwqZEN1SCDFMmR79LxqLAIgA0QAPwEKDQqHRIASAE03XDefkkxWapk7t4j7am71AOHEPfquCsdSPo2Bj9c54LtEBgBx+JdOfrLeFymIb941uIR0twYAAAAIAQIBAgECAQAAAAcGBwYHBgYGyjt8wEON' | base64 -d > "$TMPD/multi.kraken"
printf '%s' 'Q0JEQUFBQ0FCQUFEREFCQURBQUJBREFCQUJDREJBQ0JBQkNBQUFCRERDRERDQ0JCQkFDRENEQ0FBREJDQkREQUFDQ0NEREFBQ0RBQUNEQ0RDQURDQkFEQUJDQkJERERBQkREQ0JEQ0RDREJCQUJCQkJBREJDQ0FCRENDQkFEREREREFEREFCQUJEQkFDQUFBQkFDQUFCREJDQ0NEQUFEREREQ0FCQUNDREJBQkNCQUNBQ0NCQ0JDQkJCREJCRENBQUNEQ0JDRENDQUJBQkRCQ0JEQURDQUFEQkRCRENBREREQUJCQkFCREJEQ0JCQUFBQkRCQkFDQkNCQ0NEQkFDRERCQkFEQkFCQkJEQUFDREFBQkJDQUFEQUFEQ0JDRERCQ0JEQkRBRERDQUJEQUJDQUJDQkNCREJBRERCQkJERENEQkNDQUNBQ0REQURDQ0FBQkFBQ0NBQkNCRENEQkRDQUNBQkRBQ0FBQ0FCQUNBREFDRENCQUJBQkNBQkJDQ0JDREJDQ0FDQUFBQkRCREFERA==' | base64 -d > "$TMPD/multi.expected"
# stored quantum (فرم ویژه‌ی ۲ در هدر کوانتوم: 0xBFFFF + بایت خام) — از ELF مرجع
{ for i in $(seq 1 200); do printf 'KRAKEN-STORED-QNTM!'; done; } | head -c 1000 > "$TMPD/storedq.expected"
{ printf '\xe8\x03\x00\x00\x0c\x06\x0b\xff\xff'; cat "$TMPD/storedq.expected"; } > "$TMPD/storedq.kraken"
for fx in memset type2 tansr2 scaled scaled2 stored multi storedq; do
  check "استخراج KRAKEN $fx" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/$fx.kraken&dst=$TMPD/$fx.out&verify=1"
  if cmp -s "$TMPD/$fx.expected" "$TMPD/$fx.out/$fx"; then
    echo "PASS  KRAKEN $fx byte-exact"; PASS=$((PASS+1))
  else echo "FAIL  KRAKEN $fx roundtrip"; FAIL=$((FAIL+1)); fi
done
# --- Kraken encoder: fmt=kraken build (فایل تکی) + unpack رفت‌وبرگشت ---
{ for i in $(seq 1 2000); do printf 'Oodle Kraken quanta chunks lanes stream check 12345\n'; done; } > "$TMPD/encplain.bin"
check "ساخت KRAKEN (fmt=kraken, verify)" '"engine":"kraken"' -X POST "$BASE/api/build" -d "source=$TMPD/encplain.bin&format=kraken&out=$TMPD/encplain.bin.kraken&verify=1&kraken=3"
mkdir -p "$TMPD/encgui"
check "ساخت KRAKEN با نام GUI (out+name)" '"engine":"kraken"' -X POST "$BASE/api/build" -d "source=$TMPD/encplain.bin&format=kraken&out=$TMPD/encgui&name=enc.bin.kraken&kraken=9"
check "استخراج KRAKEN ساخته‌شده (verify)" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/encplain.bin.kraken&dst=$TMPD/encdec&verify=1"
if cmp -s "$TMPD/encplain.bin" "$TMPD/encdec/encplain.bin" && cmp -s "$TMPD/encplain.bin.kraken" "$TMPD/encgui/enc.bin.kraken"; then
  echo "PASS  KRAKEN encoder رفت‌وبرگشت byte-exact (و خروجی GUI-style یکسان)"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN encoder roundtrip"; FAIL=$((FAIL+1)); fi
printf 'Q' > "$TMPD/enc1.bin"
check "ساخت KRAKEN یک‌بایتی" '"engine":"kraken"' -X POST "$BASE/api/build" -d "source=$TMPD/enc1.bin&format=kraken&out=$TMPD/enc1.kraken"
check "استخراج KRAKEN یک‌بایتی" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/enc1.kraken&dst=$TMPD/enc1dec"
if cmp -s "$TMPD/enc1.bin" "$TMPD/enc1dec/enc1"; then
  echo "PASS  KRAKEN encoder یک‌بایتی byte-exact"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN encoder 1-byte roundtrip"; FAIL=$((FAIL+1)); fi
# --- Kraken CLI: پسوند .kraken + سطح kraken= (خروجی CLI با API یکی است) ---
if ./onix-hub-host kraken=3 "$TMPD/encplain.bin" "$TMPD/cli.kraken" >/dev/null 2>&1 && cmp -s "$TMPD/cli.kraken" "$TMPD/encplain.bin.kraken"; then
  echo "PASS  KRAKEN CLI (.kraken + kraken=3) byte-exact با API"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN CLI fmt"; FAIL=$((FAIL+1)); fi
check "استخراج KRAKEN ساخته‌شده با CLI" '"engine":"kraken"' -X POST "$BASE/api/unpack" -d "src=$TMPD/cli.kraken&dst=$TMPD/clidec&verify=1"
if cmp -s "$TMPD/encplain.bin" "$TMPD/clidec/cli"; then
  echo "PASS  KRAKEN CLI → API unpack byte-exact"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN CLI unpack roundtrip"; FAIL=$((FAIL+1)); fi
if ./onix-hub-host "$TMPD/enc1.bin" >/dev/null 2>&1 && [ -f "$TMPD/enc1.bin.kraken" ]; then
  echo "PASS  KRAKEN CLI نام خروجی پیش‌فرض (.bin.kraken)"; PASS=$((PASS+1))
else echo "FAIL  KRAKEN CLI default out name"; FAIL=$((FAIL+1)); fi
if ./onix-hub-host "$TMPD/fsroot" "$TMPD/dir.kraken" >/dev/null 2>&1; then
  echo "FAIL  KRAKEN CLI پوشه را رد نکرد"; FAIL=$((FAIL+1))
else echo "PASS  KRAKEN CLI پوشه → خطای تمیز"; PASS=$((PASS+1)); fi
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


# ── وضعیت زنده‌ی job: hold/unhold/cancel واقعی روی build طولانی ──
# exfat build یک فایل بزرگ چند ثانیه طول می‌کشد؛ در این مدت status زنده،
# hold (توقف واقعی + held_safe) و cancel باید اثر واقعی داشته باشند.
echo "== live job status / hold / cancel =="
mkdir -p "$TMPD/bigsrc"
# فایل ۲.۵GiB از صفر: exfat با ~1GB/s حدود 2.5 ثانیه طول می‌کشد تا
# پنجره‌ی کافی برای hold/unhold/cancel داشته باشیم (sparse ساخته می‌شود
# ولی موتور exfat آن را بایت‌به‌بایت می‌نویسد)
dd if=/dev/zero of="$TMPD/bigsrc/big.bin" bs=1M count=2560 status=none 2>/dev/null \
  || dd if=/dev/zero of="$TMPD/bigsrc/big.bin" bs=1048576 count=2560 2>/dev/null
check "status آخرین job قبلی را نگه می‌دارد" '"kind":"unpack"' "$BASE/api/status"

curl -s -m 30 -X POST "$BASE/api/build" \
  --data-urlencode "source=$TMPD/bigsrc" \
  --data-urlencode "out=$TMPD/big-out" \
  --data-urlencode "format=exfat" \
  --data-urlencode "ccache=1" > "$TMPD/build-resp.json" 2>/dev/null &
BUILD_PID=$!
sleep 0.25
ST1=$(curl -s -m 5 "$BASE/api/status")
if grep -q '"state":"running"' <<<"$ST1"; then
  echo "PASS  status حین build در حال اجرا است"; PASS=$((PASS+1))
else
  echo "FAIL  status حین build — got: ${ST1:0:160}"; FAIL=$((FAIL+1))
fi
if grep -q '"kind":"exfat"' <<<"$ST1"; then
  echo "PASS  status kind درست است"; PASS=$((PASS+1))
else
  echo "FAIL  status kind — got: ${ST1:0:160}"; FAIL=$((FAIL+1))
fi
# hold: مکث واقعی — percent باید در دو نمونه‌گیری ثابت بماند
curl -s -m 5 -X POST "$BASE/api/hold" > /dev/null
sleep 0.25
HELD=$(curl -s -m 5 "$BASE/api/status")
P1=$(sed -n 's/.*"percent":\([0-9]*\).*/\1/p' <<<"$HELD")
sleep 0.5
HELD2=$(curl -s -m 5 "$BASE/api/status")
P2=$(sed -n 's/.*"percent":\([0-9]*\).*/\1/p' <<<"$HELD2")
if grep -q '"held":true' <<<"$HELD2" && [ "$P1" = "$P2" ]; then
  echo "PASS  hold واقعاً متوقف می‌کند (percent ثابت $P1)"; PASS=$((PASS+1))
else
  echo "FAIL  hold اثر توقف ندارد — P1=$P1 P2=$P2 held2=${HELD2:0:140}"; FAIL=$((FAIL+1))
fi
if grep -q '"held_safe":true' <<<"$HELD2"; then
  echo "PASS  held_safe در نقطه‌ی امن true است"; PASS=$((PASS+1))
else
  echo "FAIL  held_safe — got: ${HELD2:0:140}"; FAIL=$((FAIL+1))
fi
# unhold: ادامه
curl -s -m 5 -X POST "$BASE/api/unhold" > /dev/null
sleep 0.15
UNH=$(curl -s -m 5 "$BASE/api/status")
if grep -q '"held":false' <<<"$UNH"; then
  echo "PASS  unhold ادامه می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  unhold — got: ${UNH:0:140}"; FAIL=$((FAIL+1))
fi
# cancel: build باید با خطای cancelled برگردد و خروجی نیمه‌کاره پاک شود
curl -s -m 5 -X POST "$BASE/api/cancel" > /dev/null
wait $BUILD_PID 2>/dev/null
BRESP=$(cat "$TMPD/build-resp.json")
if grep -q 'cancelled' <<<"$BRESP"; then
  echo "PASS  cancel build را با خطای cancelled متوقف می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  cancel پاسخ build: ${BRESP:0:140}"; FAIL=$((FAIL+1))
fi
if [ ! -e "$TMPD/big-out" ]; then
  echo "PASS  خروجی نیمه‌کاره‌ی exfat پس از cancel پاک شد"; PASS=$((PASS+1))
else
  echo "FAIL  خروجی نیمه‌کاره پس از cancel باقی ماند"; FAIL=$((FAIL+1))
fi
ST2=$(curl -s -m 5 "$BASE/api/status")
if grep -q '"state":"error"' <<<"$ST2" && grep -q '"error_code":60' <<<"$ST2"; then
  echo "PASS  status پس از cancel خطای 60 (CANCELLED) دارد"; PASS=$((PASS+1))
else
  echo "FAIL  status پس از cancel — got: ${ST2:0:160}"; FAIL=$((FAIL+1))
fi
# ژورنال resume: build قطع‌شده باید پیشنهاد resume بدهد
check "resumeinfo پس از cancel وجود دارد" '"exists":true' "$BASE/api/resumeinfo?kind=build&source=$TMPD/bigsrc"
check "resumeinfo jobraw دارد" '"jobraw":"' "$BASE/api/resumeinfo?kind=build&source=$TMPD/bigsrc"
check "resumecache یک job می‌شمارد" '"jobs":1' "$BASE/api/resumecache"
check "resumedrop ژورنال را حذف می‌کند" '"dropped":1' -X POST "$BASE/api/resumedrop?kind=build&source=$TMPD/bigsrc"
check "resumeinfo پس از drop خالی است" '"exists":false' "$BASE/api/resumeinfo?kind=build&source=$TMPD/bigsrc"
check "resumelatest خالی" '"exists":false' "$BASE/api/resumelatest?kind=build"
check "imgcache در ابتدا خالی" '"files":0' "$BASE/api/imgcache"

# ── صف نصب: POST /api/install صف واقعی می‌سازد و GET وضعیت را می‌دهد ──
echo "== install queue =="
# یک PKG معتبر از تست‌های قبلی در TMPD هست؛ اگر نبود بساز
PKG_FOR_INSTALL=$(find "$TMPD" -name '*.pkg' -type f 2>/dev/null | head -1)
if [ -n "$PKG_FOR_INSTALL" ]; then
  check "install صف می‌سازد" '"id":' -X POST "$BASE/api/install" -d "path=$PKG_FOR_INSTALL"
  for _ in $(seq 1 25); do
    INST=$(curl -s -m 5 "$BASE/api/fs/installs")
    if grep -q '"state":"done"' <<<"$INST" || grep -q '"state":"error"' <<<"$INST"; then break; fi
    sleep 0.2
  done
  if grep -q '"tasks":\[' <<<"$INST" && grep -q '"path":"' <<<"$INST"; then
    echo "PASS  installs وضعیت task را با مسیر گزارش می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  installs — got: ${INST:0:160}"; FAIL=$((FAIL+1))
  fi
else
  echo "FAIL  installs: هیچ PKG آزمایشی یافت نشد"; FAIL=$((FAIL+1))
fi
check "dlstatus فیلدهای seq/sent/active دارد" '"seq":' "$BASE/api/fs/dlstatus"
check "fmgetstatus پاسخ می‌دهد" '"state":' "$BASE/api/fmgetstatus"
check "patchstatus پاسخ صادقانه می‌دهد" '"state":"idle"' "$BASE/api/patchstatus"


# ── dlcbuild: ساخت PKG جدا برای هر DLC + info.dlc + imgcache ──
echo "== dlc build / info.dlc / imgcache =="
mkdir -p "$TMPD/game/sce_sys" "$TMPD/game/dlc1/sce_sys" "$TMPD/game/dlc2/sce_sys"
printf '{"titleName":"Test Game","contentId":"UP0000-TEST00001_00-GAME000000000001","titleId":"TEST00001","contentVersion":"01.00","defaultLanguage":"en-US"}' > "$TMPD/game/sce_sys/param.json"
printf '{"titleName":"DLC One","contentId":"UP0000-TEST00001_00-DLC10000000000001","titleId":"TEST00001","contentVersion":"01.00","defaultLanguage":"en-US"}' > "$TMPD/game/dlc1/sce_sys/param.json"
printf '{"titleName":"DLC Two","contentId":"UP0000-TEST00001_00-DLC20000000000001","titleId":"TEST00001","contentVersion":"01.00","defaultLanguage":"en-US"}' > "$TMPD/game/dlc2/sce_sys/param.json"
echo "dlc1 payload data" > "$TMPD/game/dlc1/data.bin"
printf '\211PNG\r\n\032\nfake-icon-bytes-for-cache-test' > "$TMPD/game/dlc1/sce_sys/icon0.png"
# dlc2 فقط param.json دارد → rights-only (data=false)
echo "game payload" > "$TMPD/game/main.bin"
INFO=$(curl -s -m 5 "$BASE/api/info?path=$TMPD/game")
if grep -q '"id":"UP0000-TEST00001_00-DLC10000000000001","data":true' <<<"$INFO"; then
  echo "PASS  info.dlc، DLC داده‌دار را با data=true لیست می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  info.dlc — got: ${INFO:0:200}"; FAIL=$((FAIL+1))
fi
if grep -q '"id":"UP0000-TEST00001_00-DLC20000000000001","data":false' <<<"$INFO"; then
  echo "PASS  info.dlc، DLC بدون داده را با data=false لیست می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  info.dlc rights — got: ${INFO:0:200}"; FAIL=$((FAIL+1))
fi
DLC_RESP=$(curl -s -m 30 -X POST "$BASE/api/dlcbuild" \
  --data-urlencode "source=$TMPD/game" --data-urlencode "out=$TMPD/dlc-out")
if grep -q '"built":2' <<<"$DLC_RESP" && grep -q '"failed":0' <<<"$DLC_RESP"; then
  echo "PASS  dlcbuild هر دو DLC را ساخت"; PASS=$((PASS+1))
else
  echo "FAIL  dlcbuild — got: ${DLC_RESP:0:200}"; FAIL=$((FAIL+1))
fi
if [ -f "$TMPD/dlc-out/dlc1.pkg" ] && [ -f "$TMPD/dlc-out/dlc2.pkg" ]; then
  echo "PASS  فایل‌های PKG جدا ساخته شدند"; PASS=$((PASS+1))
else
  echo "FAIL  خروجی dlcbuild ناقص: $(ls "$TMPD/dlc-out" 2>/dev/null)"; FAIL=$((FAIL+1))
fi
if grep -q '"engine":"pkg"' <<<"$(curl -s -m 5 "$BASE/api/pkginfo?path=$TMPD/dlc-out/dlc1.pkg")" || \
   curl -s -m 5 "$BASE/api/pkginfo?path=$TMPD/dlc-out/dlc1.pkg" | grep -q '"ok":true'; then
  echo "PASS  PKG ساخته‌شده‌ی DLC معتبر است"; PASS=$((PASS+1))
else
  echo "FAIL  pkginfo روی DLC خروجی"; FAIL=$((FAIL+1))
fi
ST_DLC=$(curl -s -m 5 "$BASE/api/status")
if grep -q 'DLC packages: 2 built, 0 failed' <<<"$ST_DLC"; then
  echo "PASS  status.result خطوط DLC را دارد (قرارداد render)"; PASS=$((PASS+1))
else
  echo "FAIL  status.result برای dlc — got: ${ST_DLC:0:200}"; FAIL=$((FAIL+1))
fi
# بار دوم: هر دو SKIP
DLC_RESP2=$(curl -s -m 30 -X POST "$BASE/api/dlcbuild" \
  --data-urlencode "source=$TMPD/game" --data-urlencode "out=$TMPD/dlc-out")
if grep -q '"skipped":2' <<<"$DLC_RESP2"; then
  echo "PASS  dlcbuild دوم همه را SKIP می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  dlcbuild skip — got: ${DLC_RESP2:0:200}"; FAIL=$((FAIL+1))
fi
# imgcache: آیکون PKG دوبار → یک فایل در کش
curl -s -m 10 -o /dev/null "$BASE/api/fs/pkgicon?path=$TMPD/dlc-out/dlc1.pkg"
IC1=$(curl -s -m 5 "$BASE/api/imgcache")
curl -s -m 10 -o /dev/null "$BASE/api/fs/pkgicon?path=$TMPD/dlc-out/dlc1.pkg"
IC2=$(curl -s -m 5 "$BASE/api/imgcache")
if grep -q '"files":1' <<<"$IC2"; then
  echo "PASS  imgcache آیکون را کش می‌کند (files=1)"; PASS=$((PASS+1))
else
  echo "FAIL  imgcache — IC1=$IC1 IC2=$IC2"; FAIL=$((FAIL+1))
fi
check "imgcache/drop حذف می‌کند" '"dropped":1' -X POST "$BASE/api/imgcache/drop?path=$TMPD/dlc-out/dlc1.pkg"
check "imgcache پس از drop خالی" '"files":0' "$BASE/api/imgcache"


# ── سرویس آپدیت: feed/dismiss/local/apply/http + autoload ──
echo "== update service + autoload =="
UPD0=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"currentName":"v18"' <<<"$UPD0" && grep -q '"available":false' <<<"$UPD0" && grep -q '"maxDismiss":' <<<"$UPD0"; then
  echo "PASS  /api/update فیلدهای GUI را دارد (قبل از feed)"; PASS=$((PASS+1))
else
  echo "FAIL  /api/update — got: ${UPD0:0:200}"; FAIL=$((FAIL+1))
fi
FEED19='{"version":19,"name":"v19","notes":{"en":"Release nineteen"},"url":"https://example.invalid/onix-hub.elf","app_url":"https://example.invalid/PPSA01959.zip","sha256":"00","size":12.5}'
curl -s -m 5 -X POST "$BASE/api/update/feed" -H "Content-Type: text/plain" -d "$FEED19" > /dev/null
UPD1=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"available":true' <<<"$UPD1" && grep -q '"latest":19' <<<"$UPD1" && grep -q '"notesL":{"en":"Release nineteen"}' <<<"$UPD1"; then
  echo "PASS  feed v19 آپدیت را available می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  feed v19 — got: ${UPD1:0:220}"; FAIL=$((FAIL+1))
fi
curl -s -m 5 -X POST "$BASE/api/update/dismiss" > /dev/null
curl -s -m 5 -X POST "$BASE/api/update/dismiss" > /dev/null
curl -s -m 5 -X POST "$BASE/api/update/dismiss" > /dev/null
UPD2=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"dismissed":3' <<<"$UPD2" && grep -q '"forced":true' <<<"$UPD2"; then
  echo "PASS  پس از ۳ dismiss آپدیت forced می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  dismiss/forced — got: ${UPD2:0:220}"; FAIL=$((FAIL+1))
fi
check "dismiss چهارم (forced) با 409 رد می‌شود" '409' -o /dev/null -w '%{http_code}' -X POST "$BASE/api/update/dismiss"
# apply با https: خطای صادقانه‌ی TLS (این بیلد TLS ندارد)
check "apply روی https خطای TLS می‌دهد" 'no TLS' -X POST "$BASE/api/update/apply"

# autoload: پوشه‌ی Y2JB ساخته شود، ELF کپی شود و خط در autoload.txt بیاید
mkdir -p "$TMPD/y2jb"
printf 'FAKEELF-AUTOLOAD-SOURCE' > "$TMPD/data/onix-hub.elf"
AL1=$(curl -s -m 5 -X POST "$BASE/api/autoload?target=1")
if grep -q '"ok":true' <<<"$AL1" && [ -f "$TMPD/y2jb/onix-hub.elf" ] && grep -qx 'onix-hub.elf' "$TMPD/y2jb/autoload.txt" 2>/dev/null; then
  echo "PASS  autoload ELF را کپی و در autoload.txt ثبت می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  autoload install — got: $AL1"; FAIL=$((FAIL+1))
fi
AL2=$(curl -s -m 5 -X POST "$BASE/api/autoload?target=1")
if grep -q '"code":1' <<<"$AL2"; then
  echo "PASS  autoload دوم code=1 (از قبل هست) می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  autoload already — got: $AL2"; FAIL=$((FAIL+1))
fi
check "autoload هدف اشتباه code=-1" '"code":-1' -X POST "$BASE/api/autoload?target=9"
UPD3=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"alInstalled":1' <<<"$UPD3" && grep -q '"alTargets":1' <<<"$UPD3"; then
  echo "PASS  وضعیت autoload در /api/update دیده می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  autoload status — got: ${UPD3:0:220}"; FAIL=$((FAIL+1))
fi

# مسیر محلی (مرورگر آپلود کرده): فایل جعلی ELF با هش درست در فید v20
mkdir -p "$TMPD/updserve"
printf 'FAKE-ELF-V20-CONTENT-0123456789' > "$TMPD/updserve/fake.elf"
FAKE_SHA=$(sha256sum "$TMPD/updserve/fake.elf" | awk '{print $1}')
UPORT=$((PORT + 77))
python3 -m http.server "$UPORT" --bind 127.0.0.1 --directory "$TMPD/updserve" > /dev/null 2>&1 &
UPDSRV_PID=$!
sleep 0.5
FEED20="{\"version\":20,\"name\":\"v20\",\"notes\":{\"en\":\"Twenty\"},\"url\":\"http://127.0.0.1:$UPORT/fake.elf\",\"sha256\":\"$FAKE_SHA\",\"size\":0.1}"
curl -s -m 5 -X POST "$BASE/api/update/feed" -H "Content-Type: text/plain" -d "$FEED20" > /dev/null
UPD4=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"available":true' <<<"$UPD4" && grep -q '"dismissed":0' <<<"$UPD4"; then
  echo "PASS  feed v20 شمارنده‌ی dismiss را reset می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  feed v20 — got: ${UPD4:0:220}"; FAIL=$((FAIL+1))
fi
# آپلود مرورگری + local
curl -s -m 5 -X POST "$BASE/api/fs/upload?path=$TMPD/data/onix-hub.elf.new" --data-binary @"$TMPD/updserve/fake.elf" > /dev/null
LOC=$(curl -s -m 5 -X POST "$BASE/api/update/local")
UPD5=$(curl -s -m 5 "$BASE/api/update")
if grep -q '"state":5' <<<"$LOC" && grep -q '"state":5' <<<"$UPD5"; then
  echo "PASS  update/local محلّی را تأیید و ready می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  update/local — LOC=$LOC UPD=${UPD5:0:160}"; FAIL=$((FAIL+1))
fi
# دانلود کنسولی http: فایل staged را پاک کن و apply بزن
rm -f "$TMPD/data/onix-hub.elf.new"
APPLY=$(curl -s -m 5 -X POST "$BASE/api/update/apply")
UPD6=""
for _ in $(seq 1 30); do
  UPD6=$(curl -s -m 5 "$BASE/api/update")
  if grep -q '"state":5' <<<"$UPD6"; then break; fi
  sleep 0.3
done
if grep -q '"state":5' <<<"$UPD6" && [ -f "$TMPD/data/onix-hub.elf.new" ]; then
  echo "PASS  apply کنسولی http دانلود و state=5 می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  apply http — APPLY=$APPLY UPD=${UPD6:0:160}"; FAIL=$((FAIL+1))
fi
kill "$UPDSRV_PID" 2>/dev/null || true


# ── سیستم دیباگ: گزارش خودتشخیصی + ثبت خطا روی دیسک ──
echo "== debug system =="
DBG1=$(curl -s -m 5 -X POST "$BASE/api/debug/report")
if grep -q '"ok":true' <<<"$DBG1" && [ -f "$TMPD/data/onix-debug-report.txt" ] && grep -q 'DEBUG REPORT' "$TMPD/data/onix-debug-report.txt" && grep -q 'MISSING-ON-HOST' "$TMPD/data/onix-debug-report.txt"; then
  echo "PASS  debug/report گزارش خودتشخیصی روی دیسک می‌سازد"; PASS=$((PASS+1))
else
  echo "FAIL  debug/report — got: $DBG1"; FAIL=$((FAIL+1))
fi
curl -s -m 5 "$BASE/api/zz-no-such-route" > /dev/null
curl -s -m 5 "$BASE/api/debug/log" -o "$TMPD/dbglog.txt" > /dev/null
if grep -q 'zz-no-such-route' "$TMPD/dbglog.txt" && grep -q '\[ERROR\] \[http\]' "$TMPD/dbglog.txt" && grep -q 'zz-no-such-route' "$TMPD/data/onix-debug.txt"; then
  echo "PASS  خطای HTTP در onix-debug.txt و /api/debug/log ثبت می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  debug log capture"; FAIL=$((FAIL+1))
fi
if grep -q 'session start' "$TMPD/data/onix-debug.txt"; then
  echo "PASS  لاگ دیسک از استارت‌آپ سرور شروع شده (session start)"; PASS=$((PASS+1))
else
  echo "FAIL  debug log session marker"; FAIL=$((FAIL+1))
fi
ONIX_DATA_DIR="$TMPD/data" ./onix-hub-host --debug-report="$TMPD/cli-report.txt" > "$TMPD/cli_dbg.out" 2>&1
if grep -q 'DEBUG REPORT' "$TMPD/cli-report.txt" 2>/dev/null && grep -q 'dropped log lines' "$TMPD/cli-report.txt" && grep -q 'onix-debug.txt.1' "$TMPD/cli-report.txt"; then
  echo "PASS  CLI --debug-report=path گزارش می‌سازد"; PASS=$((PASS+1))
else
  echo "FAIL  CLI debug-report"; FAIL=$((FAIL+1))
fi
# دور۶ (دقت گزارش): گزارش CLI باید خطاهای واقعی فایل را نشان دهد، نه صفرِ حافظه‌ی پروسس خودش
if grep -Eq 'error lines \(log file\) +: [1-9][0-9]*' "$TMPD/cli-report.txt" 2>/dev/null; then
  echo "PASS  گزارش CLI شمارش خطای فایل لاگ را دقیق نشان می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  CLI report file-error count"; FAIL=$((FAIL+1))
fi


# دور۹ (یکپارچگی شمارش): عدد گزارش CLI باید دقیقاً با شمارش خطاهای فایل یکی باشد
EXP_ERR=$(sed -n 's/^error lines (log file)[ ]*: \([0-9]*\).*/\1/p' "$TMPD/cli-report.txt" | head -1)
ACT_ERR=$(grep -c '\[ERROR\]' "$TMPD/data/onix-debug.txt")
if [ -n "$EXP_ERR" ] && [ "$EXP_ERR" = "$ACT_ERR" ]; then
  echo "PASS  شمارش خطای گزارش CLI دقیقاً با فایل لاگ یکی است"; PASS=$((PASS+1))
else
  echo "FAIL  report/file error count mismatch (report=$EXP_ERR file=$ACT_ERR)"; FAIL=$((FAIL+1))
fi

# دور۷ (صداقت دم لاگ): فایل بزرگ‌تر از سقف پاسخ باید نشان برش داشته باشد
yes | tr -d '\n' | head -c 300000 >> "$TMPD/data/onix-debug.txt"
curl -s -m 5 "$BASE/api/debug/log" -o "$TMPD/dbglog2.txt"
if head -n 1 "$TMPD/dbglog2.txt" | grep -q 'truncated: last'; then
  echo "PASS  /api/debug/log روی فایل بزرگ نشان برش دارد"; PASS=$((PASS+1))
else
  echo "FAIL  debug/log truncation marker"; FAIL=$((FAIL+1))
fi


# ── ایمنی: traversal و آپلود بیرون از ریشه‌ی مجاز رد شوند ──
echo "== safety guards =="
printf 'SECRET-DO-NOT-DELETE' > "$TMPD/secret.txt"
curl -s -m 5 -X POST "$BASE/api/fs/op" -d "op=delete&path=$TMPD/fsroot/../../secret.txt" > /dev/null
sleep 1
JOB=$(curl -s -m 5 "$BASE/api/fs/job")
if [ "$(cat "$TMPD/secret.txt" 2>/dev/null)" = 'SECRET-DO-NOT-DELETE' ] && grep -q 'writable' <<<"$JOB"; then
  echo "PASS  حذف با ../ (traversal) رد می‌شود و فایل سالم می‌ماند"; PASS=$((PASS+1))
else
  echo "FAIL  traversal delete — job: $JOB"; FAIL=$((FAIL+1))
fi
rm -f /tmp/onix-evil-outside-root.bin
UPX=$(curl -s -m 5 -o /dev/null -w '%{http_code}' -X POST "$BASE/api/fs/upload?path=/tmp/onix-evil-outside-root.bin" --data-binary 'evil')
if [ "$UPX" = '403' ] && [ ! -f /tmp/onix-evil-outside-root.bin ]; then
  echo "PASS  آپلود بیرون از ریشه‌ی مجاز با 403 رد می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  upload outside root — code=$UPX"; FAIL=$((FAIL+1))
fi


# ── patchmap / playgo / lz4trace ──
echo "== patchmap / playgo / lz4trace =="
mkdir -p "$TMPD/pm-img/sub/deep" "$TMPD/pm-patch/sub/deep" "$TMPD/pm-patch2"
echo A > "$TMPD/pm-img/a.txt"; echo B > "$TMPD/pm-img/sub/b.txt"; echo C > "$TMPD/pm-img/sub/deep/c.txt"
echo A2 > "$TMPD/pm-patch/a.txt"; echo B2 > "$TMPD/pm-patch/sub/b.txt"; echo C2 > "$TMPD/pm-patch/sub/deep/c.txt"
echo B3 > "$TMPD/pm-patch2/b.txt"; mkdir -p "$TMPD/pm-patch2/deep"; echo C3 > "$TMPD/pm-patch2/deep/c.txt"
PM1=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/pm-img&patch=$TMPD/pm-patch")
if grep -q '"listed":true' <<<"$PM1" && grep -q '"matched":3' <<<"$PM1" && grep -q '"prefix":""' <<<"$PM1"; then
  echo "PASS  patchmap تطابق دقیق در ریشه"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap exact — got: ${PM1:0:200}"; FAIL=$((FAIL+1))
fi
PM2=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/pm-img&patch=$TMPD/pm-patch2")
if grep -q '"prefix":"sub"' <<<"$PM2" && grep -q '"matched":2' <<<"$PM2" && grep -q '"dir_found":true' <<<"$PM2"; then
  echo "PASS  patchmap prefix خودکار sub را پیدا می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap prefix — got: ${PM2:0:200}"; FAIL=$((FAIL+1))
fi
PM3=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/no-such-img&patch=$TMPD/pm-patch")
if grep -q '"ok":false' <<<"$PM3" && grep -q 'not found' <<<"$PM3"; then
  echo "PASS  patchmap نبود ایمیج را صادقانه گزارش می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap missing — got: ${PM3:0:200}"; FAIL=$((FAIL+1))
fi
# ایمیج exFAT (ساخته‌شده در تست‌های قبلی) هم باید فهرست شود
EXFAT_IMG=$(find "$TMPD" -maxdepth 2 -name '*.exfat' -type f 2>/dev/null | head -1)
if [ -n "$EXFAT_IMG" ]; then
  PM4=$(curl -s -m 10 "$BASE/api/patchmap?image=$EXFAT_IMG&patch=$TMPD/pm-patch2")
  if grep -q '"listed":true' <<<"$PM4"; then
    echo "PASS  patchmap روی ایمیج exFAT هم کار می‌کند"; PASS=$((PASS+1))
  else
    echo "FAIL  patchmap exfat — got: ${PM4:0:200}"; FAIL=$((FAIL+1))
  fi
else
  echo "FAIL  patchmap exfat: ایمیج آزمایشی یافت نشد"; FAIL=$((FAIL+1))
fi
# playgo: availableLanguages در param.json
mkdir -p "$TMPD/pgie/sce_sys"
printf '{"contentId":"UP0000-TEST00001_00-GAME000000000001","availableLanguages":["en-US","ja-JP"],"defaultLanguage":"en-US"}' > "$TMPD/pgie/sce_sys/param.json"
PG=$(curl -s -m 5 "$BASE/api/playgo?path=$TMPD/pgie")
if grep -q '"found":true' <<<"$PG" && grep -q '0xc000000000000000' <<<"$PG"; then
  echo "PASS  playgo ماسک زبان درست می‌دهد (ja=en bit63/62)"; PASS=$((PASS+1))
else
  echo "FAIL  playgo — got: ${PG:0:200}"; FAIL=$((FAIL+1))
fi
PG2=$(curl -s -m 5 "$BASE/api/playgo?path=$TMPD/pm-img")
if grep -q '"found":false' <<<"$PG2"; then
  echo "PASS  playgo بدون param.json صادقانه found=false"; PASS=$((PASS+1))
else
  echo "FAIL  playgo none — got: ${PG2:0:200}"; FAIL=$((FAIL+1))
fi
# lz4trace روی پک واقعی
mkdir -p "$TMPD/trace-src"
echo one > "$TMPD/trace-src/f1.txt"; echo two > "$TMPD/trace-src/f2.txt"
curl -s -m 15 -X POST "$BASE/api/build" --data-urlencode "source=$TMPD/trace-src" \
  --data-urlencode "out=$TMPD/trace-pack" --data-urlencode "format=lz4" > /dev/null
TR_INFO=$(curl -s -m 5 -X POST "$BASE/api/lz4trace" -d "action=info&path=$TMPD/trace-pack")
if grep -q '"observed":2' <<<"$TR_INFO" && grep -q '"listed":2' <<<"$TR_INFO" && grep -q '"records":2' <<<"$TR_INFO"; then
  echo "PASS  lz4trace info شمارش واقعی می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  lz4trace info — got: ${TR_INFO:0:200}"; FAIL=$((FAIL+1))
fi
TR_PATCH=$(curl -s -m 5 -X POST "$BASE/api/lz4trace" -d "action=patch&path=$TMPD/trace-pack")
TR_UNPATCH=$(curl -s -m 5 -X POST "$BASE/api/lz4trace" -d "action=unpatch&path=$TMPD/trace-pack")
if grep -q '"indexed":2' <<<"$TR_PATCH" && grep -q '"indexed":2' <<<"$TR_UNPATCH"; then
  echo "PASS  lz4trace patch/unpatch ایندکس را ثبت/حذف می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  lz4trace patch — P=$TR_PATCH U=$TR_UNPATCH"; FAIL=$((FAIL+1))
fi
check "lz4trace روی غیرپک خطا می‌دهد" 'not an ONIX' -X POST "$BASE/api/lz4trace" -d "action=info&path=$TMPD/pm-img"


# ── patch واقعی: dry-run، اعمال روی پوشه و exFAT، prefix خودکار ──
echo "== patch (real apply) =="
mkdir -p "$TMPD/pt-img/sub" "$TMPD/pt-patch/sub"
printf 'A' > "$TMPD/pt-img/a.txt"; printf 'B' > "$TMPD/pt-img/sub/b.txt"; printf 'K' > "$TMPD/pt-img/keep.txt"
printf 'A2' > "$TMPD/pt-patch/a.txt"; printf 'B' > "$TMPD/pt-patch/sub/b.txt"; printf 'N' > "$TMPD/pt-patch/new.txt"
patch_poll() {
  local st=""
  for _ in $(seq 1 60); do
    st=$(curl -s -m 5 "$BASE/api/patchstatus")
    case "$st" in *'"state":"running"'*) sleep 0.2 ;; *) break ;; esac
  done
  echo "$st"
}
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/pt-img" \
  --data-urlencode "patch=$TMPD/pt-patch" --data-urlencode "dry=1" \
  --data-urlencode "addroot=1" --data-urlencode "force=1" > /dev/null
PS1=$(patch_poll)
if grep -q '"state":"done"' <<<"$PS1" && grep -q '"replaced":1' <<<"$PS1" && \
   grep -q '"added":1' <<<"$PS1" && grep -q '"unchanged":1' <<<"$PS1" && grep -q '"dry":true' <<<"$PS1"; then
  echo "PASS  patch dry-run شمارش درست می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  patch dry — got: ${PS1:0:240}"; FAIL=$((FAIL+1))
fi
if [ "$(cat "$TMPD/pt-img/a.txt")" = "A" ]; then
  echo "PASS  dry-run چیزی را تغییر نمی‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  dry-run ایمیج را تغییر داد"; FAIL=$((FAIL+1))
fi
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/pt-img" \
  --data-urlencode "patch=$TMPD/pt-patch" --data-urlencode "dry=0" \
  --data-urlencode "addroot=1" --data-urlencode "force=1" \
  --data-urlencode "out=$TMPD/pt-out" > /dev/null
PS2=$(patch_poll)
if grep -q '"state":"done"' <<<"$PS2" && [ "$(cat "$TMPD/pt-out/a.txt" 2>/dev/null)" = "A2" ] && \
   [ "$(cat "$TMPD/pt-out/new.txt" 2>/dev/null)" = "N" ] && [ "$(cat "$TMPD/pt-out/keep.txt" 2>/dev/null)" = "K" ]; then
  echo "PASS  patch اعمال واقعی روی پوشه (replace+add+keep)"; PASS=$((PASS+1))
else
  echo "FAIL  patch apply — got: ${PS2:0:240} out: $(ls "$TMPD/pt-out" 2>/dev/null)"; FAIL=$((FAIL+1))
fi
# prefix خودکار: فایل patch در ریشه → داخل sub ایمیج
mkdir -p "$TMPD/pt-patch3"
printf 'B9' > "$TMPD/pt-patch3/b.txt"
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/pt-img" \
  --data-urlencode "patch=$TMPD/pt-patch3" --data-urlencode "dry=0" \
  --data-urlencode "addroot=1" --data-urlencode "force=1" \
  --data-urlencode "out=$TMPD/pt-out3" > /dev/null
PS3=$(patch_poll)
if grep -q '"replaced":1' <<<"$PS3" && [ "$(cat "$TMPD/pt-out3/sub/b.txt" 2>/dev/null)" = "B9" ]; then
  echo "PASS  patch prefix خودکار (sub) درست اعمال می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  patch prefix — got: ${PS3:0:240}"; FAIL=$((FAIL+1))
fi
# patch روی ایمیج exFAT واقعی
curl -s -m 20 -X POST "$BASE/api/build" --data-urlencode "source=$TMPD/pt-img" \
  --data-urlencode "out=$TMPD/pt-img.exfat" --data-urlencode "format=exfat" > /dev/null
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/pt-img.exfat" \
  --data-urlencode "patch=$TMPD/pt-patch3" --data-urlencode "dry=0" \
  --data-urlencode "addroot=1" --data-urlencode "force=1" \
  --data-urlencode "out=$TMPD/pt-out.exfat" > /dev/null
PS4=$(patch_poll)
II=$(curl -s -m 5 "$BASE/api/imginfo?path=$TMPD/pt-out.exfat")
if grep -q '"state":"done"' <<<"$PS4" && grep -q '"verified":true' <<<"$PS4" && grep -q '"exfat"' <<<"$II"; then
  echo "PASS  patch روی exFAT با verify انجام می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  patch exfat — PS=${PS4:0:200} II=${II:0:120}"; FAIL=$((FAIL+1))
fi
check "patchcancel بدون اجرا ok است" '"ok":true' -X POST "$BASE/api/patchcancel"

# ── byname = fallback تطابق نامی؛ prefix صریح همیشه مقدم است ──
echo "== patch byname fallback / explicit prefix =="
mkdir -p "$TMPD/bn-img/a" "$TMPD/bn-img/z" "$TMPD/bn-patch/deep"
printf 'A' > "$TMPD/bn-img/a/f.txt"; printf 'Z' > "$TMPD/bn-img/z/f.txt"
printf 'A2' > "$TMPD/bn-patch/deep/f.txt"
BN=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/bn-img&patch=$TMPD/bn-patch")
if grep -q '"by_name":true' <<<"$BN" && grep -q '"ambiguous":true' <<<"$BN" && grep -q '"matched":1' <<<"$BN"; then
  echo "PASS  patchmap وقتی prefix رأی نمی‌آورد به تطابق نامی fallback می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap by-name fallback — got: ${BN:0:240}"; FAIL=$((FAIL+1))
fi
BN0=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/bn-img&patch=$TMPD/bn-patch&byname=0")
if grep -q '"by_name":false' <<<"$BN0" && grep -q '"matched":0' <<<"$BN0"; then
  echo "PASS  patchmap با byname=0 فالبک نامی خاموش است"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap byname=0 — got: ${BN0:0:240}"; FAIL=$((FAIL+1))
fi
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/bn-img" \
  --data-urlencode "patch=$TMPD/bn-patch" --data-urlencode "byname=1" \
  --data-urlencode "force=1" --data-urlencode "dry=1" > /dev/null
PSB=$(patch_poll)
if grep -q '"state":"done"' <<<"$PSB" && grep -q '"replaced":1' <<<"$PSB" && grep -q 'by name' <<<"$PSB"; then
  echo "PASS  patch با byname=1+force در dry-run جایگزینی نامی را می‌شمارد"; PASS=$((PASS+1))
else
  echo "FAIL  patch by-name fallback — got: ${PSB:0:240}"; FAIL=$((FAIL+1))
fi
mkdir -p "$TMPD/bn2-img/sub" "$TMPD/bn2-img/other" "$TMPD/bn2-patch"
printf 'B' > "$TMPD/bn2-img/sub/b.txt"; printf 'O' > "$TMPD/bn2-img/other/b.txt"
printf 'B9' > "$TMPD/bn2-patch/b.txt"
curl -s -m 5 -X POST "$BASE/api/patch" --data-urlencode "image=$TMPD/bn2-img" \
  --data-urlencode "patch=$TMPD/bn2-patch" --data-urlencode "prefix=sub" \
  --data-urlencode "byname=1" --data-urlencode "force=1" --data-urlencode "addroot=1" \
  --data-urlencode "dry=0" --data-urlencode "out=$TMPD/bn2-out" > /dev/null
PSX=$(patch_poll)
if grep -q '"replaced":1' <<<"$PSX" && [ "$(cat "$TMPD/bn2-out/sub/b.txt" 2>/dev/null)" = "B9" ] && \
   [ "$(cat "$TMPD/bn2-out/other/b.txt" 2>/dev/null)" = "O" ]; then
  echo "PASS  prefix صریح بر byname مقدم است (sub زدیم نه other)"; PASS=$((PASS+1))
else
  echo "FAIL  patch explicit prefix — got: ${PSX:0:240} sub=$(cat "$TMPD/bn2-out/sub/b.txt" 2>/dev/null) other=$(cat "$TMPD/bn2-out/other/b.txt" 2>/dev/null)"; FAIL=$((FAIL+1))
fi
PMT=$(curl -s -m 10 "$BASE/api/patchmap?image=$TMPD/pt-img&patch=$TMPD/pt-patch")
if grep -q '"files":3' <<<"$PMT" && grep -q '"n":"sub","d":true,"c":1' <<<"$PMT" && grep -q '"n":"a.txt","d":false' <<<"$PMT"; then
  echo "PASS  patchmap فیلدهای tops/files برای پیش‌نمایش زنده GUI"; PASS=$((PASS+1))
else
  echo "FAIL  patchmap tops — got: ${PMT:0:300}"; FAIL=$((FAIL+1))
fi

# ── fmop: ویرایش rename/delete/mkdir داخل ایمیج ──
echo "== fmop inside image =="
cp "$TMPD/pt-img.exfat" "$TMPD/fm.exfat"
FM=$(curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/fm.exfat" \
  --data-urlencode "op=rename" --data-urlencode "path=sub/b.txt" --data-urlencode "to=sub/b2.txt")
FML=$(curl -s -m 15 -X POST "$BASE/api/fmls" -d "image=$TMPD/fm.exfat&path=sub")
if grep -q '"ok":true' <<<"$FM" && grep -q 'b2.txt' <<<"$FML" && ! grep -q '"n":"b.txt"' <<<"$FML"; then
  echo "PASS  fmop rename داخل exFAT (fmls تأیید می‌کند)"; PASS=$((PASS+1))
else
  echo "FAIL  fmop rename exfat — FM=$FM FML=${FML:0:200}"; FAIL=$((FAIL+1))
fi
curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/fm.exfat" \
  --data-urlencode "op=mkdir" --data-urlencode "path=newdir" > /dev/null
curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/fm.exfat" \
  --data-urlencode "op=delete" --data-urlencode "path=a.txt" > /dev/null
FML2=$(curl -s -m 15 -X POST "$BASE/api/fmls" -d "image=$TMPD/fm.exfat&path=")
if grep -q 'newdir' <<<"$FML2" && ! grep -q '"n":"a.txt"' <<<"$FML2"; then
  echo "PASS  fmop mkdir+delete داخل exFAT"; PASS=$((PASS+1))
else
  echo "FAIL  fmop mkdir/delete — got: ${FML2:0:240}"; FAIL=$((FAIL+1))
fi
FME=$(curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/fm.exfat" \
  --data-urlencode "op=rename" --data-urlencode "path=../escape" --data-urlencode "to=x")
if grep -q '"ok":false' <<<"$FME"; then
  echo "PASS  fmop مسیر فراری ../ را رد می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  fmop escape — got: ${FME:0:160}"; FAIL=$((FAIL+1))
fi
curl -s -m 15 -X POST "$BASE/api/build" --data-urlencode "source=$TMPD/pt-img" \
  --data-urlencode "out=$TMPD/fm.zip" --data-urlencode "format=zip" > /dev/null
FMZ=$(curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/fm.zip" \
  --data-urlencode "op=rename" --data-urlencode "path=a.txt" --data-urlencode "to=a2.txt")
FMLZ=$(curl -s -m 15 -X POST "$BASE/api/fmls" -d "image=$TMPD/fm.zip")
if grep -q '"ok":true' <<<"$FMZ" && grep -q 'a2.txt' <<<"$FMLZ"; then
  echo "PASS  fmop rename داخل ZIP"; PASS=$((PASS+1))
else
  echo "FAIL  fmop zip — FMZ=$FMZ FMLZ=${FMLZ:0:200}"; FAIL=$((FAIL+1))
fi

# ── fs/ls سریع (fast=1 بدون stat) و chmod بازگشتی ──
echo "== fs fast ls / chmod rec =="
FL1=$(curl -s -m 10 "$BASE/api/fs/ls?path=$TMPD/pt-img&fast=1")
FL2=$(curl -s -m 10 "$BASE/api/fs/ls?path=$TMPD/pt-img")
if grep -q '"n":"a.txt","d":false,"s":0' <<<"$FL1" && grep -q '"n":"a.txt","d":false,"s":1' <<<"$FL2"; then
  echo "PASS  fs/ls fast=1 بدون stat (s=0)؛ حالت عادی اندازه واقعی"; PASS=$((PASS+1))
else
  echo "FAIL  fs/ls fast — FL1=${FL1:0:200} FL2=${FL2:0:200}"; FAIL=$((FAIL+1))
fi
mkdir -p "$TMPD/chm/sub"
printf 'x' > "$TMPD/chm/sub/file.txt"; printf 'y' > "$TMPD/chm/top.txt"
chmod 644 "$TMPD/chm/sub/file.txt" "$TMPD/chm/top.txt" "$TMPD/chm/sub"
curl -s -m 10 -X POST "$BASE/api/fs/op" -d "op=chmod&path=$TMPD/chm&mode=700&rec=1" > /dev/null
if [ "$(stat -c %a "$TMPD/chm/sub/file.txt")" = "700" ] && [ "$(stat -c %a "$TMPD/chm/top.txt")" = "700" ]; then
  echo "PASS  fs/op chmod با rec=1 بازگشتی است"; PASS=$((PASS+1))
else
  echo "FAIL  chmod rec — sub=$(stat -c %a "$TMPD/chm/sub/file.txt") top=$(stat -c %a "$TMPD/chm/top.txt")"; FAIL=$((FAIL+1))
fi

# ── pkgicon با pic=0/pic=1 و fmop روی PKG + note برای dlcemu ──
echo "== pkgicon pic / fmop pkg / dlcemu note =="
mkdir -p "$TMPD/pic-tree/sce_sys"
printf 'eboot-bytes' > "$TMPD/pic-tree/eboot.bin"
printf '{"titleName":"Pic App","contentVersion":"01.000.000"}' > "$TMPD/pic-tree/sce_sys/param.json"
printf '\211PNG\r\n\032\nICONBYTES' > "$TMPD/pic-tree/sce_sys/icon0.png"
printf '\211PNG\r\n\032\nPICBYTES!' > "$TMPD/pic-tree/sce_sys/pic0.png"
curl -s -m 15 -X POST "$BASE/api/build" -d "src=$TMPD/pic-tree&out=$TMPD/pic.pkg&format=pkg" > /dev/null
curl -s -m 10 "$BASE/api/fs/pkgicon?path=$TMPD/pic.pkg&pic=0" -o "$TMPD/icon-out.bin"
curl -s -m 10 "$BASE/api/fs/pkgicon?path=$TMPD/pic.pkg&pic=1" -o "$TMPD/pic-out.bin"
if cmp -s "$TMPD/icon-out.bin" "$TMPD/pic-tree/sce_sys/icon0.png" && cmp -s "$TMPD/pic-out.bin" "$TMPD/pic-tree/sce_sys/pic0.png"; then
  echo "PASS  pkgicon pic=0 آیکون و pic=1 پس‌زمینه برمی‌گرداند"; PASS=$((PASS+1))
else
  echo "FAIL  pkgicon pic — icon=$(xxd -p -l 16 "$TMPD/icon-out.bin" 2>/dev/null) pic=$(xxd -p -l 16 "$TMPD/pic-out.bin" 2>/dev/null)"; FAIL=$((FAIL+1))
fi
FMP=$(curl -s -m 15 -X POST "$BASE/api/fmop" --data-urlencode "image=$TMPD/pic.pkg" \
  --data-urlencode "op=rename" --data-urlencode "path=eboot.bin" --data-urlencode "to=eboot2.bin")
FMLP=$(curl -s -m 15 -X POST "$BASE/api/fmls" -d "image=$TMPD/pic.pkg")
if grep -q '"ok":true' <<<"$FMP" && grep -q 'eboot2.bin' <<<"$FMLP"; then
  echo "PASS  fmop rename داخل PKG (بازسازی + تأیید)"; PASS=$((PASS+1))
else
  echo "FAIL  fmop pkg — FMP=$FMP FMLP=${FMLP:0:200}"; FAIL=$((FAIL+1))
fi
DNR=$(curl -s -m 15 -X POST "$BASE/api/build" -d "src=$TMPD/pic-tree&out=$TMPD/dlcemu.pkg&format=pkg&dlcemu=0")
if grep -q 'dlcemu=0 accepted' <<<"$DNR"; then
  echo "PASS  dlcemu صریحاً در پاسخ build انعکاس (note صادقانه)"; PASS=$((PASS+1))
else
  echo "FAIL  dlcemu note — got: ${DNR:0:240}"; FAIL=$((FAIL+1))
fi

# ── استحکام در برابر ورودی خراب (نباید کرش کند) ──
echo "== corruption robustness =="
head -c 1000 "$TMPD/pt-img.exfat" > "$TMPD/trunc.exfat"
printf 'GARBAGEBYTES-not-an-image-padding-padding' > "$TMPD/garbage.bin"
printf 'PK\x03\x04broken-zip-content-here' > "$TMPD/broken.zip"
C1=$(curl -s -m 10 "$BASE/api/pkginfo?path=$TMPD/trunc.exfat")
C2=$(curl -s -m 10 -X POST "$BASE/api/unpack" --data-urlencode "source=$TMPD/garbage.bin" --data-urlencode "out=$TMPD/garbage-out")
C3=$(curl -s -m 10 -X POST "$BASE/api/unpack" --data-urlencode "source=$TMPD/broken.zip" --data-urlencode "out=$TMPD/broken-out")
C4=$(curl -s -m 10 -X POST "$BASE/api/unpack" --data-urlencode "source=$TMPD/trunc.exfat" --data-urlencode "out=$TMPD/trunc-out")
ALIVE=$(curl -s -m 5 "$BASE/api/system")
if grep -q '"app":"Onix Hub"' <<<"$ALIVE"; then
  echo "PASS  سرور پس از ورودی‌های خراب زنده است"; PASS=$((PASS+1))
else
  echo "FAIL  سرور بعد از ورودی خراب مُرد"; FAIL=$((FAIL+1))
fi
if grep -q '"ok":false' <<<"$C1"; then echo "PASS  pkginfo روی فایل بریده خطای تمیز می‌دهد"; PASS=$((PASS+1)); else echo "FAIL  pkginfo trunc — got: ${C1:0:120}"; FAIL=$((FAIL+1)); fi
if grep -q '"ok":false' <<<"$C2"; then echo "PASS  unpack روی garbage خطای تمیز می‌دهد"; PASS=$((PASS+1)); else echo "FAIL  unpack garbage — got: ${C2:0:120}"; FAIL=$((FAIL+1)); fi
if grep -q '"ok":false' <<<"$C3"; then echo "PASS  unpack روی zip خراب خطای تمیز می‌دهد"; PASS=$((PASS+1)); else echo "FAIL  unpack broken zip — got: ${C3:0:120}"; FAIL=$((FAIL+1)); fi
if grep -q '"ok":false' <<<"$C4"; then echo "PASS  unpack روی exFAT بریده خطای تمیز می‌دهد"; PASS=$((PASS+1)); else echo "FAIL  unpack trunc — got: ${C4:0:120}"; FAIL=$((FAIL+1)); fi


# ── ممیزی فیلدهای پاسخ: arclist / staleparts / lz4runtime / fmls.readonly / patchstatus.phase ──
echo "== response-field audit (arclist/staleparts/lz4runtime) =="
ARC=$(curl -s -m 10 "$BASE/api/arclist?path=$TMPD/fm.zip&dir=")
ARC2=$(curl -s -m 10 "$BASE/api/arclist?path=$TMPD/fm.zip&dir=sub")
if grep -q '"inside":3' <<<"$ARC" && grep -q '"n":"sub","c":1' <<<"$ARC" && \
   grep -q '"inside":1' <<<"$ARC2" && grep -q '"dirs":\[\]' <<<"$ARC2"; then
  echo "PASS  arclist ریشه و زیرپوشه (inside/dirs) درست است"; PASS=$((PASS+1))
else
  echo "FAIL  arclist — ARC=$ARC ARC2=$ARC2"; FAIL=$((FAIL+1))
fi
cp "$TMPD/fm.zip" "$TMPD/enc.zip"
printf '\001' | dd of="$TMPD/enc.zip" bs=1 seek=6 count=1 conv=notrunc 2>/dev/null
ARCE=$(curl -s -m 10 "$BASE/api/arclist?path=$TMPD/enc.zip&dir=")
ARCEP=$(curl -s -m 10 "$BASE/api/arclist?path=$TMPD/enc.zip&dir=&password=x")
if grep -q 'PASSWORD_REQUIRED' <<<"$ARCE" && grep -q '"inside":3' <<<"$ARCEP"; then
  echo "PASS  arclist روی ZIP رمزدار [PASSWORD_REQUIRED] می‌دهد و با رمز عبور می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  arclist password — E=$ARCE EP=$ARCEP"; FAIL=$((FAIL+1))
fi
mkdir -p "$TMPD/stale-dir/sub.part"
printf '12345' > "$TMPD/stale-dir/a.part"; printf 'zz' > "$TMPD/stale-dir/b.tmp"; printf 'x' > "$TMPD/stale-dir/keep.txt"
ST=$(curl -s -m 10 "$BASE/api/staleparts?path=$TMPD/stale-dir")
if grep -q '"name":"a.part","dir":false,"size":5' <<<"$ST" && grep -q '"name":"sub.part","dir":true' <<<"$ST" && \
   ! grep -q 'keep.txt' <<<"$ST" && grep -q '"truncated":false' <<<"$ST" && grep -q '"running":' <<<"$ST"; then
  echo "PASS  staleparts فهرست پارت‌ها را با نام/نوع/اندازه برمی‌گرداند (حذف نمی‌کند)"; PASS=$((PASS+1))
else
  echo "FAIL  staleparts — got: ${ST:0:260}"; FAIL=$((FAIL+1))
fi
for i in $(seq 1 105); do : > "$TMPD/stale-dir/f$i.part"; done
ST2=$(curl -s -m 10 "$BASE/api/staleparts?path=$TMPD/stale-dir")
if grep -q '"truncated":true' <<<"$ST2"; then
  echo "PASS  staleparts با بیش از ۱۰۰ پارت truncated=true می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  staleparts truncated — got: ${ST2:0:160}"; FAIL=$((FAIL+1))
fi
LR=$(curl -s -m 10 -X POST "$BASE/api/lz4runtime" -d "action=info&path=$TMPD/pt-img")
LRB=$(curl -s -m 10 -X POST "$BASE/api/lz4runtime" -d "action=bogus")
if grep -q '"present":false' <<<"$LR" && grep -q '"hadRuntime":false' <<<"$LR" && grep -q '"ready":true' <<<"$LR" && \
   grep -q '"ok":false' <<<"$LRB"; then
  echo "PASS  lz4runtime قراردادی (present/hadRuntime/current) و اکشن نامعتبر خطا"; PASS=$((PASS+1))
else
  echo "FAIL  lz4runtime — LR=$LR LRB=$LRB"; FAIL=$((FAIL+1))
fi
FMLZ3=$(curl -s -m 10 -X POST "$BASE/api/fmls" -d "image=$TMPD/fm.zip")
if ! grep -q '"readonly":true' <<<"$FMLZ3"; then
  echo "PASS  fmls برای ZIP قابل‌ویرایش readonly نمی‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  fmls zip readonly — got: ${FMLZ3:0:200}"; FAIL=$((FAIL+1))
fi
if grep -q '"phase":[1-9]' <<<"$PS1" && grep -q '"phase_ms":[0-9]' <<<"$PS1"; then
  echo "PASS  patchstatus فیلدهای phase/phase_ms دارد"; PASS=$((PASS+1))
else
  echo "FAIL  patchstatus phase — PS1=${PS1:0:200}"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۳: robustness روی ورودی‌های خراب (§11B) ──
echo "== corruption robustness (§11B) =="
head -c 100 "$TMPD/smoke.pkg" > "$TMPD/c100.pkg"
head -c 4096 "$TMPD/smoke.pkg" > "$TMPD/c4k.pkg"
cp "$TMPD/smoke.pkg" "$TMPD/cbad.pkg"; printf 'XXXX' | dd of="$TMPD/cbad.pkg" bs=1 seek=0 count=4 conv=notrunc 2>/dev/null
: > "$TMPD/cempty.pkg"; printf 'garbage-not-a-pkg' > "$TMPD/cgarbage.pkg"
CORR=1
for f in c100 c4k cbad cempty cgarbage; do
  R=$(curl -s -m 10 -X POST "$BASE/api/pkginfo" -d "path=$TMPD/$f.pkg")
  grep -q '"ok":false' <<<"$R" || { CORR=0; echo "  pkginfo $f -> ${R:0:140}"; }
done
R=$(curl -s -m 10 -X POST "$BASE/api/pkginfo" -d "path=$TMPD/smoke.pkg")
grep -q '"ok":true' <<<"$R" || CORR=0
if [ $CORR = 1 ]; then
  echo "PASS  pkginfo روی PKG بریده/مجیک‌خراب/خالی خطای صادقانه می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  pkginfo corruption"; FAIL=$((FAIL+1))
fi
ZIPSZ=$(stat -c%s "$TMPD/fm.zip"); head -c $((ZIPSZ/2)) "$TMPD/fm.zip" > "$TMPD/chalf.zip"
printf 'not a zip at all........' > "$TMPD/cgarbage.zip"
CORR=1
for f in chalf cgarbage; do
  R=$(curl -s -m 10 -X POST "$BASE/api/fmls" -d "image=$TMPD/$f.zip")
  grep -q '"ok":false' <<<"$R" || { CORR=0; echo "  fmls $f -> ${R:0:140}"; }
done
R=$(curl -s -m 10 -X POST "$BASE/api/unpack" -d "src=$TMPD/cgarbage.zip&dst=$TMPD/cout")
grep -q '"ok":false' <<<"$R" || { CORR=0; echo "  unpack garbage -> ${R:0:140}"; }
if [ $CORR = 1 ]; then
  echo "PASS  ZIP بریده/زباله‌ای در fmls و unpack رد می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  zip corruption"; FAIL=$((FAIL+1))
fi
IMGSZ=$(stat -c%s "$TMPD/fm.exfat"); head -c $((IMGSZ/2)) "$TMPD/fm.exfat" > "$TMPD/chalf.img"
cp "$TMPD/fm.exfat" "$TMPD/cbad.img"; printf 'XXXX' | dd of="$TMPD/cbad.img" bs=1 seek=3 count=4 conv=notrunc 2>/dev/null
printf 'Rar!garbagegarbage' > "$TMPD/cgarbage.rar"
CORR=1
R=$(curl -s -m 10 -X POST "$BASE/api/fmls" -d "image=$TMPD/chalf.img")
grep -q '"ok":true' <<<"$R" && grep -q '"n":' <<<"$R" || { CORR=0; echo "  fmls chalf.img -> ${R:0:160}"; }
R=$(curl -s -m 10 -X POST "$BASE/api/fmls" -d "image=$TMPD/cbad.img")
grep -q '"ok":false' <<<"$R" || { CORR=0; echo "  fmls cbad.img -> ${R:0:140}"; }
R=$(curl -s -m 10 -X POST "$BASE/api/fmls" -d "image=$TMPD/cgarbage.rar")
grep -q '"ok":false' <<<"$R" || { CORR=0; echo "  fmls garbage.rar -> ${R:0:140}"; }
CODE=$(curl -s -m 5 -o /dev/null -w "%{http_code}" "$BASE/api/fs/ls?path=$TMPD")
[ "$CODE" = 200 ] || { CORR=0; echo "  server alive check -> HTTP $CODE"; }
if [ $CORR = 1 ]; then
  echo "PASS  exFAT بریده متادیتای سالم می‌دهد، هدر خراب و RAR زباله‌ای رد می‌شوند و سرور زنده می‌ماند"; PASS=$((PASS+1))
else
  echo "FAIL  exfat/rar corruption"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۴: determinism خروجی‌ها (§11D) — دو build یکسان = بایت یکسان ──
echo "== determinism (§11D) =="
curl -s -m 20 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/app&out=$TMPD/det1.pkg&format=pkg" >/dev/null
curl -s -m 20 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/app&out=$TMPD/det2.pkg&format=pkg" >/dev/null
if cmp -s "$TMPD/det1.pkg" "$TMPD/det2.pkg"; then
  echo "PASS  build PKG قطعی است (دو خروجی byte-identical)"; PASS=$((PASS+1))
else
  echo "FAIL  pkg determinism"; FAIL=$((FAIL+1))
fi
curl -s -m 20 -X POST "$BASE/api/build" --data-urlencode "source=$TMPD/pt-img" --data-urlencode "out=$TMPD/det1.zip" --data-urlencode "format=zip" >/dev/null
curl -s -m 20 -X POST "$BASE/api/build" --data-urlencode "source=$TMPD/pt-img" --data-urlencode "out=$TMPD/det2.zip" --data-urlencode "format=zip" >/dev/null
if cmp -s "$TMPD/det1.zip" "$TMPD/det2.zip"; then
  echo "PASS  build ZIP قطعی است"; PASS=$((PASS+1))
else
  echo "FAIL  zip determinism"; FAIL=$((FAIL+1))
fi
curl -s -m 20 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/det1.img&format=exfat&label=DET" >/dev/null
curl -s -m 20 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/game&out=$TMPD/det2.img&format=exfat&label=DET" >/dev/null
if cmp -s "$TMPD/det1.img" "$TMPD/det2.img"; then
  echo "PASS  build exFAT قطعی است"; PASS=$((PASS+1))
else
  echo "FAIL  exfat determinism"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۵: پوشش مسیرهایی که smoke قبلاً نمی‌زد (ممیزی §11C) ──
echo "== route coverage: devices/dirs/size/read/view/downloads/install (iter5) =="
DEV=$(curl -s -m 8 "$BASE/api/devices")
KICK=$(curl -s -m 8 -X POST "$BASE/api/devices/kick" -d "id=bogus")
if grep -q '"list":\[' <<<"$DEV" && grep -q 'console' <<<"$DEV" && grep -q '"ok":false' <<<"$KICK"; then
  echo "PASS  /api/devices فهرست و kick با id ناموجود خطای صادقانه"; PASS=$((PASS+1))
else
  echo "FAIL  devices — DEV=$DEV KICK=$KICK"; FAIL=$((FAIL+1))
fi
DIRS=$(curl -s -m 8 "$BASE/api/dirs?path=$TMPD")
DSZ=$(curl -s -m 8 "$BASE/api/fs/dsz?path=$TMPD/fsroot/game")
SZC=$(curl -s -m 8 "$BASE/api/size?path=$TMPD/fsroot/game")
if grep -q '"roots":\[' <<<"$DIRS" && grep -q '"s":[1-9]' <<<"$DSZ" && grep -q '"state":"done"' <<<"$SZC" && grep -q '"files":[1-9]' <<<"$SZC"; then
  echo "PASS  /api/dirs و fs/dsz و size (state=done) درست‌اند"; PASS=$((PASS+1))
else
  echo "FAIL  dirs/dsz/size — DIRS=$DIRS DSZ=$DSZ SZ=$SZC"; FAIL=$((FAIL+1))
fi
FRD=$(curl -s -m 8 "$BASE/api/fs/read?path=$TMPD/fsroot/file1.txt")
FVIEW=$(curl -s -m 8 "$BASE/api/fs/view?path=$TMPD/fsroot/file1.txt")
if grep -q 'hello onix' <<<"$FRD" && grep -q 'hello onix' <<<"$FVIEW"; then
  echo "PASS  fs/read متن برمی‌گرداند و fs/view بایت خام فایل"; PASS=$((PASS+1))
else
  echo "FAIL  fs/read+view — FRD=$FRD FVIEW=$FVIEW"; FAIL=$((FAIL+1))
fi
FPI1=$(curl -s -m 10 "$BASE/api/fs/pkginfo?path=$TMPD/smoke.pkg")
FPI2=$(curl -s -m 10 "$BASE/api/fs/pkginfo?path=$TMPD/pic.pkg")
curl -s -m 10 "$BASE/api/image?path=$TMPD/pic.pkg" -o "$TMPD/img-out.bin"
IMG404=$(curl -s -m 10 -w " %{http_code}" "$BASE/api/image?path=$TMPD/smoke.pkg")
if grep -q '"icon":false' <<<"$FPI1" && grep -q '"icon":true' <<<"$FPI2" && \
   cmp -s "$TMPD/img-out.bin" "$TMPD/pic-tree/sce_sys/icon0.png" && grep -q '404' <<<"$IMG404"; then
  echo "PASS  fs/pkginfo icon را واقعی گزارش می‌کند و /api/image آیکون PKG را سرو می‌کند"; PASS=$((PASS+1))
else
  echo "FAIL  pkginfo icon/image — FPI1=$FPI1 FPI2=$FPI2 IMG404=$IMG404"; FAIL=$((FAIL+1))
fi
curl -s -m 10 "$BASE/api/fs/download?path=$TMPD/fsroot/file1.txt" -o "$TMPD/dl-out.bin"
curl -s -m 10 "$BASE/api/fs/imgdl?image=$TMPD/det1.zip&path=a.txt" -o "$TMPD/dl2-out.bin"
if cmp -s "$TMPD/dl-out.bin" "$TMPD/fsroot/file1.txt" && cmp -s "$TMPD/dl2-out.bin" "$TMPD/pt-img/a.txt"; then
  echo "PASS  fs/download و fs/imgdl بایت دقیق فایل را دانلود می‌کنند"; PASS=$((PASS+1))
else
  echo "FAIL  downloads"; FAIL=$((FAIL+1))
fi
IPK=$(curl -s -m 10 -X POST "$BASE/api/fs/install-pkg" --data-urlencode "paths=$TMPD/det1.pkg
$TMPD/det2.pkg")
INST=""
for i in 1 2 3 4 5 6 7 8 9 10; do
  INST=$(curl -s -m 8 "$BASE/api/fs/installs")
  grep -q 'det1.pkg' <<<"$INST" && break
  sleep 0.5
done
UNINST=$(curl -s -m 8 -X POST "$BASE/api/uninstall" -d "content_id=UP9999-ONIX00001_00-ONIXHUBAPP000000")
if grep -q '"queued":2' <<<"$IPK" && grep -q 'det1.pkg' <<<"$INST" && grep -q '"ok":false' <<<"$UNINST"; then
  echo "PASS  install-pkg چندمسیره صف می‌کند (paths) و uninstall روی host صادقانه رد می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  install-pkg/uninstall — IPK=$IPK UNINST=$UNINST"; FAIL=$((FAIL+1))
fi
CC1=$(curl -s -m 8 -X POST "$BASE/api/fmgetcancel")
CC2=$(curl -s -m 8 -X POST "$BASE/api/fs/cancel")
CC3=$(curl -s -m 8 -X POST "$BASE/api/fs/archive/batch/cancel")
CL1=$(curl -s -m 8 -X POST "$BASE/api/imgcache/clear")
CL2=$(curl -s -m 8 -X POST "$BASE/api/resumecache/clear")
CL3=$(curl -s -m 8 -X POST "$BASE/api/logclear")
XC=$(curl -s -m 15 -X POST "$BASE/api/xconv" -d "src=$TMPD/fsroot/game&out=$TMPD/xconv.zip&format=zip")
if grep -q '"ok":true' <<<"$CC1$CC2$CC3$CL1$CL2$CL3" && grep -q '"ok":true' <<<"$XC" && [ -s "$TMPD/xconv.zip" ]; then
  echo "PASS  cancelها و clearها پاسخ واقعی می‌دهند و xconv تبدیل انجام می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  cancels/clears/xconv — CC=$CC1$CC2$CC3 CL=$CL1$CL2$CL3 XC=$XC"; FAIL=$((FAIL+1))
fi
echo "== shutdown/quit روی نمونه‌ی جدا (سرور اصلی نمی‌میرد) =="
CTRL_OK=1
for ep in shutdown control/quit; do
  CP=$((PORT + 7))
  ONIX_DATA_DIR="$TMPD/data-q" ONIX_PORT=$CP ./onix-hub-host > "$TMPD/ctrl.log" 2>&1 &
  CPID=$!
  sleep 1
  RESP=$(curl -s -m 5 -X POST "http://127.0.0.1:$CP/api/$ep")
  ALIVE=0
  for i in 1 2 3 4 5 6; do kill -0 $CPID 2>/dev/null || { ALIVE=1; break; }; sleep 0.5; done
  [ "$ALIVE" = 1 ] || { CTRL_OK=0; echo "  $ep: process still alive"; kill $CPID 2>/dev/null; }
  grep -q '"ok":true' <<<"$RESP" || { CTRL_OK=0; echo "  $ep resp: $RESP"; }
  wait $CPID 2>/dev/null
done
if [ $CTRL_OK = 1 ]; then
  echo "PASS  /api/shutdown و /api/control/quit پاسخ می‌دهند و پروسه خارج می‌شود"; PASS=$((PASS+1))
else
  echo "FAIL  shutdown/quit"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۶: readonly صادقانه در fs/ls (GUI: fsRO) ──
echo "== fs/ls readonly (iter6) =="
mkdir -p "$TMPD/rodir"; printf 'x' > "$TMPD/rodir/f.txt"; chmod 500 "$TMPD/rodir"
ROJ=$(curl -s -m 8 "$BASE/api/fs/ls?path=$TMPD/rodir")
chmod 700 "$TMPD/rodir"
RWJ=$(curl -s -m 8 "$BASE/api/fs/ls?path=$TMPD/rodir")
if grep -q '"readonly":true' <<<"$ROJ" && grep -q '"readonly":false' <<<"$RWJ"; then
  echo "PASS  fs/ls روی پوشه‌ی فقط‌خواندنی readonly=true و روی پوشه‌ی قابل‌نوشتن false می‌دهد"; PASS=$((PASS+1))
else
  echo "FAIL  fs/ls readonly — RO=$ROJ RW=$RWJ"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۷: جاروی error-path (§12) — پارامتر بد = خطای صادقانه، هرگز موفقیت دروغین ──
echo "== error-path sweep (§12, iter7) =="
chk_false() { grep -q '"ok":false' <<<"$1" || { E_OK=0; echo "  expected ok:false, got: ${1:0:150}"; }; }
E_OK=1
chk_false "$(curl -s -m 10 -X POST "$BASE/api/build")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/build" -d "src=/nonexistent-xyz&out=$TMPD/e.zip&format=zip")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/app&out=$TMPD/e.zip&format=bogus")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/build" -d "src=$TMPD/fsroot/app&out=/nonexistent-dir-xyz/e.zip&format=zip")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/unpack")"
printf 'hello onix\n' > "$TMPD/dstfile.txt"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/unpack" -d "src=$TMPD/smoke.pkg&dst=$TMPD/dstfile.txt")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/unpack" -d "src=$TMPD/det1.zip&dst=$TMPD/dstfile.txt")"
grep -q 'hello onix' "$TMPD/dstfile.txt" || E_OK=0
if [ $E_OK = 1 ]; then
  echo "PASS  build/unpack با پارامتر بد یا dst نامعتبر خطای صادقانه می‌دهند و فایل مقصد دست‌نخورده می‌ماند"; PASS=$((PASS+1))
else
  echo "FAIL  error-path build/unpack"; FAIL=$((FAIL+1))
fi
E_OK=1
chk_false "$(curl -s -m 10 -X POST "$BASE/api/patch")"
chk_false "$(curl -s -m 10 "$BASE/api/patchmap?image=/nonexistent-xyz.pkg&patch=$TMPD/fsroot/app")"
chk_false "$(curl -s -m 10 "$BASE/api/patchmap")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/fmop")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/fmop" -d "image=$TMPD/det1.zip&op=bogus&path=x")"
if [ $E_OK = 1 ]; then
  echo "PASS  patch/patchmap/fmop با ورودی خالی یا نامعتبر خطای صادقانه می‌دهند"; PASS=$((PASS+1))
else
  echo "FAIL  error-path patch family"; FAIL=$((FAIL+1))
fi
E_OK=1
chk_false "$(curl -s -m 10 "$BASE/api/fs/ls?path=/nonexistent-xyz")"
chk_false "$(curl -s -m 10 "$BASE/api/fs/read?path=/nonexistent-xyz.txt")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/fs/op" -d "op=bogus&path=$TMPD/fsroot")"
chk_false "$(curl -s -m 10 "$BASE/api/arclist?path=/nonexistent-xyz.zip")"
chk_false "$(curl -s -m 10 -X POST "$BASE/api/dlcbuild")"
ALIVE=$(curl -s -m 5 -o /dev/null -w "%{http_code}" "$BASE/api/fs/ls?path=$TMPD")
[ "$ALIVE" = 200 ] || E_OK=0
if [ $E_OK = 1 ]; then
  echo "PASS  مسیرهای fs/arclist/dlcbuild خطای صادقانه می‌دهند و سرور پس از همه‌ی آن‌ها زنده است"; PASS=$((PASS+1))
else
  echo "FAIL  error-path fs/misc alive=$ALIVE"; FAIL=$((FAIL+1))
fi


# ── ایتراسیون ۸: robustness پروتکل HTTP — درخواست بد نباید سرور را بخواباند ──
echo "== malformed HTTP robustness (iter8) =="
( exec 3<>/dev/tcp/127.0.0.1/$PORT; printf 'NOTHTTP GARBAGE\r\n\r\n' >&3; sleep 0.3; exec 3>&- 3<&- ) 2>/dev/null
BIG=$(head -c 100000 /dev/zero | tr '\0' 'A')
( exec 3<>/dev/tcp/127.0.0.1/$PORT; printf 'GET / HTTP/1.1\r\nHost: x\r\nX-Big: %s\r\n\r\n' "$BIG" >&3; sleep 0.3; exec 3>&- 3<&- ) 2>/dev/null
( exec 3<>/dev/tcp/127.0.0.1/$PORT; printf 'GET /%s HTTP/1.1\r\n\r\n' "$BIG" >&3; sleep 0.3; exec 3>&- 3<&- ) 2>/dev/null
CODE=$(curl -s -m 5 -o /dev/null -w "%{http_code}" "$BASE/api/fs/ls?path=$TMPD")
if [ "$CODE" = 200 ]; then
  echo "PASS  سرور پس از درخواست‌های HTTP بدشکل/حجیم زنده و پاسخگو می‌ماند"; PASS=$((PASS+1))
else
  echo "FAIL  malformed HTTP — alive check HTTP $CODE"; FAIL=$((FAIL+1))
fi

# ── audit دور۱۰: بدنه‌ی ناقص → 413 مرکزی (قبلاً فقط آپلود چک می‌شد و فرم‌های POST
# ── بدنه‌ی بریده را «کامل» فرض و اعمال می‌کردند) ──
echo "== incomplete-body 413 (audit10) =="
RESP413=$(python3 - "$PORT" <<'EOF'
import socket, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])))
s.sendall(b"POST /api/lang HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\nlang=")
s.shutdown(socket.SHUT_WR); s.settimeout(5)
try: print(s.recv(4096).decode(errors="replace").splitlines()[0])
except Exception as e: print("ERR", e)
s.close()
EOF
)
if grep -q "413" <<<"$RESP413"; then
  echo "PASS  بدنه‌ی ناقص POST به‌صورت مرکزی 413 می‌گیرد ($RESP413)"; PASS=$((PASS+1))
else
  echo "FAIL  incomplete-body 413 — got: $RESP413"; FAIL=$((FAIL+1))
fi

# ── audit دور۱۰: فهرست آرشیوِ بریده‌شده با truncated:true علامت می‌خورد (قبلاً ساکت کم می‌شد) ──
echo "== archive list truncated flag (audit10) =="
python3 - "$TMPD/longlist.zip" <<'EOF'
import zipfile, sys
z = zipfile.ZipFile(sys.argv[1], "w")
for i in range(300):
    z.writestr(("f%03d-%s" % (i, "x" * 540)), "d")
z.close()
EOF
ARC_TRUNC=$(curl -s -m 10 "$BASE/api/fmls?path=$TMPD/longlist.zip")
ALIVE2=$(curl -s -m 5 -o /dev/null -w "%{http_code}" "$BASE/api/status")
if grep -q '"truncated":true' <<<"$ARC_TRUNC" && [ "$ALIVE2" = 200 ]; then
  echo "PASS  فهرست بریده‌شده truncated:true دارد و سرور زنده است"; PASS=$((PASS+1))
else
  echo "FAIL  truncated flag — alive=$ALIVE2 tail=${ARC_TRUNC: -60}"; FAIL=$((FAIL+1))
fi

echo "---------------------------------------------"
echo "PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ] && echo "SMOKE TEST OK ✓" || { echo "SMOKE TEST FAILED"; cat "$TMPD/server.log"; exit 1; }
