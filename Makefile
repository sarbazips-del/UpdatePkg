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
            src/engine/pkg.c src/engine/kraken.c src/engine/kraken_enc.c \
            src/engine/ampr.c
TP_SRCS  := third_party/miniz/miniz.c third_party/lz4/lz4.c \
            third_party/lz4/lz4hc.c third_party/zstd/zstd.c
SRCS := src/main.c src/cli.c src/util.c src/debuglog.c src/crypto.c src/notify.c src/settings.c \
        src/pair.c src/fm.c src/httpd.c src/api.c src/api_eng.c src/api_extra.c \
        src/job.c src/installq.c src/update.c \
        src/platform_ps5.c src/home_tile.c src/ui/native_ui.c src/embed_gui_blob.c \
        $(ENG_SRCS) $(TP_SRCS)

HOST_CC ?= cc
HOST_CFLAGS := -O2 -Wall -Wextra -std=gnu11 -DHOST_BUILD -Isrc -Ithird_party
PS5_CC  ?= $(PS5_SDK)/bin/prospero-clang
PS5_CFLAGS := -O2 -Wall -std=gnu11 -DPS5_PAYLOAD -Isrc -Ithird_party
PS5_LIBS  := -lSceVideoOut -lScePad -lSceUserService -lSceSystemService -lSceAppInstUtil \
             -lSceIpmi -lSceHttp2 -lSceSsl

# ---------- PS5 toolchain selection ----------
# The normal path is the SDK's prospero-clang wrapper. That wrapper is only
# usable when prospero-llvm-config can locate a real clang binary. Some
# environments ship the SDK wrappers without that external LLVM bindir (the
# wrapper then fails with "No such file or directory"). In that case, fall
# back to Zig: `zig cc` compiles the objects and `zig ld.lld` links them with
# the SDK linker script and the SDK's own crt1.o. Linking is done separately
# on purpose: `zig cc`'s FreeBSD driver always injects Zig's crt1.o (its own
# _start), which collides with the SDK crt1.o; -nostdlib/-nostartfiles do not
# suppress it. Manual lld invocation mirrors sdk/bin/prospero-lld exactly.
# Force either path with: make ps5 PS5_USE_ZIG=yes|no
ZIG      ?= zig
ZIG_BIN  ?= $(shell command -v $(ZIG) 2>/dev/null || python3 -c "import os,ziglang; print(os.path.join(os.path.dirname(ziglang.__file__), 'zig'))" 2>/dev/null)
PS5_LLVM_BINDIR := $(shell $(PS5_SDK)/bin/prospero-llvm-config --bindir 2>/dev/null)
PS5_PROSPERO_USABLE := $(if $(filter command line,$(origin PS5_CC)),yes,$(if $(and $(wildcard $(PS5_SDK)/bin/prospero-clang),$(wildcard $(PS5_LLVM_BINDIR)/clang)),yes,no))
PS5_USE_ZIG ?= $(if $(filter yes,$(PS5_PROSPERO_USABLE)),no,$(if $(ZIG_BIN),yes,no))

PS5_ZIG_TARGET  ?= x86_64-freebsd
PS5_ZIG_CFLAGS  := -target $(PS5_ZIG_TARGET) -fPIC -fno-stack-protector -fno-plt -femulated-tls \
                   -isystem $(PS5_SDK)/target/include
PS5_ZIG_OBJDIR  := build/ps5-zig
PS5_ZIG_OBJS    := $(patsubst %.c,$(PS5_ZIG_OBJDIR)/%.o,$(SRCS))
PS5_ZIG_LDFLAGS := -m elf_x86_64 -pie -T $(PS5_SDK)/ldscripts/elf_x86_64.x \
                   --eh-frame-hdr -z max-page-size=0x4000 -mllvm -emulated-tls
PS5_ZIG_LIBS    := -L$(PS5_SDK)/target/lib -L$(PS5_SDK)/target/user/homebrew/lib \
                   -lc -lSceLibcInternal -lSceNet -lkernel_web $(PS5_LIBS)

.PHONY: all ps5 host clean gui smoke sdk unit

# ---------- بازکردن SDK داخل پروژه (sdk/ps5-payload-sdk-v0.50.zip) ----------
sdk:
	@if [ ! -d sdk/ps5-payload-sdk ]; then \
	  cd sdk && unzip -q ps5-payload-sdk-v0.50.zip && echo "[+] SDK extracted to sdk/ps5-payload-sdk"; \
	else echo "[=] SDK already extracted"; fi

all: ps5

# Zig-fallback objects (only built when PS5_USE_ZIG=yes)
# The generated GUI blob is a single multi-megabyte array initializer;
# zig's clang frontend segfaults on it at -O2, so that one file is built -O0
# (it is pure data — optimization level does not matter).
$(PS5_ZIG_OBJDIR)/src/embed_gui_blob.o: src/embed_gui_blob.c
	@mkdir -p $(dir $@)
	$(ZIG_BIN) cc $(PS5_ZIG_CFLAGS) $(filter-out -O2,$(PS5_CFLAGS)) -O0 -c $< -o $@

$(PS5_ZIG_OBJS): $(PS5_ZIG_OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(ZIG_BIN) cc $(PS5_ZIG_CFLAGS) $(PS5_CFLAGS) -c $< -o $@

# ---------- ساخت PS5: خروجی onix-hub.elf ----------
ifeq ($(PS5_USE_ZIG),yes)
ps5: $(PS5_ZIG_OBJS)
endif

ps5: gui
ifeq ($(PS5_USE_ZIG),yes)
	@echo "[+] PS5: prospero-clang unavailable; using Zig fallback ($(ZIG_BIN))"
	$(ZIG_BIN) ld.lld $(PS5_ZIG_LDFLAGS) -o $(APP).elf \
	    $(PS5_SDK)/target/lib/crt1.o $(PS5_ZIG_OBJS) $(PS5_ZIG_LIBS) --hash-style=gnu
else
	$(PS5_CC) $(PS5_CFLAGS) $(SRCS) -o $(APP).elf $(PS5_LIBS)
endif
	@# تنظیم OS/ABI هدر ELF روی FreeBSD (9) — مثل onix-hub.elf اصلی
	@python3 -c "import struct;d=bytearray(open('$(APP).elf','rb').read());d[7]=9;open('$(APP).elf','wb').write(bytes(d))"
	@echo "[+] built $(APP).elf (OS/ABI: FreeBSD)"
	@$(PS5_SDK)/bin/prospero-objdump -f $(APP).elf 2>/dev/null | head -4 || true

# ---------- ساخت host برای تست ----------
host: gui
	$(HOST_CC) $(HOST_CFLAGS) $(SRCS) -o $(APP)-host -lpthread
	@echo "[+] built $(APP)-host"

# ---------- بازتولید بلاب رمز‌شده‌ی GUI ----------
# Always regenerate so the embedded page cannot lag behind webui/index.html.
gui:
	python3 tools/embed_gui.py webui/index.html src/embed_gui_blob.c

# ---------- تست دود روی host ----------
smoke: host
	bash tools/smoke_test.sh

# ---------- تست واحد موتورها (بدون HTTP) ----------
unit:
	$(HOST_CC) $(HOST_CFLAGS) tests/unit_engines.c $(ENG_SRCS) src/crypto.c src/util.c src/debuglog.c src/platform_ps5.c src/embed_gui_blob.c $(TP_SRCS) -o /tmp/onix_unit_engines -lpthread
	/tmp/onix_unit_engines

clean:
	rm -f $(APP).elf $(APP)-host
	rm -rf $(PS5_ZIG_OBJDIR)
