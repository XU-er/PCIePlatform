#!/bin/sh
# Linux 构建入口。不影响 Windows 的 build/*.bat。
#
#   ./build/build-linux.sh
#   KDIR=~/rk3588/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- ./build/build-linux.sh
#
# 注意：ARCH / CROSS_COMPILE 为空时必须"完全不存在"，不能以空字符串传给 make。
# kbuild 用 `ARCH ?= $(SUBARCH)` 兜底；一旦收到"已定义但为空"的 ARCH，
# 它就会去找 arch//Makefile 并报"没有那个文件或目录"。
# 另外，make 的命令行变量会经 MAKEFLAGS 传给子 make，所以传空值一样会踩。
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
KDIR="${KDIR:-/lib/modules/$(uname -r)/build}"

if [ -z "${ARCH:-}" ]; then
    unset ARCH
fi
if [ -z "${CROSS_COMPILE:-}" ]; then
    unset CROSS_COMPILE
fi

if [ ! -d "$KDIR" ]; then
    echo "KDIR 不存在: $KDIR" >&2
    echo "交叉编译请显式指定，例如：" >&2
    echo "  KDIR=~/rk3588/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- $0" >&2
    exit 1
fi

ARGS=""
if [ -n "${ARCH:-}" ]; then
    ARGS="$ARGS ARCH=$ARCH"
fi
if [ -n "${CROSS_COMPILE:-}" ]; then
    ARGS="$ARGS CROSS_COMPILE=$CROSS_COMPILE"
fi

exec make -C "$HERE/linux" KDIR="$KDIR" $ARGS "$@"
