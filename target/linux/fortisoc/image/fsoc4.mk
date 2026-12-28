# SPDX-License-Identifier: GPL-2.0-only

# Packages common to every FortiSOC4 device (one platform, one set of
# functions); each device adds the packages of its own hardware only.
# - The network driver; firewall4/nftables kept (routing, NAT, IPv6,
#   flow offload: enabled at the first boot by
#   /etc/uci-defaults/41_fsoc4-flow-offload). ppp dropped.
# - The installer of the slot (persistence) and what it needs:
#   e2fsprogs (mkfs.ext4 of rootfs_data), blockdev.
# - The watchdog, loaded at boot and armed by procd; the xHCI glue,
#   the temperature sensor and the random number generator, loaded at
#   boot; USB storage and vfat for USB keys (default code page 437 and
#   iocharset iso8859-1 of kmod-fs-vfat, utf8 for the utf8 mount option).
# - Link aggregation (bonding).
# - VPN: IPsec (ESP for IPv4 and IPv6, xfrm interfaces with their netifd
#   protocol, VRF), the AEAD modes of ESP (seqiv for rfc4106 AES-GCM,
#   CCM, CMAC), HMAC-SHA-256 for ESP (kmod-ipsec brings MD5 and SHA-1
#   only), WireGuard, and the strongSwan IKE daemon configured through
#   swanctl (vici) only: the plugins of strongswan-minimal are listed one
#   by one, without the stroke plugin and the ipsec.conf starter
#   (strongswan-ipsec), which strongswan-minimal would bring and nothing
#   uses. The updown plugin brings iptables-nft and its ipsec match.
#   Anti-replay window of 2048 packets by default
#   (/etc/strongswan.d/fsoc4-replay-window.conf, fsoc4 base-files).
# - The web interface (luci, with its package manager) over HTTPS
#   (luci-ssl) and its pages for WireGuard and xfrm interfaces.
# - fgtwrt-base and its LuCI pages: board capabilities and the driver
#   parameters set in /etc/config/fgtwrt (defaults of the image when
#   nothing is set); devlink, the tool through which fgtwrt-base sets the
#   host protection engine of the network processor (section hpe).
FSOC4_PACKAGES := kmod-fortinet-np6xlite ip-full ethtool devlink \
	fortigate-dualslot e2fsprogs blockdev \
	kmod-fsoc3-wdt kmod-usb-xhci-fsoc4 kmod-usb-storage \
	kmod-fs-vfat kmod-nls-cp437 kmod-nls-iso8859-1 kmod-nls-utf8 \
	kmod-hwmon-fsoc4 kmod-fsoc4-trng \
	kmod-bonding \
	kmod-ipsec kmod-ipsec4 kmod-ipsec6 kmod-xfrm-interface xfrm kmod-vrf \
	kmod-crypto-seqiv kmod-crypto-gcm kmod-crypto-ccm kmod-crypto-cmac \
	kmod-crypto-sha256 \
	kmod-wireguard wireguard-tools \
	strongswan strongswan-charon strongswan-swanctl \
	strongswan-mod-aes strongswan-mod-curve25519 \
	strongswan-mod-gcm strongswan-mod-gmp strongswan-mod-hmac \
	strongswan-mod-kdf strongswan-mod-kernel-netlink strongswan-mod-mgf1 \
	strongswan-mod-pubkey strongswan-mod-random strongswan-mod-sha1 \
	strongswan-mod-sha2 strongswan-mod-socket-default \
	strongswan-mod-updown strongswan-mod-vici \
	strongswan-mod-wolfssl strongswan-mod-x509 strongswan-mod-xcbc \
	luci luci-ssl luci-proto-wireguard luci-proto-xfrm \
	fgtwrt-base luci-app-fgtwrt \
	-ppp -ppp-mod-pppoe

