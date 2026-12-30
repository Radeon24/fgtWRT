<h1 align="center">
  <img src="docs/fgtwrt-logo-wordmark.svg" alt="fgtWRT" height="96">
</h1>

<p align="center">OpenWrt for decommissioned Fortinet FortiGate appliances, with their network and crypto accelerators</p>

> [!CAUTION]
> **Experimental software. Use at your own risk.**
>
> - This project is **very young** and still needs **a lot of testing**. Expect bugs.
> - A large part of the code was **written with the help of an LLM-based coding assistant**.
> - There is **no warranty** of any kind: it may not work on your unit, and it may leave it unable to boot.
> - Installing writes to the **internal boot disk** of the appliance (its boot sector and one firmware
>   slot). **Before you start, back up the configuration of the stock firmware and keep an official
>   firmware image (`.out`) for your model at hand**, so that you can reinstall the stock firmware if
>   anything goes wrong.

*fgtWRT is not affiliated with or endorsed by Fortinet, Inc. or by the OpenWrt project.
Fortinet and FortiGate are trademarks of Fortinet, Inc.; they are used here only to name the hardware
this project runs on.*

---

## Supported devices

| Model | SoC and cores | Network processor | Crypto engine | Switch | Status |
|---|---|---|---|---|---|
| FortiGate 60D | SoC2 | NP4Lite | on-chip VPN engine | BCM53128 | **Earlier revision** |
| FortiGate 90D | SoC2 | NP4Lite | on-chip VPN engine | 2 × BCM53128 | **Earlier revision** |
| FortiGate 60E | SoC3 (4 × Cortex-A9) | NP6Lite | on-chip engine (no driver) | BCM53128 | **Earlier revision** |
| FortiGate 100D | x86 PC (no Fortinet SoC) | none | CP8 (no driver) | BCM53314 | **Current** |
| FortiGate/FortiWiFi 40F family (40F, 40F-3G4G, FWF-40F, FWF-40F-3G4G) | SoC4 (4 of its 8 cores usable) | NP6XLite | CP9XLite (no driver) | none (ports on the NP) | **Current** |
| FortiGate 80F | SoC4 (8 cores) | NP6XLite | CP9XLite (no driver) | none (ports on the NP, 2 SFP cages) | **Current** |
| FortiGate 100F | SoC4 (8 cores) | NP6XLite | CP9XLite (not used) | BCM53346 (switch support at a very early stage) | **Current, partial** |
| FortiGate 60C | SoC1 (FS1) | NPLite | VPN_LITE | Marvell 88E6161 | **Planned** |

All images are built from this repository and can be installed with persistent storage. The status says which
code a model runs, not how mature it is: the whole project is experimental.

