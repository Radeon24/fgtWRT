.. SPDX-License-Identifier: GPL-2.0-only

===================================
fortinet-np6xlite devlink support
===================================

The NP6XLite driver (FortiSOC4: FortiGate 40F, 80F, FortiWiFi 40F) registers
one devlink instance on its platform device, when the kernel has
``CONFIG_NET_DEVLINK``. It shows the host protection engine (HPE) and the
fp-anomaly checks of the network processor. Creating or removing the
instance writes nothing to the hardware.

On the 40F board (FortiWiFi 40F included) the driver programs the HPE at
probe, before the instance is created (module parameter ``hpe_init``,
default on): queue map, HPE tables cleared, the thresholds of the 12 packet
types at their default values, credit and time reference; the shaper itself
is left off, so no packet is dropped by the HPE until ``hpe_shaper`` is set.
Without that initialisation (other board, ``hpe_init=0``, a write refused
or not read back at probe) the HPE is shown read only.

Parameters
==========

.. list-table::
   :widths: 10 10 80

   * - Name
     - Mode
     - Description
   * - ``hpe_shaper``
     - runtime
     - Boolean: true when the HPE shaper is on (``shp_ctrl`` bit 0 read
       from the hardware and the driver's own "HPE on" state, which no
       register holds); default false. ``true`` turns the shaper on
       (shaper and time reference enables, rate tables, host queue words,
       then the driver's state last); ``false`` turns it off again
       (fail-open). A failed step turns
       it off and returns the error; a register that does not read back
       the value written is logged (``hpe: reg ... wrote ... read ...``)
       and shown, with the enable words and the driver's state, in
       debugfs ``np6xlite/hpe``
       (read only). Without the probe initialisation:
       ``true`` refused, ``false`` accepted while it is off.

Driver-specific traps
=====================

.. list-table::
   :widths: 25 10 65

   * - Name
     - Type
     - Description
   * - ``hpe_tcpsyn``, ``hpe_tcpsyn_ack``, ``hpe_tcpfin_rst``,
       ``hpe_tcp_others``, ``hpe_udp``, ``hpe_icmp``, ``hpe_sctp``,
       ``hpe_esp``, ``hpe_ip_frag``, ``hpe_ip_others``, ``hpe_arp``,
       ``hpe_l2_others``
     - ``control``
     - Packets of this HPE type sent to the host. Each one is alone in the
       group of the same name, bound to its policer. Action fixed (trap).
   * - ``fpa_<word>_b<nn>``, word ``l3v4``, ``l3v6`` or ``l4``, nn 00..15
     - ``drop``
     - fp-anomaly check ``nn`` of the word ``l3v4aps_ctrl``,
       ``l3v6aps_ctrl`` or ``l4aps_ctrl``: only the checks that are on at
       probe are registered. Action ``drop`` or ``trap`` (trap to the host)
       sets bit 16 + nn of the word; the check itself is never turned on or
       off. Known so far: bit 1 of ``l3v4`` = ipv4-proto-err (off after the
       init sequence, so not registered), ``fpa_l3v6_b06`` = ipv6-optjumbo,
       bit 0 of ``l4`` = tcp-syn-fin (off after the init sequence, so not
       registered). Group ``fp_anomaly``, no policer.

Trap statistics are not reported per packet (the receive path does not
know which check or type sent a packet to the host).

Policers
========

Policers 1 to 12 belong to the HPE types in the order above. Rate = the
threshold of the type in packets/s (default 600 000 for the TCP and UDP
types, ARP and other layer 2, 200 000 for the others), settable from
1 000 to 1 000 000 000 with ``devlink trap policer set``; the thresholds table is written for that type
and read back (a failed write puts the previous rate back). Burst = the
extra allowance of the type, fixed: 200 000 for the TCP and UDP types
(``pri-type-max``), 0 for the others. The hardware stores a rate in a
floating format with a 6-bit mantissa, rounded down (10 000 becomes 9 984).
The HPE applies a threshold to each of its host queues, one per CPU: 4 on
the 40F, 8 on the 80F. By default the rate is the total: each queue gets
its share (on the 40F, 1 000 becomes 248 per queue, 992 in total), so at
most the rate reaches the host. The module parameter ``hpe_per_ring=1``
gives the meaning of the stock firmware back (the rate on each queue, up
to 4 or 8 times the rate in total); it is taken at
the next ``devlink trap policer set`` (the same rate set again is
rewritten when the meaning changed). The burst stays per queue.
Without the probe initialisation the policers are fixed. Policer 13 is ``pri-type-max`` (200 000); its drop counter
is the HPE drop count of the network processor, all types together: the
sum of two counter entries, ``DROP_TPE_HPE`` (DCE0, index 96) and the
drop entry the stock firmware shows as its HPE drop count (DCE2, index 150), each
cleared by the hardware when read and summed by the driver (debugfs
``np6xlite/hpe`` shows both). The counters of policers 1 to 12 stay at 0
(no counter per type).

Related module parameter
========================

``wq_excl_rx0`` (a module parameter, not a devlink one; default Y) keeps
the unbound workqueues off the CPU of host receive queue 0 once that queue
is pinned (``rx_map``), at probe and at each write. It sets/replaces the
isolated mask of unbound workqueues as a whole
(``/sys/devices/virtual/workqueue/cpumask_isolated``): it does not add to
a mask set up elsewhere, and N leaves no CPU isolated. Do not set up an
isolated cpuset partition in parallel: the last write wins. OpenWrt builds
no cpuset partition by default.