define Device/fortinet_fg-40f
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiGate 40F
  SOC := fsoc4
  FORTIGATE_MODEL := FGT40F
  KERNEL_NAME := Image
  KERNEL := kernel-bin
  KERNEL_INITRAMFS = kernel-bin | fortigate-dtb-a64 | fortigate-flatkc | \
	fortigate-container | gzip-filename $$(FORTIGATE_MODEL)
  # arm64 has no device tree appended to the kernel: the boot loader
  # hands the one of the container over in x0
  FORTIGATE_CONTAINER_DTB := 1
  # Geometry of the firmware slots of the eMMC (256 MiB partitions, as on
  # the 60E): the container is also the image of the installer
  FORTIGATE_PART_SECTORS := 524288
  # P1 (the flatkc is the kernel alone, the system is the rootfs.gz of
  # the container, loaded by the boot loader): the container only fills
  # the first 32 764 KiB of the slot (partition 2 of the eMMC, sectors
  # L2 to L2 + 65527, L2 being the start of partition 2, see
  # FG40F_P2_START in the device tree); the rest of the slot holds the
  # rootfs_data of the overlay (sectors L2 + 65536 to L2 + 524287, the
  # last sector of the slot, aligned on the 4 KiB pages of its page
  # cache), formatted with mkfs.ext4 at the first boot. Sectors
  # L2 + 65528 to L2 + 65535 stay unused. The other admitted geometry is
  # a container of 32760 sectors (16 380 KiB, the earlier 40F images),
  # rootfs_data from L2 + 32768: FORTIGATE_CONTAINER_SECTORS and
  # FG40F_CONTAINER_SECTORS of the device tree must give the same value
  FORTIGATE_CONTAINER_SECTORS := 65528
  # Copied to /chosen of the device tree in case the boot loader leaves it
  # alone; if it sets linux,initrd-start itself, its value prevails
  FORTIGATE_INITRD_ADDR := 0x1A000000
  # The header of the stock kernels of this model: end of the command line
  # at 0xe2, no tag. The kernel ignores this command line (CONFIG_CMDLINE,
  # forced), the boot loader may read the name of the ramdisk from it.
  FORTIGATE_FLATKC_END := 0xe2
  FORTIGATE_FLATKC_TAG := 0
  FORTIGATE_CMDLINE := ro panic=5 console=ttyS0,9600 endbase=0xA0000 \
	nmi_watchdog=1 root=/dev/ram0 ramdisk_size=65536 initrd=/rootfs.gz \
	random.trust_cpu=on
  # Device tree variant (fortinet-fg40f.dts): none (default, the same as
  # DTS_CPPFLAGS=-DFG40F_PERSIST: installer windows and rootfs_data of the
  # installed image) or make DTS_CPPFLAGS=-DFG40F_STRICT (no write window,
  # no rootfs_data: test images booted from RAM). The command line of
  # the kernel (config-6.18, forced) carries no panic=: kernel.panic=3 of
  # /etc/sysctl.d/10-default.conf would override it. A build that must
  # stay halted on a panic, to read the console, adds a later sysctl.d
  # file with kernel.panic=0 (files/etc/sysctl.d/99-*.conf).
  DEVICE_DTS := fortinet-fg40f
  # The reset button (gpio-button-hotplug)
  DEVICE_PACKAGES := $(FSOC4_PACKAGES) kmod-gpio-button-hotplug
  SUPPORTED_DEVICES := fortinet,fg40f
endef
TARGET_DEVICES += fortinet_fg-40f

