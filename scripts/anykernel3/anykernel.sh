### AnyKernel3 Ramdisk Mod Script
## osm0sis @ xda-developers
## Standard GKI 2.0 template for RuriHV NS-EL2 Hypervisor Framework

properties() { '
kernel.string=RuriHV ARMv9 NS-EL2 GKI Kernel
do.devicecheck=0
do.modules=0
do.systemless=0
do.cleanup=1
do.cleanuponabort=0
device.name1=
supported.versions=15-17
supported.patchlevels=
supported.vendorpatchlevels=
'; }

BLOCK=boot;
IS_SLOT_DEVICE=auto;
RAMDISK_COMPRESSION=auto;
PATCH_VBMETA_FLAG=auto;
NO_BLOCK_DISPLAY=1;

. tools/ak3-core.sh;

split_boot;
flash_boot;
