#!/usr/bin/env bash
# End-to-end check: SONiC-format APPL_DB entries in, SAI objects and route
# responses out. Run from the repo root inside the dev image after building.
set -euo pipefail

BUILD=${BUILD:-build}
HERE=$(cd "$(dirname "$0")" && pwd)
DUMP=/tmp/sd-dump.txt
RESP=/tmp/sd-responses.txt
PID=""
SUB=""

W() { "$BUILD/sd-appl-write" "$@"; }
R() { redis-cli -s /var/run/redis/redis.sock "$@"; }

pass() { echo "  PASS  $1"; }
fail() {
    echo "  FAIL  $1"
    echo "--- driver log"; cat /tmp/sd.log
    echo "--- dump"; cat "$DUMP" 2>/dev/null || true
    echo "--- responses"; cat "$RESP" 2>/dev/null || true
    exit 1
}
wait_for() {
    local desc=$1; shift
    for _ in $(seq 50); do
        if eval "$@" >/dev/null 2>&1; then pass "$desc"; return; fi
        sleep 0.1
    done
    fail "$desc"
}

start() {
    "$HERE/redis-up.sh"
    rm -f "$DUMP" "$RESP"
    stdbuf -oL redis-cli -s /var/run/redis/redis.sock subscribe APPL_DB_ROUTE_TABLE_RESPONSE_CHANNEL >"$RESP" &
    SUB=$!
    "$BUILD/switch-driver" --dump "$DUMP" "$@" >/tmp/sd.log 2>&1 &
    PID=$!
    for _ in $(seq 50); do grep -q "switch-driver running" /tmp/sd.log && break; sleep 0.1; done
    grep -q "switch-driver running" /tmp/sd.log || fail "driver started"
}

stop() {
    [ -n "$PID" ] && kill "$PID" && wait "$PID" || true
    [ -n "$SUB" ] && kill "$SUB" 2>/dev/null && wait "$SUB" 2>/dev/null || true
    PID=""; SUB=""
}
trap stop EXIT

topology() {
    W INTF_TABLE Ethernet0 mtu=9100
    W INTF_TABLE Ethernet4 mtu=9100
    W INTF_TABLE Ethernet0:10.0.0.0/31 scope=global family=IPv4
    W INTF_TABLE Ethernet4:10.0.0.2/31 scope=global family=IPv4
    W NEIGH_TABLE Ethernet0:10.0.0.1 neigh=00:00:00:00:00:01 family=IPv4
    W NEIGH_TABLE Ethernet4:10.0.0.3 neigh=00:00:00:00:00:03 family=IPv4
}

installed() { [ "$(R -n 14 hget "ROUTE_TABLE:$1" protocol)" = "bgp" ]; }

echo "== SAI VS backend: ECMP route add and delete"
start --backend sai
topology
W ROUTE_TABLE 192.168.0.0/24 protocol=bgp nexthop=10.0.0.1,10.0.0.3 ifname=Ethernet0,Ethernet4
wait_for "route installed in APPL_STATE_DB" installed 192.168.0.0/24
wait_for "SAI next hop group with 2 members" "grep -q 'nhg Ethernet0|10.0.0.1,Ethernet4|10.0.0.3 oid:0x[0-9a-f]* members 2' $DUMP"
wait_for "success response for fpmsyncd" "grep -q 'SWSS_RC_SUCCESS\",\"192.168.0.0/24\",\"err_str\",\"SWSS_RC_SUCCESS\"' $RESP"

W --del ROUTE_TABLE 192.168.0.0/24
wait_for "route removed from APPL_STATE_DB" "[ \$(R -n 14 exists ROUTE_TABLE:192.168.0.0/24) = 0 ]"
wait_for "next hop group released" "! grep -q '^nhg' $DUMP"
wait_for "connected and ip2me routes kept" "grep -q '^route 10.0.0.0/32' $DUMP && grep -q '^route 10.0.0.2/31' $DUMP"
stop

echo "== Fake backend: route table full"
# 4 connected/ip2me routes + 1 protocol route fit.
start --backend fake --fake-capacity route=5
topology
W ROUTE_TABLE 192.168.1.0/24 protocol=bgp nexthop=10.0.0.1 ifname=Ethernet0
wait_for "first route installed" installed 192.168.1.0/24
W ROUTE_TABLE 192.168.2.0/24 protocol=bgp nexthop=10.0.0.3 ifname=Ethernet4
wait_for "second route reported SWSS_RC_FULL" "grep -q 'SWSS_RC_FULL\",\"192.168.2.0/24' $RESP"
installed 192.168.2.0/24 && fail "second route must not be in APPL_STATE_DB" || pass "second route not in APPL_STATE_DB"
installed 192.168.1.0/24 && pass "first route unaffected" || fail "first route unaffected"

W --del ROUTE_TABLE 192.168.1.0/24
wait_for "second route installed by retry after space frees up" installed 192.168.2.0/24
stop

