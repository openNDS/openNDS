#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a small test network in a new network namespace, then run the
# command given (tests/test_net). Run it as: unshare -rnm sh tests/net-setup.sh <command...>
# Needs the iproute2 ip command on the build host. ping is replaced by a
# stub that logs its arguments and only reaches 10.2.0.1.

set -e

# sysfs for this network namespace, for /sys/class/net
mount -t sysfs sysfs /sys

ip link set lo up

# The gateway interface: a bridge with an IPv4 address, a labelled second
# IPv4 address (not aliasing, as ip addr shows it) and a global IPv6 address
ip link add br-test type bridge
ip link set br-test address 02:00:00:00:50:01
ip link set br-test up
ip addr add 192.168.50.1/24 dev br-test
ip addr add 192.168.60.1/24 dev br-test label br-test:1
ip -6 addr add 2001:db8:50::1/64 dev br-test nodad

# A bridge with two IPv4 addresses on its own name: address aliasing
ip link add br-alias type bridge
ip link set br-alias up
ip addr add 192.168.70.1/24 dev br-alias
ip addr add 192.168.71.1/24 dev br-alias

# A bridge that is down
ip link add br-down type bridge

# Clients
ip neigh add 192.168.50.10 lladdr 02:00:00:00:00:10 dev br-test nud permanent
ip neigh add 192.168.50.11 lladdr 02:00:00:00:00:ab dev br-test nud stale
ip neigh add 192.168.50.12 dev br-test nud failed
ip neigh add 2001:db8:50::10 lladdr 02:00:00:00:00:10 dev br-test nud reachable
# A client with IPv6 only: a link-local and a global address
ip -6 neigh add fe80::60 lladdr 02:00:00:00:00:60 dev br-test nud reachable
ip -6 neigh add 2001:db8:50::60 lladdr 02:00:00:00:00:60 dev br-test nud stale
# A client known only by its link-local address
ip -6 neigh add fe80::61 lladdr 02:00:00:00:00:61 dev br-test nud reachable

# Upstream 1: a veth with its gateway in the neighbour table, IPv4 and IPv6
ip link add wan0 type veth peer name wan0p
ip link set wan0 up
ip link set wan0p up
ip addr add 10.0.0.2/24 dev wan0
ip -6 addr add 2001:db8:1::2/64 dev wan0 nodad
ip route add default via 10.0.0.1 dev wan0 metric 10
ip -6 route add default via 2001:db8:1::1 dev wan0 metric 10
ip neigh add 10.0.0.1 lladdr 02:00:00:00:00:01 dev wan0 nud permanent
ip -6 neigh add 2001:db8:1::1 lladdr 02:00:00:00:00:01 dev wan0 nud stale

# Upstream 2: a point-to-point (NOARP) device with no gateway, as PPPoE
ip link add ppp0 type veth peer name ppp0p
ip link set ppp0 arp off
ip link set ppp0 up
ip link set ppp0p up
ip route add default dev ppp0 metric 20

# Upstream 3: a gateway that failed to answer ARP
ip link add wan1 type veth peer name wan1p
ip link set wan1 up
ip link set wan1p up
ip addr add 10.1.0.2/24 dev wan1
ip route add default via 10.1.0.1 dev wan1 metric 30
ip neigh add 10.1.0.1 dev wan1 nud failed

# Upstream 4: no neighbour entry, the gateway answers a ping (the stub)
ip link add wan2 type veth peer name wan2p
ip link set wan2 up
ip link set wan2p up
ip addr add 10.2.0.2/24 dev wan2
ip route add default via 10.2.0.1 dev wan2 metric 40

# Upstream 5: multipath, no neighbour entries, nothing answers a ping
ip link add wan3 type veth peer name wan3p
ip link set wan3 up
ip link set wan3p up
ip addr add 10.3.0.2/24 dev wan3
ip addr add 10.4.0.2/24 dev wan3
ip route add default metric 50 nexthop via 10.3.0.1 dev wan3 nexthop via 10.4.0.1 dev wan3

# An IPv6 default route on the gateway interface is not an upstream
ip -6 route add default via 2001:db8:50::fe dev br-test metric 90

# The ping stub
stub=$(mktemp -d /tmp/nds-net-test.XXXXXX)
cat > "$stub/ping" <<'STUB'
#!/bin/sh
echo "$*" >> "$NDS_PING_LOG"
for arg in "$@"; do
	last=$arg
done
[ "$last" = "10.2.0.1" ]
STUB
chmod +x "$stub/ping"
NDS_PING_LOG="$stub/ping.log"
PATH="$stub:$PATH"
export NDS_PING_LOG PATH

set +e
"$@"
rc=$?

rm -rf "$stub"
exit $rc
