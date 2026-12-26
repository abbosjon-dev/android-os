# Nur OS — asosiy build fayli.
#
#   make                  — hammasini yig'ish (kernel + mbedTLS + rootfs), x86_64
#   make ARCH=arm64       — xuddi shu, ARM64 uchun (natijalar out/arm64/ ichida)
#   make run              — QEMU oynasida ishga tushirish (ARCH=arm64 ham ishlaydi)
#   make screenshot       — ekransiz ishga tushirib, rasm olish
#   make snapshots        — UI'ni kompyuterda (QEMU'siz) render qilib, out/snapshots/ ga yozish
#   make sdk              — ilova yozish uchun SDK (sarlavhalar + libnur.a)
#   make repo             — namuna ilovalar paketlari va do'kon indeksi (out/repo/<arch>/)
#   make serve-repo       — omborni QEMU uchun http://10.0.2.2:8765 da ochish
#   make reset-data       — foydalanuvchi ma'lumotlari diskini tozalash

ARCH    ?= x86_64
CC_HOST ?= gcc
CFLAGS  ?= -O2 -g0
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Ithird_party/stb
MBEDTLS_VER := 3.6.5
MBEDTLS_H   := work/mbedtls-$(MBEDTLS_VER)

ifeq ($(ARCH),x86_64)
  OUT       := out
  CROSS     ?=
  KIMG      := $(OUT)/kernel/bzImage
  MBEDTLS_T := $(MBEDTLS_H)
else ifeq ($(ARCH),arm64)
  OUT       := out/arm64
  CROSS     ?= aarch64-linux-gnu-
  KIMG      := $(OUT)/kernel/Image
  MBEDTLS_T := work/arm64/mbedtls-$(MBEDTLS_VER)