echo "== Shadow mode: watch tables orchagent already consumed, write nothing, compare with ASIC_DB"
JSON=/tmp/sd-shadow.json
FIXTURE=tools/compare/testdata/asic_orchagent.json
rm -f "$JSON"
# What orchagent would have consumed already: final hashes, no KEY_SET entries.
consumed() { local t=$1 k=$2; shift 2; R -n 0 hset "$t:$k" "$@" >/dev/null; }
config() { local t=$1 k=$2; shift 2; R -n 4 hset "$t|$k" "$@" >/dev/null; }
start --backend sai --mode shadow --dump-json "$JSON"
consumed PORT_TABLE Ethernet0 lanes 1,2,3,4 admin_status up mtu 9100 speed 100000
consumed PORT_TABLE Ethernet4 lanes 5,6,7,8 admin_status up mtu 9100 speed 100000
consumed INTF_TABLE Ethernet0 mtu 9100
consumed INTF_TABLE Ethernet4 mtu 9100
consumed INTF_TABLE Ethernet0:10.0.0.0/31 scope global family IPv4
consumed INTF_TABLE Ethernet4:10.0.0.2/31 scope global family IPv4
consumed INTF_TABLE Loopback0:10.255.1.1/32 scope global family IPv4
consumed NEIGH_TABLE Ethernet0:10.0.0.1 neigh 00:00:00:00:00:01 family IPv4
consumed NEIGH_TABLE Ethernet4:10.0.0.3 neigh 00:00:00:00:00:03 family IPv4
consumed ROUTE_TABLE 192.168.0.0/24 protocol bgp nexthop 10.0.0.1,10.0.0.3 ifname Ethernet0,Ethernet4
consumed COPP_TABLE queue4_group1 trap_ids bgp,bgpv6 trap_action trap trap_priority 4 queue 4 \
    meter_type packets mode sr_tcm cir 6000 cbs 6000 red_action drop
consumed COPP_TABLE default queue 0 meter_type packets mode sr_tcm cir 600 cbs 600 red_action drop
config DSCP_TO_TC_MAP AI_ROCE 0 0 26 3 48 6
config TC_TO_QUEUE_MAP AI_ROCE 3 3 6 6
config SCHEDULER AI_DWRR type DWRR weight 50
config SCHEDULER AI_STRICT type STRICT
config WRED_PROFILE AI_ROCE_ECN ecn ecn_all wred_green_enable true green_min_threshold 2605532 \
    green_max_threshold 41688512 green_drop_probability 100
config QUEUE "Ethernet0|0" scheduler AI_DWRR
config QUEUE "Ethernet0|3" scheduler AI_DWRR wred_profile AI_ROCE_ECN
config QUEUE "Ethernet0|6" scheduler AI_STRICT
config PORT_QOS_MAP Ethernet0 dscp_to_tc_map AI_ROCE tc_to_queue_map AI_ROCE pfc_enable 3
# Not consumed by anyone: shadow mode must leave it alone.
W ROUTE_TABLE 172.16.0.0/16 protocol=bgp nexthop=10.0.0.1 ifname=Ethernet0

has() { python3 -c "import json,sys; d=json.load(open('$JSON')); sys.exit(0 if '$2' in d['$1'] else 1)"; }
wait_for "ECMP route programmed from watched APPL_DB" has route 192.168.0.0/24
wait_for "loopback ip2me route programmed" has route 10.255.1.1/32
wait_for "CoPP traps programmed" "has trap bgp && has trap bgpv6"
wait_for "QoS queue binding and port QoS programmed" "has queue 'Ethernet0|3' && has port_qos Ethernet0"
wait_for "ports bound by PORT_TABLE lanes with host interfaces" "has hostif Ethernet0 && has rif Ethernet4"
[ "$(R -n 0 sismember ROUTE_TABLE_KEY_SET 172.16.0.0/16)" = 1 ] && pass "unconsumed APPL_DB entry left for orchagent" ||
    fail "unconsumed APPL_DB entry left for orchagent"
has route 172.16.0.0/16 && fail "shadow must not pop ProducerStateTable entries" || pass "pending producer entry not taken"
[ "$(R -n 14 dbsize)" = 0 ] && pass "nothing written to APPL_STATE_DB" || fail "nothing written to APPL_STATE_DB"
grep -qx message "$RESP" && fail "no route responses published" || pass "no route responses published"
grep -q "mode=shadow" /tmp/sd.log && ! ip link show Ethernet0 >/dev/null 2>&1 &&
    pass "private SAI instance created no netdevs" || fail "private SAI instance created no netdevs"

python3 tools/compare/compare.py --driver "$JSON" --asic "$FIXTURE" >/tmp/sd-compare.txt &&
    pass "compare: matches orchagent's ASIC_DB (allowlist absorbs default/link-local routes, loopback RIF)" ||
    { cat /tmp/sd-compare.txt; fail "compare: matches orchagent's ASIC_DB"; }

# The same snapshot loaded into redis exercises the live collection path.
python3 - "$FIXTURE" <<'EOF'
import json, subprocess, sys
data = json.load(open(sys.argv[1]))
for db, table in ((1, data["asic"]), (2, data["counters"])):
    for key, fields in table.items():
        args = [x for kv in fields.items() for x in kv]
        if args:
            subprocess.run(["redis-cli", "-s", "/var/run/redis/redis.sock", "-n", str(db), "hset", key, *args],
                           check=True, capture_output=True)
EOF
python3 tools/compare/compare.py --driver "$JSON" --redis "redis-cli -s /var/run/redis/redis.sock" >/tmp/sd-compare.txt &&
    pass "compare: live ASIC_DB collection through redis-cli" ||
    { cat /tmp/sd-compare.txt; fail "compare: live ASIC_DB collection"; }

R -n 0 del "ROUTE_TABLE:192.168.0.0/24" >/dev/null
wait_for "orchagent-side route delete followed" "! has route 192.168.0.0/24"
if python3 tools/compare/compare.py --driver "$JSON" --asic "$FIXTURE" >/tmp/sd-compare.txt; then
    fail "compare: detects a missing route"
else
    grep -q "only-in-asic    route 192.168.0.0/24 nhg Ethernet0|10.0.0.1,Ethernet4|10.0.0.3" /tmp/sd-compare.txt &&
        pass "compare: detects a missing route" || { cat /tmp/sd-compare.txt; fail "compare: detects a missing route"; }
fi
stop

echo "e2e: all checks passed"
