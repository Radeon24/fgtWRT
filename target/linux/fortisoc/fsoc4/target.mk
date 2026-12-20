# SPDX-License-Identifier: GPL-2.0-only

ARCH:=aarch64
BOARDNAME:=FortiSOC4
CPU_TYPE:=cortex-a53
KERNELNAME:=Image
# The kernel takes its initramfs from the rootfs.gz of the container
# (option "separate ramdisk", see image/Makefile)
FEATURES+=separate_ramdisk
FEATURES+=usb
# PCIe root complex (pcie-fsoc4, a module loaded at boot): the radio of
# the FortiWiFi 40F-3G4G
FEATURES+=pci

define Target/Description
	Build images for the FortiSOC4 (eight ARM Cortex-A53 cores, four usable
	on the 40F family, GIC-400, CCI-500), with an eMMC holding the firmware
	slots.
endef
