# SPDX-License-Identifier: GPL-2.0-only
#
# These images run from RAM only: nothing is installed, except on the
# boards below, whose installer (the fgt_* functions of fortigate.sh,
# package fortigate-dualslot) writes a firmware slot of the boot disk
# through the write windows of the kernel: an internal USB stick, or
# the eMMC.
#
# 60D, 90D, 60E, 40F, 80F and 100F: persistence (FGT_PERSIST). The slot
# (60D: partition 1, sectors 1-524288 of the stick; 90D: partition 2,
# sectors 524289-1048576 of the stick; 60E: partition 2, sectors
# 786440-1310727 of the eMMC; 40F, 80F and 100F: partition 2 of the
# eMMC, from FGT40F_SLOT_LBA / FGT80F_SLOT_LBA / FGT100F_SLOT_LBA below,
# 524288 sectors) holds the container (the ext file
# system the boot loader reads, smaller than the slot) followed by
# rootfs_data, the upper layer of the overlay. The place of
# rootfs_data is read from the device tree (node
# fortinet,disk-rootfs-data), never set here: the expected witness
# below only repeats what the kernel reports from the same device
# tree, and rootfs_data must be its persistent window. The slot is
# made the default one (FGT_SLOT_MAKE_DEFAULT: boot flags 0x1be/0x1ce,
# allowed by the witness); [B] in the boot menu brings the stock
# firmware back. sysupgrade keeps the configuration (its backup
# archive at the head of rootfs_data), sysupgrade -n erases it.
#
# FGT_IMAGE_MEMBER is FORTIGATE_MODEL of the device in the image recipe
# (image/fsoc2.mk, fsoc3.mk, fsoc4.mk): an image of another model is
# refused.

