<!-- SPDX-License-Identifier: GPL-2.0-only -->
# fgtwrt packages

`fgtwrt-base` finds the FortiGate model, describes what it can do
(`/usr/share/fgtwrt/models/<model>.json`) and applies `/etc/config/fgtwrt`
through the `fgtwrt` service. `luci-app-fgtwrt` adds System → fgtWRT to
LuCI: an overview, and the fan and USB management port pages on the
models that have them. Both are in the image of every published FortiGate
profile (60D, 90D, 60E, the FortiSOC4 boards: 40F and its variants, 80F;
the 100D profile when its subtarget is merged).

As on any OpenWrt, root has no password on a fresh image: set one at the
first login (`passwd`, or System → Administration), before the appliance
is connected to anything else. A LuCI account given the ACL of
`luci-app-fgtwrt` can change the driver parameters of the catalogs within
their bounds (the watchdog action, the credit of the random number
generator, the clock writes, test switches of the Expert tab): give it to
administrators only.

## Fan (FortiGate 100D)

The boot firmware of the 100D drives the CPU fan by a three-point table
of its W83627DHG-P (SmartFan III+, board sensor SYSTIN): 45/50/60 C to
PWM 63/102/255. Manual and cruise settings have no effect while the fan
is routed to that table, so the 100D uses the `smartfan` strategy: a
profile rewrites the table once (`pwm2_auto_point[1-3]_temp/_pwm`), and
the chip keeps regulating by itself, even if the service stops.

Profiles: `default` (firmware table, nothing is written), `quiet`
(45:16 50:102 60:255), `medium` (45:128 50:128 60:255) and `full`
(255 everywhere). Above the last point the fan runs at full speed. The
firmware table is put back on stop, on reload and on error; a reboot
also restores it. Writing the table needs the `w83627ehf` driver with
SmartFan III+ support and its `sf3p_write` parameter; without it the
table is only shown and the profiles fail, the firmware table staying.
The chip computes its output again when its input temperature changes,
not when the table is written: after a write, below T1, `fgtwrt-fan`
switches the source of the table to the other sensor and back (10 s at
most) so that a profile applies at once; at or above T1, or when the
output does not follow, it logs that the table applies at the next
temperature change. On the `x86/fortigate` subtarget, the package
`kmod-hwmon-w83627ehf` sets the parameter
(`/etc/modules.d/hwmon-w83627ehf`: `w83627ehf sf3p_write=1`); loading the
driver writes nothing, and the `default` profile still leaves the firmware
table untouched.

There is no critical temperature guard on the 100D (no `critical` in its
capabilities): its temperature sensors read too low until they are
calibrated, and a guard on such readings would only look safe. Once the
CPU sensor is calibrated, the threshold goes into `fan.critical` of
`fg100d.json`.

### User defined table (`custom` profile)

`fgtwrt.fan.profile=custom` writes three points of the user (`list point
'T:P'`, true degrees C) to the table: on the board sensor (`source
systin`, last point at most 60 C) or on the CPU sensor (`source cputin`,
last point at most 80 C true). On both, the first duty cycle is at least
16 (lowest duty cycle measured to keep the fan turning; below, it may
stall) and the last one is 255 (`fgtwrt-fan -B` refuses a bound below
16); the service checks these bounds and keeps the firmware table on any
refusal. Without points,
the defaults of the capabilities apply.

The CPU sensor CPUTIN reads too low. It is used through a software
calibration, per board, in the section `fgtwrt.cputin` (`gain`,
`offset`, `calibrated`): true = gain x read + offset. The points are
converted to read degrees, rounded down, before they are written to the
chip; the chip itself compares read values. The calibration is set from
the command line only (LuCI shows it): the first boot adds the
provisional values of the capabilities (gain 1, offset 22.5 C,
`calibrated 0`), chosen so that the fan speeds up earlier rather than
later. `fgtwrt-fan -K "GAIN OFFSET" -Q DEGREES` prints the read value of
a point, `-q MILLIDEGREES` the true value of a reading. The table is
refused when `temp2_offset` of the driver is not 0 (no double
correction).

With the CPU sensor, the chip no longer watches the board sensor: the
service then runs a guard (procd instance `guard`, every 10 s, nothing
written while all is well) that sets the duty cycles to 255 when SYSTIN
reaches `guard_systin` (55 C by default, 20-60, never `off` with this
source), when the fan runs below 1000 RPM on two readings in a row or
when a reading fails, and puts the user duty cycles back below the
threshold minus 5 C. Its state is in `/var/run/fgtwrt/guard-pwm2`.
At low duty cycles the fan count of the chip saturates: the driver then
reads 0 (as for a stopped fan) and doubles `fan2_div` (never lowered
afterwards). A 0 read with `fan2_div` at 8 or less is read again 2 s
later (at most 3 times) before it counts as a low reading.

### CPUTIN sensing mode (diagnostics)

The driver shows `temp2_current_mode` (bank 0 register 0x5e bit 2: 1
current mode, 0 as set by 0x5d), read only. Loaded with
`cputin_mode_write=1`, it can be written, for a diagnostic comparison of
both modes only: never in the configuration of a board. The boot firmware
sets it again at the next reset.

## USB management port (60D, 90D, 100D)

`fgtwrt.usb.mode`:

