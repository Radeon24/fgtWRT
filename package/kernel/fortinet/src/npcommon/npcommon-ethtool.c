// SPDX-License-Identifier: GPL-2.0-only
/*
 * ethtool statistics names shared by the Fortinet network processor
 * drivers: the table of the driver (np->gstrings), the values being filled
 * by the driver's own get_ethtool_stats.
 *
 * Moved from the NP6XLite driver (fnp6x_get_strings, fnp6x_get_sset_count)
 * without change of behaviour.
 */

#include <linux/string.h>

#include "npcommon.h"

void fnp_get_strings(struct net_device *ndev, u32 sset, u8 *data)
{
	const struct fnp *np = fnp_port_of(ndev)->np;

	if (sset == ETH_SS_STATS)
		memcpy(data, np->gstrings, np->n_gstrings * ETH_GSTRING_LEN);
}

int fnp_get_sset_count(struct net_device *ndev, int sset)
{
	return sset == ETH_SS_STATS ? fnp_port_of(ndev)->np->n_gstrings : -EOPNOTSUPP;
}
