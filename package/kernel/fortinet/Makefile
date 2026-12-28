#
# SPDX-License-Identifier: GPL-2.0-only
#
# Out-of-tree kernel modules for the Fortinet IP blocks: the NP4Lite and
# NP6Lite network processors and the CP7 crypto engine.
#
# src/ is generated from the kernel sources of the sub-targets; only this
# Makefile is maintained by hand.
#

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=fortinet
PKG_RELEASE:=3
PKG_LICENSE:=GPL-2.0-only
PKG_CONFIG_DEPENDS:=CONFIG_FORTINET_NP6XLITE_DEBUG CONFIG_FORTINET_NP6XLITE_XDIAG

include $(INCLUDE_DIR)/package.mk

# The network processors have no known reset: a driver takes the block over
# from the boot loader once and keeps it for good (no remove, no module_exit).
# They are loaded in the boot module set, before the network setup of preinit,
# so that their interfaces exist when the interfaces are named. The crypto
# engine comes after the network processor whose interrupt it needs.

define KernelPackage/fortinet-np4lite
  SUBMENU:=Network Devices
  TITLE:=Fortinet NP4Lite network processor
  DEPENDS:=@(TARGET_fortisoc_fsoc1||TARGET_fortisoc_fsoc2) \
	+kmod-nf-flow \
	+TARGET_fortisoc_fsoc2:kmod-crypto-md5 \
	+TARGET_fortisoc_fsoc2:kmod-crypto-sha1
  FILES:=$(PKG_BUILD_DIR)/fortinet-np4lite.ko
  AUTOLOAD:=$(call AutoLoad,20,fortinet-np4lite,1)
  KCONFIG:=
endef

define KernelPackage/fortinet-np4lite/description
 Ethernet driver for the NP4Lite network processor: one network interface
 per port, routed IPv4 flows offloaded through a netfilter flow table with
 the "offload" flag and, where the SoC has them, the ports of the switch
 behind the network processor's links. On the FortiSOC2, the IPsec ESP
 offload is built into the module only with kmod-fortinet-np4lite-ipsec.
 Once loaded, the module cannot be unloaded.
endef

# The IPsec engine glue (np4lite-ipsec.o) is linked into fortinet-np4lite.ko
# when the kernel has XFRM_OFFLOAD and INET_ESP_OFFLOAD (src/Kbuild).
# XFRM_OFFLOAD is only selected by INET_ESP_OFFLOAD, which kmod-ipsec4 sets
# to n. A "y" is the one value that package-metadata.pl keeps whatever the
# order of the packages, so this package asks for "y"; with INET_ESP built
# as a module, Kconfig turns it into "m": esp4_offload.ko, which the kernel
# needs for any ESP state offloaded to a device ("Type doesn't support
# offload" without it), is then shipped here.
define KernelPackage/fortinet-np4lite-ipsec
  SUBMENU:=Network Devices
  TITLE:=Fortinet NP4Lite IPsec ESP offload
  DEPENDS:=@TARGET_fortisoc_fsoc2 +kmod-fortinet-np4lite +kmod-ipsec4
  KCONFIG:= \
	CONFIG_INET_ESP_OFFLOAD=y \
	CONFIG_XFRM_OFFLOAD=y \
	CONFIG_NF_FLOW_TABLE_XFRM_OFFLOAD=y
  FILES:=$(LINUX_DIR)/net/ipv4/esp4_offload.ko
  AUTOLOAD:=$(call AutoLoad,33,esp4_offload)
endef

define KernelPackage/fortinet-np4lite-ipsec/description
 IPsec ESP offload of the NP4Lite network processor (FortiSOC2): IPv4 ESP
 states added with "offload packet" on a port of the network processor are
 handled by its IPsec engine, and flow table flows sent through such a
 state stay offloaded. Selecting this package builds the offload into
 kmod-fortinet-np4lite and turns on the kernel options it needs
 (INET_ESP_OFFLOAD, XFRM_OFFLOAD, NF_FLOW_TABLE_XFRM_OFFLOAD).
endef

# On the FortiSOC2, two fw4 chain includes clamp the TCP MSS of the flows
# carried by an IPsec SA (see the files). Their "meta secpath" and "rt ipsec"
# expressions only exist in a kernel built with CONFIG_XFRM, and fw4 loads
# its ruleset in one transaction: a single rule the kernel rejects ("Not
# supported") leaves the device with no firewall table at all, flow offload
# included. Install them only when the kernel this module is built against
# has XFRM, i.e. when an IPsec package (kmod-ipsec) is part of the build.
NP4LITE_NFT:=/usr/share/nftables.d/chain-pre

define KernelPackage/fortinet-np4lite/install
	if [ "$(SUBTARGET)" = fsoc2 ] && \
	   grep -qx 'CONFIG_XFRM=y' $(LINUX_DIR)/.config; then \
		$(INSTALL_DIR) $(1)$(NP4LITE_NFT)/mangle_prerouting \
			$(1)$(NP4LITE_NFT)/mangle_forward && \
		$(INSTALL_DATA) \
			./files/nftables.d/chain-pre/mangle_prerouting/10-ipsec-mss.nft \
			$(1)$(NP4LITE_NFT)/mangle_prerouting/ && \
		$(INSTALL_DATA) \
			./files/nftables.d/chain-pre/mangle_forward/10-ipsec-mss.nft \
			$(1)$(NP4LITE_NFT)/mangle_forward/; \
	fi
