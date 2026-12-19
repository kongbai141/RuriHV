# SPDX-License-Identifier: GPL-2.0-only
# Integrates pure C11 NS-EL2 framework core (`rurihv_el2_glue.c`) with Linux 6.18
# `arch/arm64/kvm/hyp/nvhe/Makefile.module` so all symbols and sections receive
# `.hyp.*` placement, `__kvm_nvhe_` prefixing, and `.hyp.reloc` entries.

RURIHV_HYP_DIR := $(realpath $(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

ifneq ($(wildcard $(RURIHV_HYP_DIR)/../.bundled/uapi/abi.h),)
ccflags-y += -DRURIHV_IN_TREE_BUNDLE -I$(RURIHV_HYP_DIR)/../.bundled -I$(RURIHV_HYP_DIR)/..
else
ccflags-y += -I$(realpath $(RURIHV_HYP_DIR)/../..) -I$(RURIHV_HYP_DIR)/..
endif
ccflags-y += -mgeneral-regs-only -mbranch-protection=standard -D__NO_FORTIFY

hyp-obj-y := rurihv_el2_glue.o

$(obj)/rurihv_el2_glue.nvhe.o: $(src)/../rurihv_el2_glue.c FORCE
	$(call if_changed_rule,cc_o_c)

include $(srctree)/arch/arm64/kvm/hyp/nvhe/Makefile.module
