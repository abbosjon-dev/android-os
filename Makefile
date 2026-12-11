# Nur OS — asosiy build fayli.
#
#   make            — hammasini yig'ish (kernel + rootfs)
#   make run        — QEMU oynasida ishga tushirish
#   make screenshot — ekransiz ishga tushirib, out/screenshot.png olish
#   make snapshots  — UI'ni kompyuterda (QEMU'siz) render qilib, out/snapshots/ ga yozish
#   make reset-data — foydalanuvchi ma'lumotlari diskini (out/data.img) tozalash

CC      ?= gcc
CFLAGS  ?= -O2 -g0
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Ithird_party/stb
OUT     := out

# mbedTLS (HTTPS uchun) — scripts/build-mbedtls.sh yuklab oladi va yig'adi
MBEDTLS_VER := 3.6.5
MBEDTLS     := work/mbedtls-$(MBEDTLS_VER)
MBEDTLS_A   := $(MBEDTLS)/library/libmbedtls.a $(MBEDTLS)/library/libmbedx509.a $(MBEDTLS)/library/libmbedcrypto.a
CFLAGS      += -I$(MBEDTLS)/include

# Umumiy UI kutubxonasi (shell ham, ilova jarayonlari ham ishlatadi)
UI_LIB  := $(filter-out system/ui/main.c system/ui/apphost.c,$(wildcard system/ui/*.c)) $(wildcard system/ui/apps/*.c)
UI_HDR  := $(wildcard system/ui/*.h)
LIBS    := $(MBEDTLS_A) -lm -lpthread

.PHONY: all kernel rootfs run run-serial screenshot snapshots host clean distclean reset-data

all: kernel rootfs

# --- Kernel (Android Common Kernel) ---
kernel: $(OUT)/kernel/bzImage
$(OUT)/kernel/bzImage: config/kernel/qemu-x86_64.fragment scripts/build-kernel.sh
	scripts/build-kernel.sh

# --- mbedTLS ---
$(MBEDTLS_A) &:
	MBEDTLS_VER=$(MBEDTLS_VER) scripts/build-mbedtls.sh

# --- Tizim dasturlari (statik, qurilma uchun) ---
$(OUT)/target/init: system/init/init.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -static -o $@ $<
	strip $@

$(OUT)/target/shell: system/ui/main.c $(UI_LIB) $(UI_HDR) $(MBEDTLS_A)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -static -o $@ system/ui/main.c $(UI_LIB) $(LIBS)
	strip $@

$(OUT)/target/apphost: system/ui/apphost.c $(UI_LIB) $(UI_HDR) $(MBEDTLS_A)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -static -o $@ system/ui/apphost.c $(UI_LIB) $(LIBS)
	strip $@

$(OUT)/target/netd: system/netd/netd.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -static -o $@ $<
	strip $@

# --- initramfs ---
rootfs: $(OUT)/initramfs.cpio.gz
$(OUT)/initramfs.cpio.gz: $(OUT)/target/init $(OUT)/target/shell $(OUT)/target/apphost $(OUT)/target/netd scripts/mkrootfs.sh $(wildcard assets/fonts/*)
	scripts/mkrootfs.sh

# --- Ishga tushirish ---
run: all
	scripts/run-qemu.sh

run-serial: all
	scripts/run-qemu.sh --headless

screenshot: all
	python3 tools/qemu_shot.py --out $(OUT)/screenshot.png

# --- Kompyuterda UI tekshiruvi (ekransiz) ---
host: $(OUT)/host/shell
$(OUT)/host/shell: system/ui/main.c $(UI_LIB) $(UI_HDR) $(MBEDTLS_A)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ system/ui/main.c $(UI_LIB) $(LIBS)

snapshots: $(OUT)/host/shell
	tools/snapshots.sh

# /data diskini o'chirib, toza holatdan boshlash
reset-data:
	rm -f $(OUT)/data.img

clean:
	rm -rf $(OUT)/target $(OUT)/host $(OUT)/rootfs $(OUT)/initramfs.cpio.gz $(OUT)/snapshots

distclean:
	rm -rf $(OUT) work
