# Linux 唯一入口。Windows 的 build/*.bat 不受影响。
#
# 用法：
#   make -C build/linux
#   make -C build/linux KDIR=/path/to/linux-headers ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
KDIR ?= /lib/modules/$(shell uname -r)/build
REPO := $(abspath $(CURDIR)/../..)
SRC  := $(REPO)/src

# 空值防护：命令行传 ARCH= 时，make 会把它经 MAKEFLAGS 传给内核子 make，
# 导致 kbuild 的 `ARCH ?= $(SUBARCH)` 失效，转去找 arch//Makefile。
# 这里把空值从导出集合里摘掉，避免手敲 `make ARCH=` 时踩到。
ifeq ($(strip $(ARCH)),)
unexport ARCH
endif
ifeq ($(strip $(CROSS_COMPILE)),)
unexport CROSS_COMPILE
endif

ifneq ($(strip $(ARCH)),)
KBUILD_ARGS += ARCH=$(ARCH)
endif
ifneq ($(strip $(CROSS_COMPILE)),)
KBUILD_ARGS += CROSS_COMPILE=$(CROSS_COMPILE)
endif

all:
	$(MAKE) -C $(KDIR) M=$(SRC) $(KBUILD_ARGS) V=0 modules

clean:
	$(MAKE) -C $(KDIR) M=$(SRC) $(KBUILD_ARGS) clean

.PHONY: all clean