- `off` (default): no gadget;
- `console`: serial gadget (`usbgadget-acm`), login on `/dev/ttyGS0`;
- `network`: network gadget (`usbgadget-ncm`), device `usb0` in the
  static interface `usb` (192.168.2.1/24 by default), apart from `lan`,
  with its own firewall zone `usb` (input accepted, no forwarding) and a
  DHCP server. The interface is named `usb`, not `mgmt`, because some
  models already have an Ethernet port named mgmt. The service creates
  the interface, the zone and the DHCP server when this mode is chosen,
  and removes them when another mode is chosen (`fgtwrt.usb.managed`
  marks them as its own; an interface `usb` made by hand is left alone).
  In the other modes nothing accepts input on `usb0`, which is also the
  name the kernel gives to a USB network adapter (phone tethering, LTE
  stick) plugged into the host port.

The service writes the section `fgtwrt` of `/etc/config/usbgadget` when
the mode changes. The modes need the preset package of the mode and a
kernel with the gadget support of the board (FOTG210 device side on the
60D and 90D, NET2282 on the 100D); without them the page says what is
missing and the service logs it. The 60E has no device controller: no
USB management setting.

## LEDs

The HA LED of the 60D and 60E (green and orange halves), the second
bicolour LED of the 60C (ALARM or HA, not established) and the STATUS,
HA and ALARM LEDs of the 100D are listed in System → LED Configuration,
without a trigger, off but for STATUS green on the 100D (on once the
system is up). On the 100D they need kmod-leds-fg100d, loaded at boot. No
GPIO line is known for: ALARM on the 60D, HA and ALARM on the 90D
(`leds_missing` in the capabilities). The 60E has no ALARM LED.

## Network processor offload

The overview shows the offload parameters of the network processor
driver (`/sys/module/<driver>/parameters/`), read only. LuCI never sets
them.

## Wireless (FortiWiFi 40F and 40F-3G4G)

The radio (QCA9984, `radio0`) starts with no access point: the default
wireless configuration has no SSID nor key and leaves its interface
disabled. The image sets no regulatory country: the radio follows the
one of its board data. Set the country of use before enabling the radio,
then give the interface an SSID, an encryption and a key and enable it
(LuCI: Network → Wireless, or):

    fwf40f-wifi-country FR        # the country of use, ISO 3166-1 alpha-2
    uci set wireless.default_radio0.ssid='<ssid>'
    uci set wireless.default_radio0.encryption='sae-mixed'
    uci set wireless.default_radio0.key='<passphrase>'
    uci set wireless.default_radio0.disabled='0'
    uci commit wireless
    wifi reload

`fwf40f-wifi-country` sets the country of the radios already configured
and the one a radio configured later gets (its driver binds
asynchronously at boot); `uci set wireless.radio0.country=<CC>` does the
former only. Lines 10 and 12 of the GPIO block, likely the WiFi and
3G/4G LEDs, are exported as `/sys/class/gpio/led-line10` and
`led-line12`, left high as the boot loader leaves them, until their
mapping is established.

## Driver parameters

`/usr/share/fgtwrt/params/<section>.json` lists the parameters of one
kernel module (FortiSOC4: `np6xlite`, `hpe`, `watchdog`, `rtc`, `rng`,
`usb_host`, `pcie`, `i2c`): type, default of the image, bounds, level
(`basic`, or `expert` for diagnostic and test parameters) and how a value
applies. The options of section `<section>` of `/etc/config/fgtwrt`
override the defaults; an absent section or option changes nothing.

    uci set fgtwrt.np6xlite=params
    uci set fgtwrt.np6xlite.ft_mtu_max=1500
    uci commit fgtwrt
    /etc/init.d/fgtwrt reload        # or Save & Apply in LuCI
    /usr/libexec/fgtwrt-params status

- `live`: the driver reads the value at each use; written to
  `/sys/module/<module>/parameters/<name>` at start and reload (only when
  it differs), and put back to the default when the option is removed.
- `load`: taken when the module loads; the value goes to a block of
  `/etc/modules.conf` (kmodloader) and applies at the next boot. LuCI
  marks it "restart required" until then. `live` values are in the block
  too, so that they hold from the load of the module.
- `devlink`: a parameter or a trap policer of the devlink instance of
  the device the module drives (section `hpe`: `hpe_shaper` and the
  thresholds of the 12 packet types of the host protection engine of the
  NP6XLite, `hpe_<type>_rate`, packets/s), set with the `devlink` tool at
  start and reload (only when it differs) and put back to the default
  when the option is removed; the driver forgets them at boot, the
  service sets them again. The section is ignored without the `devlink`
  tool or the instance. A board whose driver keeps the engine read only
  refuses the writes (logged).
- `boot` (module loaded before the configuration is mounted), `image`
  (option set by `/etc/modules.d` of the image, which comes after
  `/etc/modules.conf`) and `cmdline` (driver built into the kernel): shown,
  not settable.

The default of a parameter of a driver built into the kernel is the
value the kernel command line gives it (`<module>.<name>=`), if any: on
FortiSOC4, `rtc.allow_write` (Expert tab) defaults to on, as the command
line of the image sets it; setting it to 0 stops the writes to the
battery-backed clock at once, removing the option turns them on again.

A value out of the bounds of the catalog is ignored and logged
(`logread -e fgtwrt`); a section whose module is not loaded is ignored.
`/etc/modules.conf` is a configuration file of ubox: `sysupgrade` keeps
it with the block. In failsafe mode the overlay is not mounted, so the
modules load with the defaults of the image. A new driver adds its
catalog; nothing else changes.
