#!/usr/bin/env bash
# suppress-fib-pending with switch-driver in replace mode on a sonic-fabric-lab spine.
# A leaf originates test prefixes; the spine may only advertise them on to the
# observer leaf once switch-driver has reported them installed.
#
#   positive: prefix A is programmed, reported, offloaded in zebra, advertised
#   negative: the neighbor behind the next hop is withdrawn from switch-driver, so
#             prefix B cannot be programmed; the spine must hold it back
#   restore:  the neighbor comes back, B is programmed and advertised
#
# usage: fib-pending.sh [SPINE_NUM=1] [ORIGIN_LEAF_NUM=4] [OBSERVER_LEAF_NUM=1]
set -euo pipefail

S=${1:-1}; O=${2:-4}; V=${3:-1}
LAB=${LAB:-clab-fabric}
SPINE=$LAB-spine$S ORIGIN=$LAB-leaf$O OBSERVER=$LAB-leaf$V
SPINE_AS=65100 ORIGIN_AS=$((65100 + O))
# Fabric addressing (topology/fabric): spine s <-> leaf l is 10.0.s.(2l-2)/31 on spine port Ethernet(4(l-1)).
PORT=Ethernet$((4 * (O - 1))) ORIGIN_IP=10.0.$S.$((2 * O - 1)) SPINE_IP_TO_OBSERVER=10.0.$S.$((2 * V - 2))
A=10.77.$S.0/24 B=10.78.$S.0/24

pass=0 fail=0
ok() { echo "PASS  $1"; pass=$((pass + 1)); }
ng() { echo "FAIL  $1"; fail=$((fail + 1)); }
vtysh() { local c=$1; shift; docker exec "$c" vtysh "$@"; }
nexthops() {  # nexthop IPs the observer has for a prefix
    vtysh "$OBSERVER" -c "show ip route $1 json" |
        python3 -c "import json,sys; d=json.load(sys.stdin); print(' '.join(sorted(n.get('ip','') for r in d.get('$1',[]) for n in r.get('nexthops',[]))))"
}
offloaded() {
    vtysh "$SPINE" -c "show ip route $1 json" |
        python3 -c "import json,sys; d=json.load(sys.stdin); sys.exit(0 if any(r.get('offloaded') for r in d.get('$1',[])) else 1)"
}
via_spine() { [[ " $(nexthops "$1") " == *" $SPINE_IP_TO_OBSERVER "* ]]; }
wait_until() {  # wait_until <seconds> <command...>
    local t=$1; shift
    for _ in $(seq $((t * 2))); do "$@" && return 0; sleep 0.5; done
    return 1
}
originate() {  # originate <prefix> [no]
    vtysh "$ORIGIN" -c 'configure terminal' -c "${2:+no }ip route $1 blackhole" -c "router bgp $ORIGIN_AS" \
        -c 'address-family ipv4 unicast' -c "${2:+no }network $1" >/dev/null
}
neigh() {  # neigh set <mac> | neigh del  -- as neighsyncd would write it
    docker exec "$SPINE" python3 -c "
from swsscommon import swsscommon as s
t = s.ProducerStateTable(s.DBConnector('APPL_DB', 0), 'NEIGH_TABLE')
k = '$PORT:$ORIGIN_IP'
t.set(k, s.FieldValuePairs([('neigh', '${2:-}'), ('family', 'IPv4')])) if '$1' == 'set' else t._del(k)"
}
driver_lacks_nexthop() {
    docker exec "$SPINE" python3 -c "import json,sys; sys.exit(1 if '$PORT|$ORIGIN_IP' in json.load(open('/var/log/swss/switch-driver.json')).get('nexthop', {}) else 0)"
}
learned() { [ -n "$(nexthops "$1")" ]; }

[ "$(docker exec "$SPINE" printenv SD_MODE)" = replace ] || { echo "spine$S is not running switch-driver in replace mode"; exit 2; }
echo "== spine$S: suppress-fib-pending on"
docker exec "$SPINE" sonic-db-cli CONFIG_DB hset 'DEVICE_METADATA|localhost' suppress-fib-pending enabled >/dev/null
vtysh "$SPINE" -c 'configure terminal' -c "router bgp $SPINE_AS" -c 'bgp suppress-fib-pending' >/dev/null
sleep 2

echo "== positive: leaf$O originates $A"
originate "$A"
wait_until 20 via_spine "$A" && ok "leaf$V learns $A via spine$S ($(nexthops "$A"))" || ng "leaf$V learns $A via spine$S (has: $(nexthops "$A"))"
offloaded "$A" && ok "spine$S zebra marks $A offloaded (switch-driver response)" || ng "spine$S zebra marks $A offloaded"
[ "$(docker exec "$SPINE" redis-cli -n 14 hget "ROUTE_TABLE:$A" protocol)" = bgp ] &&
    ok "$A in spine$S APPL_STATE_DB" || ng "$A in spine$S APPL_STATE_DB"

echo "== negative: neighbor $ORIGIN_IP on $PORT withdrawn from switch-driver, leaf$O originates $B"
mac=$(docker exec "$SPINE" ip neigh show "$ORIGIN_IP" dev "$PORT" | awk '{print $3}')
docker exec "$SPINE" supervisorctl stop neighsyncd >/dev/null
neigh del
wait_until 10 driver_lacks_nexthop &&
    ok "switch-driver dropped next hop $PORT|$ORIGIN_IP" || ng "switch-driver dropped next hop $PORT|$ORIGIN_IP"
originate "$B"
wait_until 20 learned "$B" || true
sleep 5
nh=$(nexthops "$B")
if [ -n "$nh" ] && [[ " $nh " != *" $SPINE_IP_TO_OBSERVER "* ]]; then
    ok "leaf$V learns $B only via the other spines ($nh): spine$S holds it back"
else
    ng "leaf$V must not learn $B via spine$S (has: ${nh:-nothing})"
fi
offloaded "$B" && ng "spine$S must not mark $B offloaded" || ok "spine$S has $B FIB-pending (not offloaded)"

echo "== restore: neighbor back"
neigh set "$mac"
docker exec "$SPINE" supervisorctl start neighsyncd >/dev/null
wait_until 20 via_spine "$B" && ok "leaf$V learns $B via spine$S once installed ($(nexthops "$B"))" ||
    ng "leaf$V learns $B via spine$S once installed (has: $(nexthops "$B"))"

originate "$A" no; originate "$B" no
echo "RESULT: $pass passed, $fail failed"
[ "$fail" = 0 ]
