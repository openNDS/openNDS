/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file gateway.h
    @brief The gateway addresses: the IPv6 address for IPv6 clients, chosen at
    startup and chosen again at every checkinterval
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _GATEWAY_H_
#define _GATEWAY_H_

#include "conf.h"

/** @brief At startup: read the router's ULA prefix and choose the gateway IPv6 address */
void gateway_ip6_init(s_config *config);

/** @brief Set fas_url6 from the gateway IPv6 address, when the FAS is this router (fas_local_ip6) */
void gateway_fas_url6_update(s_config *config);

/** @brief At every checkinterval: choose the gateway IPv6 address again and, if it
 * has changed, update the portal redirect, the dnsmasq answer for the gateway FQDN
 * and the IPv6 web server. Also warn if the gateway IPv4 address has gone.
 */
void gateway_addresses_check(void);

#endif /* _GATEWAY_H_ */
