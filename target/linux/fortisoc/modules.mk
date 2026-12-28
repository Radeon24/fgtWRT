# SPDX-License-Identifier: GPL-2.0-only
#
# Kernel modules of the FortiSOC4: the watchdog is loaded at boot, before
# procd opens /dev/watchdog; the xHCI glue is loaded at boot, after the
# xHCI host drivers.

define KernelPackage/fsoc3-wdt
  SUBMENU:=$(OTHER_MENU)
  TITLE:=Fortinet FortiSOC3/FortiSOC4 watchdog
  DEPENDS:=@TARGET_fortisoc_fsoc4
  KCONFIG:=CONFIG_FSOC3_WATCHDOG
  FILES:=$(LINUX_DIR)/drivers/watchdog/fsoc3-wdt.ko
  # boot flag: loaded in preinit (/etc/modules-boot.d), so that procd
  # finds /dev/watchdog when it opens it, then keeps it fed
  AUTOLOAD:=$(call AutoLoad,50,fsoc3-wdt,1)
endef

define KernelPackage/fsoc3-wdt/description
 Watchdog block of the FortiSOC3, also found on the FortiSOC4. Loaded at
 boot; procd opens /dev/watchdog, arms it (30 s by default) and feeds it
 ("ubus call system watchdog" shows and changes the settings). A hung
 system restarts when the timeout expires.
endef

$(eval $(call KernelPackage,fsoc3-wdt))

define KernelPackage/usb-xhci-fsoc4
  TITLE:=Fortinet FortiSOC4 xHCI glue
  DEPENDS:=@TARGET_fortisoc_fsoc4 +kmod-usb3
  KCONFIG:=CONFIG_USB_XHCI_FSOC4
  FILES:=$(LINUX_DIR)/drivers/usb/host/xhci-fsoc4.ko
  # after kmod-usb3 (54, boot flag: xhci-plat-hcd loaded in preinit), so
  # that the generic-xhci child is bound when the glue creates it
  AUTOLOAD:=$(call AutoLoad,55,xhci-fsoc4)
  $(call AddDepends/usb)
endef

define KernelPackage/usb-xhci-fsoc4/description
 Enables the xHCI controller of the FortiSOC4 through the system manager,
 creates it (generic-xhci), then enables its interrupt in the host glue
 (INTEN.XHC). Loaded at boot, after xhci-plat-hcd.
endef

$(eval $(call KernelPackage,usb-xhci-fsoc4))

define KernelPackage/hwmon-fsoc4
  SUBMENU:=$(HWMON_MENU)
  TITLE:=Fortinet FortiSOC4 temperature sensor
  DEPENDS:=@TARGET_fortisoc_fsoc4 +kmod-hwmon-core
  KCONFIG:=CONFIG_SENSORS_FSOC4_THERMAL
  FILES:=$(LINUX_DIR)/drivers/hwmon/fsoc4-thermal.ko
  AUTOLOAD:=$(call AutoProbe,fsoc4-thermal)
endef

define KernelPackage/hwmon-fsoc4/description
 Internal temperature sensor of the FortiSOC4, read through the system
 manager (temp1_input in millidegrees, scale checked on the 40F).
 Loaded at boot.
endef

$(eval $(call KernelPackage,hwmon-fsoc4))

define KernelPackage/fsoc4-trng
  SUBMENU:=$(OTHER_MENU)
  TITLE:=Fortinet FortiSOC4 random number generator
  DEPENDS:=@TARGET_fortisoc_fsoc4 +kmod-random-core
  KCONFIG:=CONFIG_HW_RANDOM_FSOC4
  FILES:=$(LINUX_DIR)/drivers/char/hw_random/fsoc4-trng.ko
  # after the NP6XLite driver (30), which owns the register window
  AUTOLOAD:=$(call AutoLoad,31,fsoc4-trng)
  MODPARAMS.fsoc4-trng:=stage=4
endef

define KernelPackage/fsoc4-trng/description
 Random number generator of the NP6XLite of the FortiSOC4. Loaded at
 boot with stage=4 (/etc/modules.d/31-fsoc4-trng): enables the generator,
 checks 64 words, registers the hwrng; about 3 s at probe. Lower stages
 (0-3, by hand) stop before registering.
endef

$(eval $(call KernelPackage,fsoc4-trng))

define KernelPackage/pcie-fsoc4
  SUBMENU:=$(OTHER_MENU)
  TITLE:=Fortinet FortiSOC4 PCIe root complex
  DEPENDS:=@TARGET_fortisoc_fsoc4
  KCONFIG:=CONFIG_PCIE_FSOC4
  FILES:=$(LINUX_DIR)/drivers/pci/controller/pcie-fsoc4.ko
  # The controller is brought up before the network processor module
  # (/etc/modules.d/29-pcie-fsoc4 is loaded before 30-fortinet-np6xlite:
  # kmodloader loads the files in name order, each numbered one as soon
  # as it is read)
  AUTOLOAD:=$(call AutoLoad,29,pcie-fsoc4)
  MODPARAMS.pcie-fsoc4:=stage=1 verbose=1
endef

define KernelPackage/pcie-fsoc4/description
 Root complex of the FortiSOC4 (one root port and its slot, legacy INTx).
 Loaded at boot with stage=1 (bring-up and bus scan), before the NP6XLite
 module, as the stock firmware does; stage=0 only reads and logs the
 controller.
endef

$(eval $(call KernelPackage,pcie-fsoc4))

define KernelPackage/bcm5334x-dsa
  SUBMENU:=$(OTHER_MENU)
  TITLE:=Broadcom BCM5334x switch behind the FortiSOC4 PCIe root port
  DEPENDS:=@TARGET_fortisoc_fsoc4 +kmod-dsa +kmod-of-mdio +kmod-pcie-fsoc4 \
	+kmod-hwmon-core
  KCONFIG:=CONFIG_NET_DSA_BCM5334X CONFIG_NET_DSA_TAG_BCM5334X_8021Q
  FILES:= \
	$(LINUX_DIR)/drivers/net/ethernet/broadcom/bcm5334x-dsa.ko \
	$(LINUX_DIR)/net/dsa/tag_bcm5334x_8021q.ko
  # Loaded at boot with readonly=0: the switch is set up and its DSA
  # ports created from the device tree (they wait for the conduit, the
  # 10G port of the NP), with its tag driver (a dependency of the
  # switch driver, loaded before it). A failed set-up leaves the
  # switch in reset, the NP ports and the fans untouched.
  AUTOLOAD:=$(call AutoLoad,32,tag_bcm5334x_8021q bcm5334x-dsa)
  MODPARAMS.bcm5334x-dsa:=readonly=0
endef

define KernelPackage/bcm5334x-dsa/description
 Broadcom BCM5334x (Hurricane 2) switch on the PCIe bus of a FortiGate
 and its tag_8021q protocol. Loaded at boot with readonly=0: on the
 BCM53346 of the FortiGate 100F, full set-up, one DSA port per GE port
 with an internal PHY (port1-port12, wan1, wan2, ha1, ha2) and per SFP+
 cage (x1, x2; port13-port20 not driven yet), the 10G port of the NP
 (uplink) as conduit, the temperature of the switch as a hwmon
 device (temp1). Reloaded with readonly=1: memory decoding on, revision
 checked, tables read over the S-Channel in debugfs (bcm5334x-ro/),
 nothing set up.
endef

$(eval $(call KernelPackage,bcm5334x-dsa))
