# Nur OS — maqsad arxitektura sozlamalari (boshqa skriptlar `source` qiladi).
#
#   NUR_ARCH=x86_64 (standart) — natijalar out/ ichida
#   NUR_ARCH=arm64             — natijalar out/arm64/ ichida
NUR_ARCH="${NUR_ARCH:-x86_64}"
case "$NUR_ARCH" in
  x86_64)
    NUR_OUT="$ROOT/out"
    CROSS="${CROSS:-}"
    KERNEL_IMAGE="$NUR_OUT/kernel/bzImage"
    ;;
  arm64|aarch64)
    NUR_ARCH=arm64
    NUR_OUT="$ROOT/out/arm64"
    CROSS="${CROSS:-aarch64-linux-gnu-}"
    KERNEL_IMAGE="$NUR_OUT/kernel/Image"
    ;;
  *)
    echo "!! noma'lum arxitektura: $NUR_ARCH (x86_64 yoki arm64)" >&2
    exit 1
    ;;
esac
export NUR_ARCH NUR_OUT CROSS