- **Current**: built from the head of the `fgtwrt` branch, with the current drivers (see
  [Quick start](#quick-start)). Within the 40F family, the **FortiGate 40F** and the **FortiWiFi 40F-3G4G** have
  been validated on hardware; the FortiGate 40F-3G4G and the FortiWiFi 40F are built, not tested on hardware.
  The FortiGate 80F and 100D were validated on hardware with an earlier revision, not with this build. On the
  100D, what changed since then (kernel CPU mitigations, early init, installer checks, error paths of the switch
  driver, `wan2` in the `wan` zone) has not run on hardware yet.
- **Current, partial** (FortiGate 100F): only what is listed as tested in [its section](#fortigate-100f) has been
  exercised on hardware, on a single unit, and the support of its switch is at a **very early stage**.
- **Earlier revision** (60D, 90D, 60E): **older drivers**, at a pinned revision. 60E: commit `0b2480e6ba2`
  (`r0+37780-0b2480e6ba2`), validated on hardware. 60D and 90D: commit `59b1585d5e1` (`r0+37432-59b1585d5e1`); the
  hardware validation was done on slightly earlier builds, not on this exact commit. These models are to be tested
  again with the current code. Read [Known limitations](#known-limitations) before building a 60D or 90D image
  from a later revision.
- **Planned**: no OpenWrt profile in the tree yet.

---

## Hardware support by chip

Driver support for each accelerator, as implemented in this repository.

**Legend.**
✅ validated on hardware (for SoC2 and SoC3, with the older drivers of their pinned revision, see
[Supported devices](#supported-devices)) ·
🧪 implemented, validation in progress ·
❌ the hardware can do it, the driver does not (yet), or the feature is not enabled in the published
images ·
— the hardware cannot do it.

Hardware flow offload uses the standard OpenWrt setting: *Network → Firewall → General Settings →
Routing/NAT Offloading → Hardware flow offloading* (`flow_offloading_hw` in `/etc/config/firewall`). In
the published SoC4 images (40F family, 80F, 100F), both software and hardware flow offloading are
**enabled by default**, so the setting shows as *Hardware flow offloading* in the Firewall page of LuCI.
**If the appliance terminates IPsec tunnels, read the [IPsec security warning](#ipsec-security-warning)
first.**

### Network processors

| Feature | NPLite<br>(SoC1) | NP4Lite<br>(SoC2) | NP6Lite<br>(SoC3) | NP6XLite<br>(SoC4) |
|---|:---:|:---:|:---:|:---:|
| IPv4 routing, TCP and UDP | 🧪 | ✅ | ✅ | ✅ |
| IPv4 SNAT / DNAT, with port translation | 🧪 | ✅ | ✅ | ✅ |
| IPv6 routing, TCP and UDP | — | — | ✅ | ✅ |
| IPv6 NAT (NAT66) | — | — | ✅ one address per flow | ✅ one address per flow |
| ICMP | ❌ | ❌ | ❌ | CPU |
| GRE | — | — | — | CPU |
| 802.1Q VLAN (one tag) | 🧪 | 🧪 | 🧪 | ✅ VLAN uppers |
| QinQ / 802.1ad | — | — | ❌ | CPU |
| PPPoE | — | — | ❌ | not in the images (no `ppp` package) |
| Flows through the ports of an external switch | ❌ | ✅ | 🧪 | ❌ on the 100F (ports behind its switch are CPU-handled) |
| Link aggregation (bonding) endpoints | ❌ | ✅ | 🧪 | ✅ ports of the NP |
| Offloaded connections | 4096 | 4096 | 65536 | about 524 000 (1 048 576 flow entries, one per direction) |
| Per-flow byte / packet counters | 🧪 | 🧪 | ❌ | ✅ |
| Inline IPsec (ESP) in the NP | — (via VPN_LITE) | ✅ outbound | ✅ outbound only | ✅ both directions (100F: `dmz` only) |
| RX/TX checksum offload | 🧪 | 🧪 | ✅ | not in the driver |
| TSO | ❌ | ❌ | ❌ | not in the driver |

Notes:

- NPLite and NP4Lite share one driver; the NP4Lite adds inline IPsec and switch-port offload. The 60C
  has no OpenWrt image yet, so its column describes the kernel driver only.
- NP6XLite (`fortinet-np6xlite`): IPv4 and IPv6 flows of the nftables flow table (routed, SNAT, DNAT,
  port translation, 802.1Q VLAN uppers) are offloaded at line rate (941–942 Mbit/s, the limit of the
  1 Gbit/s port, measured with both traffic endpoints outside the appliance). Inline
  IPsec is offloaded in both directions; by default AES-CBC and AES-GCM (128/192/256-bit keys), CBC with
  HMAC-SHA1-96 or HMAC-SHA-256-128; the weak ones (MD5, DES/3DES, CBC without authentication) only on request
  (`ipsec_algos`, default `0x13`). The outer tunnel must be IPv4. AES-CTR (rfc3686) and
  HMAC-SHA-256-96 are **refused** — see [Known limitations](#known-limitations). A Linux bridge of NP
  ports is switched by the NP's internal virtual switch (switchdev on by default), and routed flows
  between a port outside the bridge and a bridge port are offloaded too.
- *CPU* or *not in the driver* in the NP6XLite column: handled in software; what the hardware could do is
  not established.
- The NP6XLite column was validated on the 40F family. For the 100F, see [its section](#fortigate-100f).
- The FortiGate 100D has no network processor: none of these columns applies to it.
- Firewall: adding or reloading a rule does **not** interrupt already-open connections — the
  `established` state is accepted before any other rule by firewall4, so existing flows keep passing.
  To cut them, flush the connection tracking table: `echo f > /proc/net/nf_conntrack` (any text
  without a dot or a colon flushes everything); write an IP address instead of `f` to flush only the
  connections involving that address.

### Crypto engines

| Feature (Linux crypto API) | VPN_LITE<br>(SoC1) | VPN engine<br>(SoC2) | SoC3 engine | CP9XLite<br>(SoC4) | CP8<br>(100D) |
|---|:---:|:---:|:---:|:---:|:---:|
| `cbc(aes)` 128/192/256 | 🧪 | ✅ | ❌ | ❌ | ❌ |
| `cbc(des3_ede)`, `cbc(des)` | 🧪 | 🧪 | ❌ | ❌ | ❌ |
| `authenc(hmac(sha1\|md5), cbc(aes\|des3_ede))` | 🧪 | ✅ | ❌ | ❌ | ❌ |
| `authenc(hmac(sha256),…)`, `authenc(hmac(sha512),…)` | — | 🧪 | ❌ | ❌ | ❌ |
| HMAC-SHA384 | — | ❌ | ❌ | ❌ | ❌ |
| AES-GCM, AES-CTR, AES-ECB, ChaCha20-Poly1305 | — | — | ❌ no driver | ❌ | ❌ |
| Hash only (ahash) | ❌ | ❌ | ❌ | ❌ | ❌ |

Notes:

- The Linux crypto driver `fortinet-cp7` (algorithms `*-cp7`) drives the VPN_LITE engine of SoC1 and
  the VPN engine of SoC2.
- SoC3 (60E), SoC4 (40F family, 80F, 100F) and the CP8 of the 100D have a crypto engine but **no driver
  yet**: software crypto only. WireGuard and OpenVPN run on the CPU everywhere.

### External switches

| Switch (models) | Driver | Bridging | VLANs | LAG | Routed/NAT offload through its ports |
|---|---|---|---|---|---|
| Marvell 88E6161 (60C) | no OpenWrt image for the 60C yet | — | — | — | — |
| Broadcom BCM53128 (60D, 90D, 60E) | `b53` (Linux) | ✅ ports of a bridge switched by the chip | 🧪 802.1Q on bonds | ✅ BCM53128 trunk, LACP validated | ✅ NP4Lite (60D, 90D) · 🧪 NP6Lite (60E) |
| Broadcom BCM53314 (100D) | `bcm5331x-dsa` | ✅ (hwbridge, address table) | ✅ one 802.1Q VLAN per port, QinQ | ✅ hardware LAG (LACP) | — no NP: routed/NAT on the CPU |
| Broadcom BCM53346 (100F) | `bcm5334x-dsa` — **very early stage** | 🧪 ports work; frames between two ports of one bridge are forwarded by the switch itself | 🧪 only one bridge with VLAN filtering: 384 VLANs, VIDs 1–3071; 128 VLAN interfaces on the switch ports | ❌ not in the driver | ❌ no hardware flow offload: traffic handled by the CPU |

---

## FortiGate 100F

> The FortiGate 100F is a rack-mount appliance built on the SoC4, with 8 CPU cores, the NP6XLite and
> 4 or 8 GB of RAM depending on the hardware generation (one image for both, tested on the 8 GB one).
> Its front ports go through an external switch (Broadcom BCM53346), wired to the network processor
> by two 10G links, of which OpenWrt uses only one for now; `mgmt` and `dmz` are wired directly to the SoC.
>
> **Tested:**
>
> - Boot from RAM (TFTP through `mgmt`), over repeated cold boots.
> - `mgmt` and `dmz` (direct to the SoC): link and traffic; `ethtool` reports their speed and duplex (1000/Full),
>   so that a bond of both in 802.3ad (LACP) mode comes up with its two ports. Tested with a switch: when the
>   switch drops one port, traffic stops for 0.3 to 0.4 s; when the port is taken down on the 100F
>   (`ip link set … down`), traffic stops for 2.6 to 3.9 s, because the link stays up on the switch side until
>   LACP notices.
> - `port1`, `port2` and `wan1` (through the switch): link and traffic in both directions, 1 000/1 000 pings
>   without loss on `port1` and `port2`.
> - Default network: LAN = `port1`–`port12` at 192.168.1.1 with DHCP server, WAN = `wan1` as DHCP client.
>   `mgmt` is a port of its own, not in `br-lan`, not configured.
> - Factory MAC address on each port.
> - Two temperature-regulated fans.
> - Internal 10G links between the NP and the switch: checked at startup, repaired automatically when lost.
> - STP on a bridge of switch ports (off by default).
> - `x1` and `x2` (10G SFP+): 10G link only, 1 000 pings without loss on each port at 64 and 1 472 bytes,
>   throughput not measured.
>
> **Not working / not supported:** `port13`–`port20`; **no hardware flow offload for the ports behind
> the switch** — their traffic passes through the CPU, so there is none either in the default
> configuration between LAN (`port1`–`port12`) and WAN (`wan1`); software flow offload works between
> routed ports and between the LAN bridge and the WAN port, in IPv4 and IPv6 (tested at a low rate).
> **Hardware flow offload works between `mgmt` and `dmz`**, the two ports wired directly to the SoC: IPv4 TCP
> and UDP, routed or with destination NAT. A flow with destination NAT *and* masquerading at the same time
> stays on the CPU. The IPv6 case has not been tested on this model.
>
> **`mgmt` silent after a start, seen once, worked around:** on 1 start out of 48, with earlier builds, `mgmt`
> showed its link up but passed no traffic in either direction until the next power cycle. What triggers it is
> not known. Switching off one side of the Ethernet PHY by hand gives the same symptoms, so the driver now
> checks that side each time `mgmt` or `dmz` is brought up, and switches it back on if needed (6 out of 6 in my
> tests). The kernel log then shows `SGMII side powered down … powered up`: if you see that line, please report
> it. If `mgmt` still does not answer after a start, power-cycle the unit.
>
> **Throughput:** 941 Mbit/s between LAN and `wan1` in IPv4, one or two clients (928 Mbit/s in IPv6), on the
> CPU; 941 Mbit/s between two switch ports of the LAN bridge, by the switch itself.
>
> **IPsec:** hardware offload on **`dmz` only** (903–906 Mbit/s). On `wan1` and every other switch port,
> tunnels run in software (about 500 to 900 Mbit/s, depending on how the work spreads over the cores):
> **leave `hw_offload` unset there**. On these ports, `hw_offload = packet` lets the traffic for the
> remote network **leave in clear text, with no message in the log**, when the tunnel's SA cannot be
> installed — see the [IPsec security warning](#ipsec-security-warning). Do not use `hw_offload = auto`
> on a network-processor port either: if the SA is refused there, the outbound traffic is lost.
>
> **Switch limits:** at most 128 VLAN sub-interfaces on the switch ports, with VID 1–4094; one bridge
> with VLAN filtering only, holding 384 VLANs shared (VID 1 included), with VIDs 1–3071. The switch ports
> and `x1`/`x2` accept an MTU of 1500 at most. Frames between two switch ports of one bridge are forwarded
> by the switch itself and are not seen by nftables `bridge` rules. Do not stack two 802.1Q devices on a
> switch port (`port1.10.20`): removing it can cut an existing `port1.20`. Beyond 128 VLAN sub-interfaces, the
> frames of the extra ones are dropped, whatever the message in the log says. When an internal 10G link
> has to be repaired, `mgmt` and `dmz` are interrupted briefly too (duration not measured).
>
> **Fans:** the default profile (`dyn`) is quieter than the fan curve set by the boot loader; the `default`
> profile leaves that curve untouched.
>
> **First access:** plug into `port1`–`port12` (LuCI and SSH at 192.168.1.1). `mgmt` has no address, serves no
> DHCP and belongs to no firewall zone, so nothing answers there until you configure it; if the switch ports
> do not work, the serial console is the only other way in.
>
> **Installation:** installed to the internal eMMC and updated with `sysupgrade`, configuration kept, on one
> unit. Switching back to the stock firmware with **[B]**, then to OpenWrt again, was tested on that unit.

---

## Quick start

The exact steps depend on the model: the boot loader menus and their keys differ between BIOS
versions. The procedure below is the common outline.

### Requirements

- A **serial console** cable for the CONSOLE port, set to **9600 8N1**.
- A **TFTP server** on a computer wired to the appliance.
- The **official firmware image (`.out`)** for your model, and a **backup of the configuration of the
  stock firmware**.
- A Linux build host for OpenWrt (see the
  [OpenWrt build system documentation](https://openwrt.org/docs/guide-developer/toolchain/install-buildsystem)).

### 1. Build the image

```sh
git clone https://github.com/Radeon24/fgtwrt.git
cd fgtwrt
# 60D, 90D: git checkout 59b1585d5e1 - 60E: git checkout 0b2480e6ba2 - others: stay on the branch
./scripts/feeds update -a
./scripts/feeds install -a
```

Then either use `make menuconfig`, or write the three target lines directly and expand them:

```sh
cat > .config <<'EOF'
CONFIG_TARGET_fortisoc=y
CONFIG_TARGET_fortisoc_fsoc4=y
CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fg-40f=y
EOF
make defconfig
make -j"$(nproc)"
```

| Model | Target System | Subtarget | Target Profile | `.config` last line |
|---|---|---|---|---|
| FortiGate 60D | `Fortinet FortiSOC` | `FortiSOC2` | `FortiGate 60D` | `CONFIG_TARGET_fortisoc_fsoc2_DEVICE_fortinet_fg-60d=y` |
| FortiGate 90D | `Fortinet FortiSOC` | `FortiSOC2` | `FortiGate 90D` | `CONFIG_TARGET_fortisoc_fsoc2_DEVICE_fortinet_fg-90d=y` |
| FortiGate 60E | `Fortinet FortiSOC` | `FortiSOC3` | `FortiGate 60E` | `CONFIG_TARGET_fortisoc_fsoc3_DEVICE_fortinet_fg-60e=y` |
| FortiGate 100D | `x86` | `Fortinet FortiGate (x86)` | `FortiGate 100D` | `CONFIG_TARGET_x86_fortigate_DEVICE_fortinet_fg-100d=y` |
| FortiGate 40F | `Fortinet FortiSOC` | `FortiSOC4` | `FortiGate 40F` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fg-40f=y` |
| FortiGate 40F-3G4G | `Fortinet FortiSOC` | `FortiSOC4` | `FortiGate 40F-3G4G` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fgt-40f-3g4g=y` |
| FortiWiFi 40F | `Fortinet FortiSOC` | `FortiSOC4` | `FortiWiFi 40F` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fwf-40f=y` |
| FortiWiFi 40F-3G4G | `Fortinet FortiSOC` | `FortiSOC4` | `FortiWiFi 40F-3G4G` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fwf-40f-3g4g=y` |
| FortiGate 80F | `Fortinet FortiSOC` | `FortiSOC4` | `FortiGate 80F` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fg-80f=y` |
| FortiGate 100F | `Fortinet FortiSOC` | `FortiSOC4` | `FortiGate 100F` | `CONFIG_TARGET_fortisoc_fsoc4_DEVICE_fortinet_fg-100f=y` |

The first two lines follow the table: `CONFIG_TARGET_fortisoc=y`, then `CONFIG_TARGET_fortisoc_fsoc2=y` (60D,
90D), `CONFIG_TARGET_fortisoc_fsoc3=y` (60E) or `CONFIG_TARGET_fortisoc_fsoc4=y` (40F family, 80F, 100F). For the
100D: `CONFIG_TARGET_x86=y`, then `CONFIG_TARGET_x86_fortigate=y`.

The device profile brings the drivers, the firewall (on SoC4: hardware flow offloading enabled by default), the
installer and the web interface; nothing else has to be selected. VPN packages are included too (WireGuard, plus
OpenVPN on SoC2 and SoC3, strongSwan on SoC4), except on the 100D: add them there with `make menuconfig`. For the
60D, 90D and 60E, check out the commit given in [Supported devices](#supported-devices) before building.

The feeds are not pinned: `feeds update -a` takes their current head. The pinned revisions (60D, 90D, 60E) have
not been built again with recent feeds.

The image is a single file,
`bin/targets/<target>/<subtarget>/openwrt-<target>-<subtarget>-<device>-initramfs-kernel.bin`
(for example `bin/targets/fortisoc/fsoc4/openwrt-fortisoc-fsoc4-fortinet_fg-40f-initramfs-kernel.bin` on
the 40F, `…-fortinet_fg-100f-…` on the 100F, `bin/targets/x86/fortigate/openwrt-x86-fortigate-fortinet_fg-100d-initramfs-kernel.bin`
on the 100D). This **single file** is used for both steps below: the TFTP boot to RAM and the
installation with `sysupgrade`.

### 2. Boot OpenWrt from RAM (test, nothing written)

1. Put the image on your TFTP server.
2. Connect the serial console, power the appliance on and interrupt the boot to enter the boot loader
   menu.
3. Set the TFTP server address, the local address and the image file name, then start the image boot.
   The menu keys differ between boot loader versions. TFTP port: `wan` on the 40F family, `wan2` on the 80F
   (factory setting), `mgmt` on the 100D and the 100F.
4. OpenWrt boots from RAM with the default network: LAN (the internal ports, bridged) at
   `192.168.1.1` with a DHCP server, WAN (`wan1`, or `wan` on the 40F family) as DHCP client. Log in
   with `ssh root@192.168.1.1` or the web interface at `http://192.168.1.1`.

Everything runs in RAM: **nothing is written to the appliance** (on a unit where OpenWrt was never
installed), and all changes are lost at the next reboot. This is the recommended way to check that
your unit works before installing.

### 3. Install with `sysupgrade` (persistent)

From OpenWrt running in RAM, copy the **same image** to the appliance and run `sysupgrade -n`:

```sh
scp -O <image>.bin root@192.168.1.1:/tmp/
ssh root@192.168.1.1 sysupgrade -n /tmp/<image>.bin
```

The image goes into the OpenWrt firmware slot, which becomes the default boot; the rest of the slot
becomes persistent storage (overlay). The stock firmware stays in its other slot, and the **[B]** key
of the boot loader menu switches between slots at any time. The installer refuses to write anything
unless the boot disk, the boot sector and the target slot match what it expects.

**Before installing, check which partition the stock firmware runs from**, and switch with **[B]** if needed:

| Model | OpenWrt overwrites | The stock firmware must run from |
|---|---|---|
| FortiGate 60D | partition 1 | partition 2 |
| All the others | partition 2 | partition 1 |

Once OpenWrt is installed, do not boot
an image from RAM any more: it would mount and change the installed persistent storage.

### 4. Update

Run `sysupgrade` again from the installed OpenWrt, with a newer image built the same way:
`sysupgrade -n <image>` starts from a clean configuration; `sysupgrade <image>` keeps the
configuration.

### 5. Go back to the stock firmware

Choose **[B]** in the boot loader menu to switch the default boot back to the stock firmware slot
(OpenWrt and its persistent storage stay in theirs; **[B]** again brings OpenWrt back). If the stock
slot was overwritten, reinstall the official `.out` image with the Fortinet procedure for your model.

---

## Known limitations

### IPsec security warning

- **Fixed in this release (SoC4: 40F family, 80F, 100F):** a connection that is already open and
  offloaded when an IPsec tunnel comes up, or when its policy is added, no longer stays outside the
  tunnel in clear text — measured in hardware offload, software offload and no offload, IPv4 and IPv6,
  including a WAN on a VLAN. **Previous releases were affected**: on those, either update, or turn
  flow offloading off on an appliance that terminates IPsec tunnels, software and hardware, at the cost
  of routing throughput:

  ```sh
  uci set firewall.@defaults[0].flow_offloading='0'
  uci set firewall.@defaults[0].flow_offloading_hw='0'
  uci commit firewall
  service firewall restart
  ```

  Clearing the connection tracking table is not enough for IPv6 on the affected versions.
- **Other devices (60D, 60E, 90D, 100D):** flow offloading is **off by default** there, so the default
  configuration is not concerned. If you turned it on, the flow table code has the same weakness, from
  reading the code; it was **not measured** on them and is **not fixed** in this release: use the
  workaround above if the appliance terminates IPsec tunnels.
- **When a tunnel goes down, its traffic leaves in clear text, unless you block it.** strongSwan removes the
  IPsec policies together with the child SA: until the tunnel is back, traffic for the remote network follows
  the normal route. Measured on the 40F with `hw_offload = packet`: about 5 seconds in clear text each time
  the new SA is refused at a rekey, and about 0.1 second after a `swanctl --terminate` that the peer repairs at
  once; longer if the peer does not bring the tunnel back. To prevent it, add a drop child to the same
  connection, with the same selectors as the tunnel child (no clear-text frame in the same tests):

  ```
  children {
    net {                          # your tunnel
      local_ts = 192.168.1.0/24
      remote_ts = 192.168.2.0/24
      # ...
    }
    net-block {
      local_ts = 192.168.1.0/24    # same as the tunnel child
      remote_ts = 192.168.2.0/24
      mode = drop
      start_action = trap
    }
  }
  ```

  Or, in `/etc/config/ipsec`, a `shunt` section (tested once on the 40F, low traffic: no clear-text frame when the
  tunnel went down). `enabled` must be set, and the section is ignored if the file still has an unnamed
  `config ipsec` section (old syntax):

  ```
  config shunt 'net_block'
    option enabled '1'
    option mode 'drop'
    list local_ts '192.168.1.0/24'
    list remote_ts '192.168.2.0/24'
  ```

  Check it with `swanctl --list-pols`: the drop policy (`net-block` or `net_block`) must be listed as
  `DROP` (`ip xfrm policy` shows it only while the tunnel is down). After `swanctl --unload-conn` +
  `--load-conns` without a restart of the daemon, it may be missing: restart the service
  (`/etc/init.d/swanctl restart`).

  **The drop child does not protect you while the service is stopped:** `/etc/init.d/swanctl stop` removes it with
  the tunnel, and the traffic for the remote network then leaves in clear text (measured on the 40F). Before you
  stop the service, block that traffic with a firewall rule or take the WAN port down.
- **`hw_offload = packet` can let traffic out in clear text (SoC4).** The rules:

  1. Leave `hw_offload` **unset** (software, the default) in the cases the NP6XLite refuses: AES-CTR (rfc3686),
     HMAC-SHA-256-96, **every tunnel between IPv6 endpoints** and, on the 100F, `wan1` and every port behind
     the switch.
  2. **Never use `hw_offload = auto`** on a network-processor port: when the SA is refused, it falls back to
     software but the outbound policy stays in packet mode, and all outbound traffic is lost (measured in both
     roles).
  3. With `packet`, always add the drop child described above.

  Why: with packet offload, a refused SA is not installed and the kernel does not fall back to software. The
  tunnel fails without a message in the log of the appliance (the peer gets `NO_PROPOSAL_CHOSEN`), no policy
  is installed, and the traffic for the remote network is sent in clear text (measured, appliance as initiator
  and as responder).
- **With `hw_offload = packet`, a port that goes down and comes back can let the traffic of its tunnels out in
  clear text (every model that offloads IPsec).** When the port goes down (cable unplugged, `ip link set <port>
  down`), Linux deletes the offloaded security associations and the offloaded policies, and does not tell
  strongSwan, which still lists the tunnel as up. Once the port is back, traffic for the remote network can leave
  in clear text until the tunnel is set up again. I measured it on the 100F with manually keyed associations (about
  1.3 seconds, 20,569 packets); I did not measure how long it lasts with strongSwan. The kernel code is the same on
  the other models.

  **What to do:** leave `hw_offload` unset (software, the default) on your tunnels. Software IPsec policies are not
  deleted when a port goes down. The drop child above may also cover this case, but I did not test it.

  I have a fix that keeps the policies, so that the traffic is held instead of being sent in clear text. It is
  **not in the current release**; I plan it for the next one.
- **With `hw_offload = packet`, inbound packets are not protected against replay (SoC4: 40F family, 80F, 100F).**
  The network processor accepts an ESP packet it has already received, and `replay_window` has no effect. Someone
  who can capture the tunnel traffic can send the same packets again; they cannot read or change them. I measured
  it on the 100F with AES-128-CBC and SHA-1; the driver code is the same on the other models. Forged packets were
  rejected in the same test.

  **What to do:** leave `hw_offload` unset (software, the default). Software IPsec rejected the replayed packets in
  the same test. I am working on a fix for the next release.
- **Address translation and IPsec (standard Linux/firewall4 behaviour, not specific to a model or to
  offload; measured on the 40F):** with a masquerade on the `wan` zone and a tunnel covering the LAN, traffic from the LAN to
  the remote network is translated and **leaves in clear text** — for new connections too — unless a
  translation exemption is set, e.g. an fw4 rule `rt ipsec exists return` placed before the `wan` zone
  translation. With the exemption, new connections enter the tunnel, but **a connection already
  translated before the tunnel came up stays in clear text until it ends**: after bringing a tunnel up,
  restart those sessions, or flush the
  connection tracking table (`echo f > /proc/net/nf_conntrack`; it cuts every open connection).
- **MOBIKE / peer address change (SoC4, `hw_offload = packet`):** when the peer changes address or port
  (MOBIKE), the re-added SA carries its anti-replay state and is refused by the NP; strongSwan ignores
  the failure, so the tunnel is announced up without an SA until the next renewal. The resulting outage
  duration was not measured; no clear-text traffic is expected on this path.

- **Offload while a tunnel is configured (SoC4):** as soon as one IPsec policy exists, IPv6 connections and
  connections with destination NAT (port forwarding) are no longer offloaded to the network processor, even
  outside the tunnel: the CPU forwards them (about 740 to 941 Mbit/s measured on the 40F for one TCP connection with
  port forwarding). Other IPv4 connections outside the tunnel stay offloaded (941 Mbit/s, tunnel up).
- **IPv6 and IPsec hardware offload (SoC4):** keep `hw_offload = no` on every tunnel that carries IPv6. With
  `hw_offload = packet`, IPv6 carried by a tunnel between IPv4 endpoints is dropped in both directions (measured
  with traffic to and from the appliance itself), and an offloaded policy with IPv6 selectors also drops all
  other IPv6 received on the WAN port, neighbour discovery included. No clear-text packet was seen on the WAN
  port in these tests.
- **Cost of an IPsec policy change with very many connections (SoC4):** every added or removed policy makes the
  driver check all offloaded connections again. With 500,000 connections (one million flows), one CPU core is
  busy for 8 to 12 seconds; traffic was not interrupted and the latency did not change.
- **Delay before a new IPsec policy applies to offloaded connections (SoC4):** connections that were offloaded
  before the policy was added keep going out in clear text until the driver removes them from the network
  processor. With an almost full table (980,000 flows, 40F): about 0.5 second for one policy, about 1.3 seconds
  for the last connections of a strongSwan tunnel (several policies), up to 2.5 seconds when 10 tunnels are
  loaded at once, about 5 seconds for a policy that covers every connection. With few connections the change is
  immediate. If this matters to you, load the tunnels before opening the traffic.
- **`lf_mode` and IPsec (SoC4):** leave `lf_mode` at 0 (the default) on an appliance that terminates several IPsec
  tunnels. With `lf_mode` 1 or 2, forwarded connections entering a tunnel can be offloaded, and reading the code
  shows a case where such a connection could later be encrypted with the key of **another tunnel** and sent to its
  peer, if the network processor misses a deletion. Never observed in my tests; a fix is planned for the next
  release.

### Limitations by device

- **60D / 90D:** at most 4096 connections are offloaded to the NP4Lite at a time (8192 flow entries);
  IPv6 is never offloaded (CPU only, about 350 / 290 Mbit/s).
- **60D / 90D, switch ports under saturation:** when offloaded WAN→switch traffic saturates the single
  1 Gbit/s NP–switch link, frames sent by the CPU to the switch ports are dropped (31–54 % in my tests,
  including ping, ARP and LACPDUs). Workaround: `echo oneway > /sys/module/fortinet_np4lite/parameters/switch_offload`.
- **60E:** IPsec offload is outbound only (about 727 Mbit/s); inbound ESP is decrypted in software.
  NAT66 offloads only flows with one translated address. Offloaded UDP flows showed rare freezes on my
  test unit; `echo 0 > /sys/module/fortinet_np6lite/parameters/ft_udp` keeps UDP on the CPU.
- **Crypto engines of SoC3, SoC4 (CP9XLite) and CP8 (100D) have no driver:** software crypto only.
- **100F:** see [its section](#fortigate-100f) for the switch limits, the absence of hardware flow
  offload behind the switch, the IPsec offload restricted to `dmz`, and the workaround for a silent `mgmt`.
- **PPPoE (SoC4):** the images do not include PPP, so a PPPoE WAN cannot be configured; planned for the next
  release.
- **SoC4 NP ports in a bridge and nftables:** a bridge that holds two or more ports of the NP, such as the
  default `br-lan` of the 40F, is switched by the NP itself. Rules of the nftables `bridge` family (and
  ebtables) do not see the frames switched between its ports, nor the frames these ports receive for the
  appliance. The normal firewall (`inet` rules, zones on the bridge) is not affected. To filter one port
  separately, take it out of the bridge and give it its own interface and zone.
- **SoC4, bonds (a limit of the driver, not of the chip):** traffic routed between two VLANs of the same bond (for
  example WAN on `bond0.10` and LAN on `bond0.20`) is not offloaded: the CPU forwards it. A bond that is a port of a
  bridge switched by the NP is offloaded only while that bridge has no VLANs (no VLAN filtering); with VLANs, the
  flows through that bond stay on the CPU. When a port leaves a bond, the connections already open through it are
  not offloaded again: they go on through the CPU. On the 100F this concerns any bond of `mgmt` and `dmz`.
- **SoC4, bond without LACP:** when you take one port down on the appliance itself (`ip link set … down`), its
  Ethernet link stays up, so the switch keeps sending frames to it: that part of the traffic is lost until the
  port is up again (about 16 seconds in my test on the 100F, where the port was down for 15). Use 802.3ad (LACP)
  if you can. A link that goes down by itself (cable, switch port) is seen by the bond: 0.3 to 0.4 seconds, measured
  with LACP only.
- **SoC4, key renewal of an offloaded IPsec tunnel:** each renewal can lose a short burst of packets. Measured on
  the 40F with a continuous stream of 64-byte UDP packets in the tunnel: about 190 to 830 packets per renewal.
  The previous release does the same.
- **DHCP client of the WAN under incoming traffic:** if traffic keeps arriving on the WAN port while the appliance
  asks for its address (after a reboot or a link loss, for example), the DHCP client can miss the answers. Measured on the
  100F: 1 second without traffic, 10 to 36 seconds at 50 Mbit/s, 33 to 37 seconds at 500 Mbit/s. The client
  (`udhcpc`) is common to all models; the others were not measured. A static address is not affected.
- **SoC4 NP:** under a very heavy load towards the appliance itself (beyond about 131 000 concurrent
  sessions), 27–33 % of the frames from the NP to the CPU are lost; forwarded and offloaded traffic is
  not affected.
- **SoC4, CPU traffic to a port saturated by offloaded traffic:** when offloaded connections and traffic sent by
  the CPU together exceed the speed of a port, the offloaded connections take nearly all of it and many frames from
  the CPU are lost. This concerns the traffic of the appliance itself (SSH, LuCI, ping) and the forwarded connections
  that are not offloaded. Measured on the 100F with about 940 Mbit/s of offloaded traffic leaving a 1 Gbit/s port:
  21 to 34 % of the pings lost, only a small part of the port left for a TCP connection forwarded by the CPU, and 3 to 6
  new connections out of 20 that failed or took more than one second. One offloaded connection alone at 937 Mbit/s
  caused no loss. The 40F shows the same problem, and so does the previous release. It is not fixed in this release.
  The driver has experimental settings: `txd_prio_mbps` (off by default) gives the frames of the CPU priority on
  each NP port up to that rate (on the 100F, all the switch ports share the one NP port that feeds the switch), and
  `qx_limit_lan` sets the depth of the CPU queue of the lan ports (0x10 by default, as before). They are not a fix: with the
  priority alone, on the 40F the ping losses disappear, but the delays grow to between 0.2 and more than one
  second, and SSH becomes slow even through a port that is not saturated. With a deeper queue as well
  (`qx_limit_lan` 0x20, and the module option `pdq_host_th=28`), the CPU traffic keeps its share of the port, but
  some decrypted IPsec flows forwarded to a lan port lose about a quarter of their rate (532 to 548 Mbit/s instead
  of 718 to 765 on the 40F); with `qx_limit_lan` 0x20 alone, the priority no longer protects the CPU traffic. On a port
  linked at 100 Mbit/s, a priority of 100 Mbit/s takes the whole line: the offloaded connections are left with
  less than 1 Mbit/s.
- **SoC4, IPsec decryption spread over the cores (`rx_dec_spread`, 2 by default):** the decrypted frames of a tunnel
  are handed to another core than the one that receives them, and than the one that receives the clear frames of the
  same connection. Measured on the 40F with 16 connections through one tunnel: the 5 whose decryption shared a core
  with their receive work went from 615 to 665 Mbit/s to about 903 Mbit/s (+36 to +47 %), the others were unchanged.
  When two ports both carry tunnels and the decryption and receive work of both falls on the same core anyway,
  throughput is 3 to 5 % lower; with very small UDP packets in both directions, the CPU load is about 13 % higher.
  `echo 0 > /sys/module/fortinet_np6xlite/parameters/rx_dec_spread` turns it off (1 keeps only the first rule).
- **100D:** the switch options (`qos`, `ptp`, `llproto`, `mdb`, `mirror`, `lag`, `cmic`) are off by
  default and mostly test-grade; `cmic=2` is a test-only path — nothing it receives reaches the network
  stack; a refused option value leaves no network access (serial console only). EAPOL / 802.1X is not
  demonstrated.
- **FortiWiFi 40F-3G4G:** its boot loader verifies image signatures at its factory security level and refuses
  unsigned images: lower the verification level to 1 in the boot loader setup first.
- **60C:** no OpenWrt image yet.
- Installing overwrites one firmware slot of the internal boot disk; keep an official `.out` image and a
  configuration backup at hand (see the caution above).

---

## Contributing

Feedback is very welcome:

- **Report problems and suggestions** in the [GitHub issues](https://github.com/Radeon24/fgtwrt/issues),
  including the model, the image version, the serial console log and the output of `logread` and
  `dmesg`. Never post serial numbers, MAC addresses or real configurations in public issues.
- **Other FortiGate models** built on SoC1, SoC2, SoC3 or SoC4, or on x86, are good candidates: open an
  issue with the model name and boot log.

The per-model detail (hardware topologies, test setups, complete feature and limitation lists) lives in
the [wiki](https://github.com/Radeon24/fgtwrt/wiki).

## License and credits

fgtWRT is based on [OpenWrt](https://openwrt.org), and is distributed under the same terms: GPL-2.0 for
the OpenWrt build system and for the code added by this project, unless a file states otherwise. The
fgtWRT logos in `docs/` are licensed under CC BY-SA 4.0.

The Broadcom BCM5334x switch driver is based on the work of
[Evil2000](https://github.com/Evil2000) on the FortiGate 100E.

Many thanks to the OpenWrt and Linux kernel communities, whose work this project builds on.
