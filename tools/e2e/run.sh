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

echo "e2e: all checks passed"