else
  $(error ARCH=$(ARCH) qo'llab-quvvatlanmaydi (x86_64 yoki arm64))
endif

TCC    := $(CROSS)gcc
TAR    := $(CROSS)ar
TSTRIP := $(CROSS)strip
MBED_LIBS = $(1)/library/libmbedtls.a $(1)/library/libmbedx509.a $(1)/library/libmbedcrypto.a
MBEDTLS_TA := $(call MBED_LIBS,$(MBEDTLS_T))
MBEDTLS_HA := $(call MBED_LIBS,$(MBEDTLS_H))
TCFLAGS := $(CFLAGS) -I$(MBEDTLS_T)/include
# QuickJS — brauzerdagi JavaScript dvigateli (manba yuklab olinadi, xeshi tekshiriladi)
QJS_VER   := 2025-04-26
QJS_DIR   := work/quickjs-$(QJS_VER)
QJS_FILES := quickjs libregexp libunicode cutils dtoa
QJS_CFLAGS = -O2 -g0 -w -fwrapv -D_GNU_SOURCE -DCONFIG_VERSION=\"$(QJS_VER)\"
QJS_TA    := $(OUT)/obj/quickjs/libquickjs.a
QJS_HA    := out/host/quickjs/libquickjs.a
TCFLAGS   += -I$(QJS_DIR)
# Brotli dekoderi — HTTP "Content-Encoding: br" va WOFF2 (manba yuklab olinadi, libnur.a ichiga kiradi)
BR_VER    := 1.1.0
BR_DIR    := work/brotli-$(BR_VER)
BR_FILES  := common/constants common/context common/dictionary common/platform common/shared_dictionary common/transform \
             dec/bit_reader dec/decode dec/huffman dec/state
BR_SRC    := $(addprefix $(BR_DIR)/c/,$(addsuffix .c,$(BR_FILES)))
BR_CFLAGS  = -O2 -g0 -w -I$(BR_DIR)/c/include
BR_OBJ    := $(addprefix $(OUT)/obj/brotli/,$(subst /,--,$(addsuffix .o,$(BR_FILES))))
TCFLAGS   += -I$(BR_DIR)/c/include
LIBS    := -lm -lpthread

# Kutubxona (SDK): grafika, matn, kiritish, tarmoq, IPC ish sikli, sandbox, paket formati
CORE_SRC := $(filter-out system/ui/main.c system/ui/apphost.c,$(wildcard system/ui/*.c)) system/pkg/pkgfmt.c
APPS_SRC := $(sort $(wildcard system/ui/apps/*.c) system/ui/apps/webaudio_js.c)
SHELL_SRC := $(wildcard system/ui/shell/*.c)
HDRS     := $(wildcard system/ui/*.h system/ui/shell/*.h system/pkg/*.h)
# mbedTLS sozlamasi (masalan, THREADING_C) strukturalar hajmini o'zgartiradi — hammasi qayta yig'iladi
HDRS     += $(MBEDTLS_T)/include/mbedtls/mbedtls_config.h
obj       = $(patsubst %.c,$(OUT)/obj/%.o,$(1))
LIBNUR   := $(OUT)/sdk/lib/libnur.a

.SECONDARY:
.PHONY: all kernel mbedtls rootfs run run-serial screenshot snapshots host sdk repo serve-repo clean distclean reset-data

all: kernel rootfs

# Brauzerning Web Audio JS qismi C satriga aylantiriladi (natija repoda saqlanadi)
system/ui/apps/webaudio_js.c: system/ui/apps/webaudio.js tools/js2c.py
	python3 tools/js2c.py $< $@ webaudio_js

# --- Kernel (Android Common Kernel) ---
kernel: $(KIMG)
$(KIMG): config/kernel/common.fragment config/kernel/qemu-$(ARCH).fragment scripts/build-kernel.sh
	NUR_ARCH=$(ARCH) scripts/build-kernel.sh

# --- mbedTLS (HTTPS va paket imzolari) ---
mbedtls: $(MBEDTLS_TA)
$(MBEDTLS_TA) &: scripts/build-mbedtls.sh
	NUR_ARCH=$(ARCH) MBEDTLS_VER=$(MBEDTLS_VER) scripts/build-mbedtls.sh
ifneq ($(MBEDTLS_T),$(MBEDTLS_H))
$(MBEDTLS_HA) &: scripts/build-mbedtls.sh
	NUR_ARCH=x86_64 MBEDTLS_VER=$(MBEDTLS_VER) scripts/build-mbedtls.sh
endif

# --- QuickJS ---
$(QJS_DIR)/quickjs.h: scripts/fetch-quickjs.sh
	QJS_VER=$(QJS_VER) scripts/fetch-quickjs.sh
	@touch $@
define qjs_lib
	@mkdir -p $(dir $@)
	for f in $(QJS_FILES); do $(1) $(QJS_CFLAGS) -c -o $(dir $@)$$f.o $(QJS_DIR)/$$f.c || exit 1; done
	rm -f $@
	$(2) rcs $@ $(addprefix $(dir $@),$(addsuffix .o,$(QJS_FILES)))
endef
$(QJS_TA): $(QJS_DIR)/quickjs.h
	$(call qjs_lib,$(TCC),$(TAR))
ifneq ($(QJS_TA),$(QJS_HA))
$(QJS_HA): $(QJS_DIR)/quickjs.h
	$(call qjs_lib,$(CC_HOST),ar)
endif

# --- Brotli ---
$(BR_DIR)/c/dec/decode.c: scripts/fetch-brotli.sh
	BROTLI_VER=$(BR_VER) scripts/fetch-brotli.sh
	@touch $@
$(OUT)/obj/brotli/%.o: $(BR_DIR)/c/dec/decode.c
	@mkdir -p $(dir $@)
	$(TCC) $(BR_CFLAGS) -c -o $@ $(BR_DIR)/c/$(subst --,/,$*).c

# --- Obyekt fayllar va libnur.a ---
$(OUT)/obj/%.o: %.c $(HDRS) | $(MBEDTLS_TA) $(QJS_DIR)/quickjs.h $(BR_DIR)/c/dec/decode.c
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -c -o $@ $<

$(LIBNUR): $(call obj,$(CORE_SRC)) $(BR_OBJ)
	@mkdir -p $(dir $@)
	rm -f $@
	$(TAR) rcs $@ $^

# --- Tizim dasturlari (statik, qurilma uchun) ---
define static_bin
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -static -o $@ $^ $(MBEDTLS_TA) $(LIBS)
	$(TSTRIP) $@
endef

$(OUT)/target/init: system/init/init.c
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -static -o $@ $<
	$(TSTRIP) $@

$(OUT)/target/netd: system/netd/netd.c system/netd/netlib.c system/netd/netlib.h
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -static -o $@ $(filter %.c,$^)
	$(TSTRIP) $@

$(OUT)/target/wifid: system/netd/wifid.c system/netd/nl80211.c system/netd/wpa.c system/netd/sae.c system/netd/netlib.c system/netd/*.h $(MBEDTLS_TA)
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -static -o $@ $(filter %.c,$^) $(MBEDTLS_TA)
	$(TSTRIP) $@

$(OUT)/target/shell: $(call obj,system/ui/main.c $(SHELL_SRC) $(APPS_SRC)) $(LIBNUR) $(QJS_TA)
	$(static_bin)

$(OUT)/target/apphost: $(call obj,system/ui/apphost.c $(APPS_SRC)) $(LIBNUR) $(QJS_TA)
	$(static_bin)

$(OUT)/target/pkg: $(call obj,system/pkg/pkg.c) $(LIBNUR)
	$(static_bin)

TARGETS := $(addprefix $(OUT)/target/,init shell apphost netd wifid pkg)

# Imzolash kaliti, ishonchli mualliflar ro'yxati va sinov ombori sertifikati uchun
KEY      := out/keys/developer.pem
REPO_KEY := out/keys/repo-index.pem
NURPKG   := out/host/nurpkg
REPO_CA  := out/keys/repo-ca.crt
REPO_CRT := out/keys/repo.crt

# --- initramfs ---
rootfs: $(OUT)/initramfs.cpio.gz
$(OUT)/initramfs.cpio.gz: $(TARGETS) scripts/mkrootfs.sh $(wildcard assets/fonts/* assets/media/*) $(KEY) $(REPO_KEY) $(NURPKG) $(REPO_CA)
	NUR_ARCH=$(ARCH) NURPKG=$(NURPKG) DEV_KEY=$(KEY) REPO_KEY=$(REPO_KEY) REPO_CA=$(REPO_CA) scripts/mkrootfs.sh

# --- SDK: boshqa ilovalar shu bilan yoziladi (sdk/README.md) ---
SDK_HDRS := $(addprefix system/ui/,ui.h gfx.h font.h input.h net.h prefs.h notify.h keyboard.h sandbox.h runtime.h sysinfo.h textedit.h image.h res.h audio.h)
sdk: $(LIBNUR) $(MBEDTLS_TA)
	@mkdir -p $(OUT)/sdk/include/nur $(OUT)/sdk/lib
	cp $(SDK_HDRS) $(OUT)/sdk/include/nur/
	cp $(MBEDTLS_TA) $(OUT)/sdk/lib/
	@echo ">> SDK: $(OUT)/sdk  (include/nur, lib/libnur.a)"

# --- Namuna ilovalar va ombor (do'kon) ---
EXAMPLES := $(notdir $(wildcard sdk/examples/*))
REPO     := out/repo/$(ARCH)

$(OUT)/apps/%: sdk/examples/%/app.c $(LIBNUR) $(HDRS)
	@mkdir -p $(dir $@)
	$(TCC) $(TCFLAGS) -Isystem/ui -static -o $@ $(filter %.c,$^) $(LIBNUR) $(MBEDTLS_TA) $(LIBS)
	$(TSTRIP) $@

$(NURPKG): tools/nurpkg.c system/pkg/pkgfmt.c system/pkg/pkgfmt.h | $(MBEDTLS_HA)
	@mkdir -p $(dir $@)
	$(CC_HOST) $(CFLAGS) -I$(MBEDTLS_H)/include -o $@ tools/nurpkg.c system/pkg/pkgfmt.c $(MBEDTLS_HA)

$(KEY) $(REPO_KEY): | $(NURPKG)
	@mkdir -p $(dir $@)
	$(NURPKG) keygen $@

# Resurslar (ixtiyoriy): sdk/examples/<nom>/res/ — paket ichiga (res.h)
.SECONDEXPANSION:
$(REPO)/%.nurpkg: $(OUT)/apps/% sdk/examples/%/manifest $(KEY) $(NURPKG) $$(shell find sdk/examples/$$*/res -type f 2>/dev/null)
	@mkdir -p $(dir $@)
	$(NURPKG) build sdk/examples/$*/manifest $< $(KEY) $@ $(ARCH) $(wildcard sdk/examples/$*/res)

repo: $(addprefix $(REPO)/,$(addsuffix .nurpkg,$(EXAMPLES))) $(REPO_KEY)
	$(NURPKG) index $(REPO) $(REPO_KEY)

# Sinov ombori uchun o'z CA'miz (faqat ishlab chiqish tasvirlari unga ishonadi) va repo.nur.test sertifikati
$(REPO_CA):
	@mkdir -p $(dir $@)
	openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 3650 \
	  -subj "/CN=Nur OS sinov ombori CA" -keyout out/keys/repo-ca.key -out $@ \
	  -addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign,cRLSign 2>/dev/null

$(REPO_CRT): $(REPO_CA)
	openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=repo.nur.test" \
	  -keyout out/keys/repo.key -out out/keys/repo.csr 2>/dev/null
	printf 'subjectAltName=DNS:repo.nur.test,DNS:localhost\nextendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n' > out/keys/repo.ext
	openssl x509 -req -in out/keys/repo.csr -CA $(REPO_CA) -CAkey out/keys/repo-ca.key -CAcreateserial \
	  -days 825 -sha256 -extfile out/keys/repo.ext -out $@ 2>/dev/null

serve-repo: repo $(REPO_CRT)
	@echo ">> Ombor: https://repo.nur.test:8765 (QEMU ichida 10.0.2.2, kompyuterda localhost)"
	python3 tools/serve_repo.py --dir out/repo --port 8765 --cert $(REPO_CRT) --key out/keys/repo.key

# --- Ishga tushirish ---
run: all
	NUR_ARCH=$(ARCH) scripts/run-qemu.sh

run-serial: all
	NUR_ARCH=$(ARCH) scripts/run-qemu.sh --headless

screenshot: all
	NUR_ARCH=$(ARCH) python3 tools/qemu_shot.py --out $(OUT)/screenshot.png

# --- Kompyuterda UI tekshiruvi (ekransiz, ASan bilan) ---
host: out/host/shell
out/host/shell: system/ui/main.c $(SHELL_SRC) $(CORE_SRC) $(APPS_SRC) $(HDRS) $(QJS_HA) | $(MBEDTLS_HA) $(BR_DIR)/c/dec/decode.c
	@mkdir -p $(dir $@)
	$(CC_HOST) $(CFLAGS) -I$(MBEDTLS_H)/include -I$(QJS_DIR) -I$(BR_DIR)/c/include -fsanitize=address,undefined -o $@ system/ui/main.c $(SHELL_SRC) $(CORE_SRC) $(APPS_SRC) $(BR_SRC) $(QJS_HA) $(MBEDTLS_HA) $(LIBS)

snapshots: out/host/shell
	tools/snapshots.sh

# /data diskini o'chirib, toza holatdan boshlash
reset-data:
	rm -f $(OUT)/data.img

clean:
	rm -rf $(OUT)/target $(OUT)/obj $(OUT)/sdk $(OUT)/apps out/host $(OUT)/rootfs $(OUT)/initramfs.cpio.gz out/snapshots out/repo

distclean:
	rm -rf out work