endef

define KernelPackage/fortinet-np6lite
  SUBMENU:=Network Devices
  TITLE:=Fortinet NP6Lite network processor
  DEPENDS:=@TARGET_fortisoc_fsoc3 +kmod-nf-flow \
	+kmod-crypto-md5 +kmod-crypto-sha1
  FILES:=$(PKG_BUILD_DIR)/fortinet-np6lite.ko
  AUTOLOAD:=$(call AutoLoad,20,fortinet-np6lite,1)
  KCONFIG:=
endef

define KernelPackage/fortinet-np6lite/description
 Host interface of the NP6Lite network processor: MDIO master, one network
 interface per directly attached port, and the offload of flow table flows
 to the session engine. The IPsec ESP offload is built into the module
 only with kmod-fortinet-np6lite-ipsec. Once loaded, the module cannot be
 unloaded.
endef

# As for the NP4Lite: the IPsec engine glue (np6lite-ipsec.o) is linked into
# fortinet-np6lite.ko when the kernel has XFRM_OFFLOAD and INET_ESP_OFFLOAD
# (src/Kbuild); this package asks for them and ships esp4_offload.ko.
define KernelPackage/fortinet-np6lite-ipsec
  SUBMENU:=Network Devices
  TITLE:=Fortinet NP6Lite IPsec ESP offload
  DEPENDS:=@TARGET_fortisoc_fsoc3 +kmod-fortinet-np6lite +kmod-ipsec4
  KCONFIG:= \
	CONFIG_INET_ESP_OFFLOAD=y \
	CONFIG_XFRM_OFFLOAD=y \
	CONFIG_NF_FLOW_TABLE_XFRM_OFFLOAD=y
  FILES:=$(LINUX_DIR)/net/ipv4/esp4_offload.ko
  AUTOLOAD:=$(call AutoLoad,33,esp4_offload)
endef

define KernelPackage/fortinet-np6lite-ipsec/description
 IPsec ESP offload of the NP6Lite network processor (FortiSOC3): outbound
 IPv4 ESP states added with "offload packet" on a port of the network
 processor are handled by its in-line IPsec engine (AES-CBC or 3DES-CBC
 with HMAC-MD5, HMAC-SHA1 or HMAC-SHA256); inbound states stay in software.
 Selecting this package builds the offload into kmod-fortinet-np6lite and
 turns on the kernel options it needs (INET_ESP_OFFLOAD, XFRM_OFFLOAD,
 NF_FLOW_TABLE_XFRM_OFFLOAD).
endef

define KernelPackage/fortinet-np6xlite
  SUBMENU:=Network Devices
  TITLE:=Fortinet NP6XLite network processor
  # nf-conntrack: lf_mode walks the conntrack table; nf-flow: a flow of the
  # flow table taken back at a policy event is torn down (flow_offload_teardown)
  DEPENDS:=@TARGET_fortisoc_fsoc4 +kmod-nf-conntrack +kmod-nf-flow
  FILES:=$(PKG_BUILD_DIR)/fortinet-np6xlite.ko
  # Loaded at boot (not in preinit). Its settings are constants at their
  # production values (the five ports, the TX credit controller, the
  # hardware init sequence); only a build with FORTINET_NP6XLITE_DEBUG
  # makes them module parameters again. The limits of the offload and of
  # the host poll (host_guard_flows, oft_min_free, ft_stats_ms, poll_us)
  # stay writable in every build, bounded at the write. A "blacklist fortinet-np6xlite"
  # line of /etc/modules.conf stops it only on a persistent overlay;
  # booted from RAM, nothing does (another image, or the stock firmware).
  AUTOLOAD:=$(call AutoLoad,30,fortinet-np6xlite)
  # devlink instance (HPE and fp-anomaly traps, read
  # only by default); NET_DEVLINK has a prompt from fsoc4 patch 354.
  # NF_FLOW_TABLE_XFRM_OFFLOAD: the flow table looks the route of the
  # other direction up through xfrm, so a flow set up by a packet the
  # device decrypted (xfrm packet offload) sends that direction through
  # the outbound policy and never in clear; dropped by Kconfig in a
  # kernel without XFRM_OFFLOAD.
  KCONFIG:= \
	CONFIG_NET_DEVLINK=y \
	CONFIG_NF_FLOW_TABLE_XFRM_OFFLOAD=y
endef