# Sets the disk, the target slot and the image name of the board named
# by board_name, for the fgt_* functions of fortigate.sh. Fails on any
# other board.
fgt_board() {
	case "$(board_name)" in
	fortinet,fg60d)
		FGT_BOARD="FortiGate 60D"
		FGT_DISK_KIND=usb
		# The stick: never chosen by its sdX name, which depends on
		# the other disks plugged in
		FGT_USB_PATH="/f0200000.usb/"
		FGT_USB_PORT="/2-1/2-1.2/"
		FGT_DISK_VENDOR=FORTINET
		FGT_DISK_MODEL=S01_V140320_004
		FGT_DISK_SECTORS=7913472
		FGT_SLOT_PART=1
		FGT_SLOT_LBA=1
		FGT_SLOT_SIZE=524288
		FGT_SLOT_IMAGE=0
		FGT_IMAGE_NAME=FGT60D-OpenWrt
		FGT_IMAGE_MEMBER=FGT60D
		# OpenWrt becomes the default slot, rootfs_data persistent
		# (its place comes from the device tree)
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1"
		FGT_WW_EXPECTED="0+1 1+524288 persistent 32768+491520 sector0 0x10+32 0x128+4 0x1be+1 0x1ce+1"
		;;
	fortinet,fg90d)
		FGT_BOARD="FortiGate 90D"
		FGT_DISK_KIND=usb
		FGT_USB_PATH="/f0100000.usb/"
		FGT_USB_PORT="/1-1/1-1:1.0/"
		FGT_DISK_VENDOR=FORTINET
		FGT_DISK_MODEL=61_V030910_008
		FGT_DISK_SECTORS=15654912
		FGT_SLOT_PART=2
		FGT_SLOT_LBA=524289
		FGT_SLOT_SIZE=524288
		FGT_SLOT_IMAGE=1
		FGT_IMAGE_NAME=FGT90D-OpenWrt
		FGT_IMAGE_MEMBER=FGT90D
		# As on the 60D: OpenWrt becomes the default slot,
		# rootfs_data persistent (its place comes from the device
		# tree)
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1"
		FGT_WW_EXPECTED="0+1 524289+524288 persistent 557056+491520 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1"
		;;
	fortinet,fg60e)
		FGT_BOARD="FortiGate 60E"
		FGT_DISK_KIND=mmc
		FGT_MMC_DISK="${FGT_DEV:-/dev}/mmcblk0"
		FGT_MMC_SLOT="${FGT_DEV:-/dev}/mmcblk0p2"
		FGT_SLOT_PART=2
		FGT_SLOT_LBA=786440
		FGT_SLOT_SIZE=524288
		FGT_DISK_SECTORS=7471104
		FGT_SLOT_IMAGE=1
		FGT_IMAGE_NAME=FGT60E-OpenWrt
		FGT_IMAGE_MEMBER=FGT60E
		# As on the 60D and the 90D: OpenWrt becomes the default
		# slot, rootfs_data persistent (its place comes from the
		# device tree)
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1 0x170:1"
		FGT_WW_EXPECTED="0+1 786440+524288 persistent 819208+491520 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1"
		;;
	fortinet,fg40f|fortinet,fwf40f-3g4g|fortinet,fwf40f|fortinet,fgt40f-3g4g)
		# Start of partition 2 of the eMMC, the slot of image 1, read
		# under an image without it (786440, as on the 60E): the same
		# value as FG40F_P2_START in the device tree
		# (fortinet-fg40f.dts), whose rootfs_data node and windows only
		# exist with it. Empty: no installer on this board (refusal 74,
		# as on a board running from RAM only).
		FGT40F_SLOT_LBA=786440
		[ -n "$FGT40F_SLOT_LBA" ] || {
			echo "FortiGate 40F: start of partition 2 not surveyed yet, no installer."
			return 1
		}
		FGT_BOARD="FortiGate 40F"
		FGT_IMAGE_NAME=FGT40F-OpenWrt
		FGT_IMAGE_MEMBER=FGT40F
		# FortiWiFi 40F, FortiGate 40F-3G4G and FortiWiFi 40F-3G4G:
		# the board of the 40F, each its own name; partition 2 and the
		# size of the eMMC (FGT_DISK_SECTORS) are the ones of the 40F,
		# to be read on each board before any installation
		case "$(board_name)" in
		fortinet,fwf40f-3g4g)
			FGT_BOARD="FortiWiFi 40F-3G4G"
			FGT_IMAGE_NAME=FW40FI-OpenWrt
			FGT_IMAGE_MEMBER=FW40FI
			;;
		fortinet,fwf40f)
			FGT_BOARD="FortiWiFi 40F"
			FGT_IMAGE_NAME=FWF40F-OpenWrt
			FGT_IMAGE_MEMBER=FWF40F
			;;
		fortinet,fgt40f-3g4g)
			FGT_BOARD="FortiGate 40F-3G4G"
			FGT_IMAGE_NAME=FG40FI-OpenWrt
			FGT_IMAGE_MEMBER=FG40FI
			;;
		esac
		FGT_DISK_KIND=mmc
		FGT_MMC_DISK="${FGT_DEV:-/dev}/mmcblk0"
		FGT_MMC_SLOT="${FGT_DEV:-/dev}/mmcblk0p2"
		FGT_SLOT_PART=2
		FGT_SLOT_LBA=$FGT40F_SLOT_LBA
		FGT_SLOT_SIZE=524288
		FGT_DISK_SECTORS=7471104
		FGT_SLOT_IMAGE=1
		# As on the 60E: OpenWrt becomes the default slot,
		# rootfs_data persistent (its place comes from the device
		# tree). The header bytes kept unchanged are the ones of the
		# 60E, until phase 0 surveys sector 0 of this board.
		# Two admitted geometries of the slot (FG40F_CONTAINER_SECTORS
		# in the device tree), one witness each: a container of 32760
		# sectors, rootfs_data from sector 32768 of the slot, or of
		# 65528 sectors, rootfs_data from sector 65536
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1 0x170:1"
		FGT_WW_EXPECTED="0+1 $FGT40F_SLOT_LBA+524288 persistent $((FGT40F_SLOT_LBA + 32768))+491520 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1|0+1 $FGT40F_SLOT_LBA+524288 persistent $((FGT40F_SLOT_LBA + 65536))+458752 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1"
		;;
	fortinet,fg80f)
		# As on the 40F (same FortiSOC4, same eMMC layout): partition
		# 2 starts at sector 786440 (read under an earlier image),
		# the same value as FG80F_P2_START in the device
		# tree (fortinet-fg80f.dts), whose windows and rootfs_data
		# node only exist with it; a STRICT image has neither and the
		# witness below refuses it. The eMMC is larger (10 182 656
		# KiB). The header bytes kept unchanged are the ones of the
		# 60E and the 40F
		FGT80F_SLOT_LBA=786440
		FGT_BOARD="FortiGate 80F"
		FGT_DISK_KIND=mmc
		FGT_MMC_DISK="${FGT_DEV:-/dev}/mmcblk0"
		FGT_MMC_SLOT="${FGT_DEV:-/dev}/mmcblk0p2"
		FGT_SLOT_PART=2
		FGT_SLOT_LBA=$FGT80F_SLOT_LBA
		FGT_SLOT_SIZE=524288
		FGT_DISK_SECTORS=20365312
		FGT_SLOT_IMAGE=1
		FGT_IMAGE_NAME=FGT80F-OpenWrt
		FGT_IMAGE_MEMBER=FGT80F
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1 0x170:1"
		# Two admitted geometries of the slot (FG80F_CONTAINER_SECTORS
		# in the device tree), as on the 40F: a container of 32760
		# sectors, rootfs_data from sector 32768 of the slot, or of
		# 65528 sectors, rootfs_data from sector 65536
		FGT_WW_EXPECTED="0+1 $FGT80F_SLOT_LBA+524288 persistent $((FGT80F_SLOT_LBA + 32768))+491520 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1|0+1 $FGT80F_SLOT_LBA+524288 persistent $((FGT80F_SLOT_LBA + 65536))+458752 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1"
		;;
	fortinet,fg100f)
		# As on the 40F and the 80F (same FortiSOC4, same eMMC
		# layout): partition 2 starts at sector 786440 (read under an
		# earlier image), the same value as FG100F_P2_START in the
		# device tree (fortinet-fg100f.dts), whose windows and
		# rootfs_data node only exist with it; a STRICT image has
		# neither and the witness below refuses it. The eMMC holds
		# 3 817 472 KiB. The header bytes kept unchanged are the ones
		# of the 60E, the 40F and the 80F
		FGT100F_SLOT_LBA=786440
		FGT_BOARD="FortiGate 100F"
		FGT_DISK_KIND=mmc
		FGT_MMC_DISK="${FGT_DEV:-/dev}/mmcblk0"
		FGT_MMC_SLOT="${FGT_DEV:-/dev}/mmcblk0p2"
		FGT_SLOT_PART=2
		FGT_SLOT_LBA=$FGT100F_SLOT_LBA
		FGT_SLOT_SIZE=524288
		FGT_DISK_SECTORS=7634944
		FGT_SLOT_IMAGE=1
		FGT_IMAGE_NAME=FG100F-OpenWrt
		FGT_IMAGE_MEMBER=FG100F
		FGT_SLOT_MAKE_DEFAULT=1
		FGT_PERSIST=1
		FGT_HEADER_FORBIDDEN="0xdc:1 0x170:1"
		# One geometry of the slot (FG100F_CONTAINER_SECTORS in the
		# device tree): a container of 65528 sectors, rootfs_data
		# from sector 65536 of the slot
		FGT_WW_EXPECTED="0+1 $FGT100F_SLOT_LBA+524288 persistent $((FGT100F_SLOT_LBA + 65536))+458752 sector0 0x30+32 0x12c+4 0x1be+1 0x1ce+1"
		;;
	*)
		return 1
		;;
	esac
}

