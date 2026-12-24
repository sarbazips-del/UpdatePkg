# ============================================================
# ONIX HUB v18 — reconstructed build
#   make ps5   → onix-hub.elf با ps5-payload-sdk (پیش‌فرض CI)
#   make host  → باینری لینوکس برای تست دود (smoke test)
#
# متغیرها:
#   PS5_PAYLOAD_SDK  مسیر SDK (پیش‌فرض /opt/ps5-payload-sdk)
# ============================================================

APP      := onix-hub
PS5_SDK  ?= $(CURDIR)/sdk/ps5-payload-sdk

ENG_SRCS := src/engine/sha3.c src/engine/aes_xts.c src/engine/zip.c \
            src/engine/rar.c src/engine/exfat.c src/engine/pack.c \
            src/engine/pkg.c
TP_SRCS  := third_party/miniz/miniz.c third_party/lz4/lz4.c \
            third_party/lz4/lz4hc.c third_party/zstd/zstd.c
SRCS := src/main.c src/cli.c src/util.c src/crypto.c src/notify.c src/settings.c \
        src/pair.c src/fm.c src/httpd.c src/api.c src/api_eng.c src/api_extra.c \
        src/platform_ps5.c src/home_tile.c src/ui/native_ui.c src/embed_gui_blob.c \
        $(ENG_SRCS) $(TP_SRCS)

HOST_CC ?= cc
HOST_CFLAGS := -O2 -Wall -Wextra -std=gnu11 -DHOST_BUILD -Isrc -Ithird_party
PS5_CC  := $(PS5_SDK)/bin/prospero-clang
PS5_CFLAGS := -O2 -Wall -std=gnu11 -DPS5_PAYLOAD -Isrc -Ithird_party
PS5_LIBS  := -lSceVideoOut -lScePad -lSceUserService -lSceSystemService -lSceAppInstUtil \
             -lSceIpmi

.PHONY: all ps5 host clean gui smoke sdk

# ---------- بازکردن SDK داخل پروژه (sdk/ps5-payload-sdk-v0.50.zip) ----------
sdk:
	@if [ ! -d sdk/ps5-payload-sdk ]; then \
	  cd sdk && unzip -q ps5-payload-sdk-v0.50.zip && echo "[+] SDK extracted to sdk/ps5-payload-sdk"; \
	else echo "[=] SDK already extracted"; fi

all: ps5

# ---------- ساخت PS5: خروجی onix-hub.elf ----------
ps5: gui
	$(PS5_CC) $(PS5_CFLAGS) $(SRCS) -o $(APP).elf $(PS5_LIBS)
	@# تنظیم OS/ABI هدر ELF روی FreeBSD (9) — مثل onix-hub.elf اصلی
	@python3 -c "import struct;d=bytearray(open('$(APP).elf','rb').read());d[7]=9;open('$(APP).elf','wb').write(bytes(d))"
	@echo "[+] built $(APP).elf (OS/ABI: FreeBSD)"
	@$(PS5_SDK)/bin/prospero-objdump -f $(APP).elf 2>/dev/null | head -4 || true

# ---------- ساخت host برای تست ----------
host: gui
	$(HOST_CC) $(HOST_CFLAGS) $(SRCS) -o $(APP)-host -lpthread
	@echo "[+] built $(APP)-host"

# ---------- بازتولید بلاب رمز‌شده‌ی GUI (اگر لازم شد) ----------
gui: src/embed_gui_blob.c
src/embed_gui_blob.c: webui/index.html tools/embed_gui.py
	python3 tools/embed_gui.py webui/index.html src/embed_gui_blob.c

# ---------- تست دود روی host ----------
smoke: host
	bash tools/smoke_test.sh

clean:
	rm -f $(APP).elf $(APP)-host