# hwinit: the sequence the module plays at probe in place of stage D
# (np6xlite-hwinit-80f.seq on the FortiGate 80F: the same SoC part, the port
# LIF lines of its ten ports, generated from np6xlite-hwinit.seq)
# (np6xlite-hwinit-100f.seq on the FortiGate 100F: the same SoC part, its
# DDR window, trunk 0 of the 10G link and the port LIF lines of its three ports)
# (np6xlite-dbg-seq.h, F0 conforming 3/3); stage D
# when it is missing or a line fails. A data file, generated by
# tools/np-seq-gen.py: replaced without rebuilding the module.
define KernelPackage/fortinet-np6xlite/install
	$(INSTALL_DIR) $(1)/lib/firmware
	$(INSTALL_DATA) ./files/np6xlite/np6xlite-hwinit.seq $(1)/lib/firmware/
	$(INSTALL_DATA) ./files/np6xlite/np6xlite-hwinit-80f.seq $(1)/lib/firmware/
	$(INSTALL_DATA) ./files/np6xlite/np6xlite-hwinit-100f.seq $(1)/lib/firmware/
	$(if $(CONFIG_FORTINET_NP6XLITE_DEBUG),$(INSTALL_DATA) ./files/np6xlite/np6xlite-snap.map $(1)/lib/firmware/)
endef

# Test harness of the NP6XLite (debugfs npdbg_cmd, seq written by hand,
# snap, session engine by hand); off in
# production images.
define KernelPackage/fortinet-np6xlite/config
	config FORTINET_NP6XLITE_DEBUG
		bool "NP6XLite debug interface (debug writer, seq, snap, sse_cmd)"
		depends on PACKAGE_kmod-fortinet-np6xlite
		default n
	config FORTINET_NP6XLITE_XDIAG
		bool "NP6XLite 10G link diagnostics (debugfs xdiag: register lists, armed volatile writes; xstep: lane set-up steps by hand)"
		depends on PACKAGE_kmod-fortinet-np6xlite
		default n
endef

define KernelPackage/fortinet-np6xlite/description
 Host interface of the NP6XLite network processor (FortiSOC4, FortiGate 40F):
 one network interface per directly attached front port, the host queues
 polled (no interrupt); IPv4 and IPv6 flows of an nftables flow table with
 "flags offload" (routed, SNAT, DNAT, NAPT) offloaded to the session engine,
 lan ports of one bridge of two or more on the internal virtual switch; with
 lf_mode=1 (off by default, lf_mode=0), the long flows of the conntrack table (past lf_pkts
 packets) offloaded with no flow table and nothing run per packet; with
 lf_mode=2, one-way flows too (only the direction seen offloaded, aged by the
 packets the engine counts). Takes the network
 processor over as a boot from RAM leaves it; after a boot from the eMMC,
 also opens the host queue of the egress switch and sets LIF 0 up
 (lif0_init) and brings the SERDES up. Auto-loaded at boot; it
 cannot be unloaded once in, its shutdown hook puts the network processor
 back at rest for a reboot (quiesce, writable). A panic skips that hook.
endef

define KernelPackage/fortinet-cp7
  SUBMENU:=Cryptographic API modules
  TITLE:=Fortinet CP7 crypto engine
  DEPENDS:=@(TARGET_fortisoc_fsoc1||TARGET_fortisoc_fsoc2) \
	+TARGET_fortisoc_fsoc2:kmod-fortinet-np4lite \
	+kmod-crypto-authenc \
	+kmod-crypto-cbc \
	+kmod-crypto-des \
	+kmod-crypto-hmac \
	+kmod-crypto-md5 \
	+kmod-crypto-sha1 \
	+kmod-crypto-sha256 \
	+kmod-crypto-sha512
  FILES:=$(PKG_BUILD_DIR)/fortinet-cp7.ko
  AUTOLOAD:=$(call AutoLoad,21,fortinet-cp7,1)
  KCONFIG:=
endef

define KernelPackage/fortinet-cp7/description
 Crypto engine of the CP7 block: cbc(aes), cbc(des3_ede) and cbc(des), and
 the authenc() AEAD combinations used by IPsec ESP. Requests the engine
 cannot do go to the software implementations.
endef

FORTINET_MODS:= \
	$(if $(CONFIG_PACKAGE_kmod-fortinet-np4lite),FORTINET_NP4LITE=m) \
	$(if $(CONFIG_PACKAGE_kmod-fortinet-np6lite),FORTINET_NP6LITE=m) \
	$(if $(CONFIG_PACKAGE_kmod-fortinet-np6xlite),FORTINET_NP6XLITE=m) \
	$(if $(CONFIG_PACKAGE_kmod-fortinet-cp7),FORTINET_CP7=m)

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		FORTINET_SOC="$(SUBTARGET)" \
		$(FORTINET_MODS) \
		$(if $(CONFIG_FORTINET_NP6XLITE_DEBUG),FORTINET_NP6XLITE_DEBUG=y) \
		$(if $(CONFIG_FORTINET_NP6XLITE_XDIAG),FORTINET_NP6XLITE_XDIAG=y) \
		modules
endef

$(eval $(call KernelPackage,fortinet-np4lite))
$(eval $(call KernelPackage,fortinet-np4lite-ipsec))
$(eval $(call KernelPackage,fortinet-np6lite))
$(eval $(call KernelPackage,fortinet-np6lite-ipsec))
$(eval $(call KernelPackage,fortinet-np6xlite))
$(eval $(call KernelPackage,fortinet-cp7))
