#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# FortiSOC4: packet steering of OpenWrt, then the receive CPU mask of the
# ports of the NP6XLite.
#
# Every port is a netdev of the same device, so the generic script gives
# them all the same single CPU. When the driver serves more than one host
# receive queue (parameter rx_nq as served: one queue per CPU, the NP
# spreading the host traffic over them per flow), that CPU takes again
# every frame the other queues received: on the FortiGate 80F (8 queues)
# it saturated CPU 0 and held multi-flow routing below the line rate in
# our measurements. The receive CPU mask of every NP port is then set to
# all the online CPUs: the frames are spread again over every core by the
# flow hash of the kernel, the same for both directions of a connection,
# which keeps a connection on one core. In our measurements, the line rate
# was reached as with the mask cleared (each frame processed on the CPU of
# its queue, the NP putting the two directions of a connection on two
# queues), with more new connections per second (FortiGate 80F, eight cores;
# FortiGate 40F and its variants, four usable cores: measured better than a
# single CPU).
#
# The ports listed in network.globals.np_rps_ports get
# network.globals.np_rps_cpus (hexadecimal mask) in place of that, with
# one queue or several (0: processing on the CPU of the queue). Called by
# /etc/init.d/packet_steering with the value of packet_steering in place
# of the generic script: run that script first, unchanged, then the NP
# ports, unless packet steering is off (0). Switch at run time:
#   uci set network.globals.np_rps_cpus=0
#   uci set network.globals.np_rps_ports='wan lan1'
#   /etc/init.d/packet_steering reload
# (uci commit network to keep it); an empty np_rps_cpus or np_rps_ports
# leaves the listed ports as the other NP ports.

flows="$(uci -q get "network.@globals[0].steering_flows")"
if [ "${flows:-0}" -gt 0 ]; then
	/usr/libexec/network/packet-steering.uc -l "$flows" "$1"
else
	/usr/libexec/network/packet-steering.uc "$1"
fi
[ "$1" = 0 ] && exit 0

mask="$(uci -q get "network.@globals[0].np_rps_cpus")"
ports="$(uci -q get "network.@globals[0].np_rps_ports")"
case "$mask" in
*[!0-9a-fA-F,]*) logger -t packet-steering "np_rps_cpus $mask: not a CPU mask, ignored"; mask= ;;
esac
[ -n "$mask" ] || ports=

set_rps() {	# <port> <mask>
	for q in /sys/class/net/"$1"/queues/rx-*/rps_cpus; do
		[ -e "$q" ] || continue
		echo "$2" > "$q" ||
			logger -t packet-steering "$1: rps_cpus $2 refused"
	done
}

# host receive queues served by the NP driver (1 when it is not loaded)
nq="$(cat /sys/module/fortinet_np6xlite/parameters/rx_nq 2>/dev/null)"
case "$nq" in
''|*[!0-9]*) nq=1 ;;
esac

# mask of the online CPUs (empty when unreadable)
online_mask() {
	local m=0 r a b
	for r in $(tr ',' ' ' < /sys/devices/system/cpu/online 2>/dev/null); do
		a="${r%-*}"; b="${r#*-}"
		case "$a" in ''|*[!0-9]*) return ;; esac
		case "$b" in ''|*[!0-9]*) return ;; esac
		while [ "$a" -le "$b" ]; do
			m=$((m | (1 << a))); a=$((a + 1))
		done
	done
	[ "$m" = 0 ] || printf '%x\n' "$m"
}

if [ "$nq" -gt 1 ]; then
	all="$(online_mask)"
	[ -n "$all" ] || {
		logger -t packet-steering "online CPUs unreadable: NP ports at 0"
		all=0
	}
	for dev in /sys/class/net/*; do
		drv="$(readlink "$dev/device/driver" 2>/dev/null)"
		[ "${drv##*/}" = fortinet-np6xlite ] || continue
		port="${dev##*/}"
		case " $ports " in
		*" $port "*) ;;
		*) set_rps "$port" "$all" ;;
		esac
	done
fi

for port in $ports; do
	set_rps "$port" "$mask"
done
exit 0