# FortiGate 80F: same FortiSOC4 as the 40F, 4 GiB of RAM, all eight cores of
# the SoC usable (four in the first images; four on the 40F family), eMMC
# (partition 2 at sector 786440, as on the 40F).
# The network processor with the ten front ports (wan1, wan2,
# internal1-6, a, b; the driver takes the board from the compatible of the
# machine) and the installer of the slot, as on the 40F. The boot loader of
# this model checks its own name in the TFTP image. Same kernel
# configuration as the 40F (CONFIG_NR_CPUS=8, TPM on SPI); its own hardware is
# in its device tree and in the packages below.
define Device/fortinet_fg-80f
  $(Device/fortinet_fg-40f)
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiGate 80F
  FORTIGATE_MODEL := FGT80F
  # Container of 32 MiB (65 528 sectors), rootfs_data from L2 + 65536:
  # the same value as FG80F_CONTAINER_SECTORS in fortinet-fg80f.dts
  FORTIGATE_CONTAINER_SECTORS := 65528
  # Device tree variant (fortinet-fg80f.dts), as on the 40F: none
  # (default, the same as DTS_CPPFLAGS=-DFG80F_PERSIST: installer windows
  # and rootfs_data of the installed image) or make
  # DTS_CPPFLAGS=-DFG80F_STRICT (no write window, no rootfs_data: images
  # booted from RAM)
  DEVICE_DTS := fortinet-fg80f
  # The reset button as on the 40F (gpio-button-hotplug, the only driver of
  # the keys node); the two power inputs are read in /sys/class/gpio (psu-a,
  # psu-b, gpio-export node, no package). The mux of the SFP cages (i2c1,
  # ethtool -m).
  DEVICE_PACKAGES := $(FSOC4_PACKAGES) kmod-gpio-button-hotplug \
	kmod-i2c-mux-pca954x
  SUPPORTED_DEVICES := fortinet,fg80f
endef
TARGET_DEVICES += fortinet_fg-80f

# FortiGate 100F: same FortiSOC4, eight cores, eMMC; 4 GiB of RAM on the
# first hardware generation, 8 GiB on the second, one image for both (the
# boot loader adds the RAM above 4 GiB to the device tree it hands over).
# The installer of the slot, as on the 40F and the 80F (partition 2 of the
# eMMC at sector 786440). Front ports: dmz and mgmt on the network
# processor; port1 to port12, wan1, wan2, ha1, ha2, x1 and x2 on the
# switch behind it (DSA ports over its 10G link to the network
# processor); port13 to port20 not driven yet. The boot
# loader of this model checks its own name in the TFTP image (FG100F, the
# name of the gzip member of the stock images of this model).
define Device/fortinet_fg-100f
  $(Device/fortinet_fg-40f)
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiGate 100F
  FORTIGATE_MODEL := FG100F
  # Container of 32 MiB (65 528 sectors), rootfs_data from L2 + 65536:
  # the same value as FG100F_CONTAINER_SECTORS in fortinet-fg100f.dts
  FORTIGATE_CONTAINER_SECTORS := 65528
  # Device tree variant (fortinet-fg100f.dts), as on the 40F and the 80F:
  # none (default, the same as DTS_CPPFLAGS=-DFG100F_PERSIST: installer
  # windows and rootfs_data of the installed image) or make
  # DTS_CPPFLAGS=-DFG100F_STRICT (no write window, no rootfs_data: images
  # booted from RAM)
  DEVICE_DTS := fortinet-fg100f
  # The reset button as on the 40F (gpio-button-hotplug); the two power
  # supplies are read in /sys/class/gpio (psu1, psu2, gpio-export node, no
  # package); the hardware monitor of the board (NCT7802Y, hwmon); the PCIe
  # root complex (pcie-fsoc4, stage=1 at boot as on the FortiWiFi 40F),
  # whose bus holds the switch of the front ports; the switch driver
  # (kmod-bcm5334x-dsa) is loaded at boot with readonly=0 (modules.mk):
  # it sets the switch up and creates its DSA ports.
  DEVICE_PACKAGES := $(FSOC4_PACKAGES) kmod-gpio-button-hotplug \
	kmod-hwmon-nct7802 kmod-pcie-fsoc4 kmod-bcm5334x-dsa
  SUPPORTED_DEVICES := fortinet,fg100f
endef
TARGET_DEVICES += fortinet_fg-100f

