# Linux 侧唯一入口。Windows 的 build/*.bat 不受影响。
#
# 用法：
#   make -C build/linux
#   make -C build/linux KDIR=/path/to/linux-headers ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
KDIR ?= /lib/modules/$(shell uname -r)/build
REPO := $(abspath $(CURDIR)/../..)
SRC  := $(REPO)/src

ifneq ($(ARCH),)
KBUILD_ARGS += ARCH=$(ARCH)
endif
ifneq ($(CROSS_COMPILE),)
KBUILD_ARGS += CROSS_COMPILE=$(CROSS_COMPILE)
endif

all:
	$(MAKE) -C $(KDIR) M=$(SRC) $(KBUILD_ARGS) V=0 modules

clean:
	$(MAKE) -C $(KDIR) M=$(SRC) $(KBUILD_ARGS) clean

.PHONY: all clean