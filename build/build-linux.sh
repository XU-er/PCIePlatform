#!/bin/sh
# Linux 驱动构建入口。不影响 build/*.bat。
#
#   ./build/build-linux.sh
#   KDIR=~/rk3588/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- ./build/build-linux.sh
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
KDIR="${KDIR:-/lib/modules/$(uname -r)/build}"
ARCH="${ARCH:-}"
CROSS_COMPILE="${CROSS_COMPILE:-}"

if [ ! -d "$KDIR" ]; then
    echo "KDIR 不存在: $KDIR" >&2
    echo "交叉编译请显式指定，例如：" >&2
    echo "  KDIR=~/rk3588/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- $0" >&2
    exit 1
fi

exec make -C "$HERE/linux" KDIR="$KDIR" ARCH="$ARCH" CROSS_COMPILE="$CROSS_COMPILE" "$@"