platform_check_image() {
	fgt_board || {
		echo "This target runs from RAM only and installs nothing."
		# Not forceable by sysupgrade -F
		return 74
	}
	command -v fgt_check_image > /dev/null || {
		echo "$FGT_BOARD: fortigate-dualslot is missing, no installer."
		# Not forceable by sysupgrade -F
		return 74
	}
	fgt_check_image "$1"
}

platform_do_upgrade() {
	fgt_board || return 1
	fgt_do_upgrade "$1"
}

# Binaries copied into the upgrade ramdisk, on top of the default ones
# (fortigate.sh needs them there; dd, hexdump, tail, wc, grep, cut and
# printf, also used for rootfs_data and the device tree, are among the
# default ones of stage2)
case "$(board_name)" in
fortinet,fg60d|fortinet,fg90d)
	RAMFS_COPY_BIN="$RAMFS_COPY_BIN blockdev cmp head readlink sha256sum mktemp fgt-sector0"
	;;
fortinet,fg60e|fortinet,fg40f|fortinet,fg80f|fortinet,fg100f|fortinet,fwf40f-3g4g|fortinet,fwf40f|fortinet,fgt40f-3g4g)
	RAMFS_COPY_BIN="$RAMFS_COPY_BIN cmp head sha256sum mktemp fgt-sector0"
	;;
esac