# FortiWiFi 40F-3G4G: the 40F board plus a QCA9984 radio (PCI id 168c:0046,
# surveyed under FortiOS) on the PCIe root complex (ath10k, the QCA9984
# firmware) and an EM7565
# LTE modem on USB (QMI: qmi_wwan and uqmi; MBIM: cdc_mbim and umbim;
# AT and diagnostic ports: option and qcserial). The root complex driver
# and the modem lines are installed; the modem is turned on at boot by
# /etc/init.d/fwf40f-lte (power, reset, W_DISABLE#) when the wwan
# interface (proto qmi, wan zone) comes up at boot.
# The boot loader of this model checks its own name in the TFTP image
# (FW40FI, the name of the gzip member of the stock images of this
# model). The devices of the I2C buses are read with the i2cget and
# i2cdetect applets of busybox (read-only buses, see fortinet-fg40f.dts);
# no driver for the PCIe clock generator at 0x68 (its probe writes to it).
define Device/fortinet_fwf-40f-3g4g
  $(Device/fortinet_fg-40f)
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiWiFi 40F-3G4G
  FORTIGATE_MODEL := FW40FI
  DEVICE_DTS := fortinet-fwf40f-3g4g
  # Container of 32 MiB (65 528 sectors), rootfs_data from L2 + 65536:
  # the same value as FG40F_CONTAINER_SECTORS in fortinet-fwf40f-3g4g.dts
  FORTIGATE_CONTAINER_SECTORS := 65528
  DEVICE_PACKAGES += kmod-pcie-fsoc4 \
	kmod-ath10k-ct ath10k-firmware-qca9984-ct \
	wpad-basic-mbedtls hostapd-common wifi-scripts iw \
	kmod-usb-net-qmi-wwan uqmi kmod-usb-net-cdc-mbim umbim \
	kmod-usb-serial-option kmod-usb-serial-qualcomm luci-proto-qmi
  SUPPORTED_DEVICES := fortinet,fwf40f-3g4g
endef
TARGET_DEVICES += fortinet_fwf-40f-3g4g

# FortiWiFi 40F: the 40F board plus a QCA9984 radio (PCI id 168c:0046) on
# the PCIe root complex (ath10k, the QCA9984 firmware). No LTE modem on
# this variant. The boot loader of this model checks its own name in the
# TFTP image (FWF40F, the name of the gzip member of the stock images of
# this model).
define Device/fortinet_fwf-40f
  $(Device/fortinet_fg-40f)
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiWiFi 40F
  FORTIGATE_MODEL := FWF40F
  DEVICE_DTS := fortinet-fwf40f
  # Container of 32 MiB (65 528 sectors), rootfs_data from L2 + 65536:
  # the same value as FG40F_CONTAINER_SECTORS in fortinet-fwf40f.dts
  FORTIGATE_CONTAINER_SECTORS := 65528
  DEVICE_PACKAGES += kmod-pcie-fsoc4 \
	kmod-ath10k-ct ath10k-firmware-qca9984-ct \
	wpad-basic-mbedtls hostapd-common wifi-scripts iw
  SUPPORTED_DEVICES := fortinet,fwf40f
endef
TARGET_DEVICES += fortinet_fwf-40f

# FortiGate 40F-3G4G: the 40F board plus an EM7565 LTE modem on USB (QMI:
# qmi_wwan and uqmi; MBIM: cdc_mbim and umbim; AT and diagnostic ports:
# option and qcserial). No radio on this variant: the PCIe root complex
# stays unused. The modem lines are installed; the modem is turned on at
# boot by the LTE init script (power, reset, W_DISABLE#) when the wwan
# interface (proto qmi, wan zone) comes up at boot. The boot loader of
# this model checks its own name in the TFTP image (FG40FI, the name of
# the gzip member of the stock images of this model).
define Device/fortinet_fgt-40f-3g4g
  $(Device/fortinet_fg-40f)
  DEVICE_VENDOR := Fortinet
  DEVICE_MODEL := FortiGate 40F-3G4G
  FORTIGATE_MODEL := FG40FI
  DEVICE_DTS := fortinet-fgt40f-3g4g
  # Container of 32 MiB (65 528 sectors), rootfs_data from L2 + 65536:
  # the same value as FG40F_CONTAINER_SECTORS in fortinet-fgt40f-3g4g.dts
  FORTIGATE_CONTAINER_SECTORS := 65528
  DEVICE_PACKAGES += kmod-usb-net-qmi-wwan uqmi kmod-usb-net-cdc-mbim umbim \
	kmod-usb-serial-option kmod-usb-serial-qualcomm luci-proto-qmi
  SUPPORTED_DEVICES := fortinet,fgt40f-3g4g
endef
TARGET_DEVICES += fortinet_fgt-40f-3g4g
