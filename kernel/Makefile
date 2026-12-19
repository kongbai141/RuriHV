# SPDX-License-Identifier: GPL-2.0-only
ifeq ($(KDIR),)
ifneq ($(KERNEL_SRC),)
KDIR := $(KERNEL_SRC)
else
KDIR := /lib/modules/$(shell uname -r)/build
endif
endif

MDIR := $(realpath $(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
ODIR ?= $(MDIR)
ARCH ?= arm64
LLVM ?= 1
KMI  := $(notdir $(patsubst %/,%,$(KDIR)))

ifeq ($(KMI),android17-6.18)
KBUILD_ARGS := M=$(MDIR) MO=$(ODIR)
else
KBUILD_ARGS := M=$(ODIR) src=$(MDIR)
endif

.PHONY: all modules clean

all: modules

modules:
	$(MAKE) -C $(KDIR) $(KBUILD_ARGS) ARCH=$(ARCH) LLVM=$(LLVM) CONFIG_RURIHV=m modules

clean:
	$(MAKE) -C $(KDIR) $(KBUILD_ARGS) clean
