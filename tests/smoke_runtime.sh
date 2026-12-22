#!/usr/bin/env bash
# No real SONiC endpoint. Stock process names here are sentinels only.
# The managed driver, libsaivs, Docker CLI and private Redis are real.
set -euo pipefail
cd "$(dirname "$0")/.."
image=${1:?usage: smoke_runtime.sh STANDALONE_IMAGE}
book=${SD_BOOKWORM_IMAGE:-switch-driver-bookworm:latest}
export LAB=smoke-$(python3 -c 'import secrets;print(secrets.token_hex(6))')
node="$LAB-spine1"
side="$LAB-shadow"
d=$(mktemp -d)
cleanup() {
    docker rm -f "$side" "$node" >/dev/null 2>&1 || true
    rm -rf -- "$d"
}
trap cleanup EXIT
# Mount only this fixture directory. The socket is reachable only under $d.
mkdir "$d/db" "$d/out"
chmod 777 "$d/out"
mkdir "$d/db/sonic-db"
cp tools/e2e/database_config.json "$d/db/sonic-db/"
docker run --network none --name "$node" -d -v "$d/db:/var/run/redis" "$book" \
    bash -ec '
    mkdir -p /etc/sonic /usr/share/sonic/hwsku
    echo "asic_type: vs" >/etc/sonic/sonic_version.yml
    touch /usr/share/sonic/hwsku/sai.profile
    printf "#!/bin/sh\necho 02:00:00:00:00:01\n" >/usr/local/bin/sonic-db-cli
    chmod +x /usr/local/bin/sonic-db-cli
    for n in orchagent syncd; do cp /bin/sleep /tmp/$n; /tmp/$n infinity & done
    exec redis-server --port 0 --unixsocket /var/run/redis/redis.sock --unixsocketperm 777 \
         --dir /tmp --save "" --notify-keyspace-events AKE' >/dev/null
for i in {1..100}; do test ! -S "$d/db/redis.sock" || break; sleep .1; done
redis() { docker exec "$node" redis-cli -s /var/run/redis/redis.sock "$@"; }
redis hset PORT_TABLE:Ethernet0 lanes 1,2,3,4 admin_status up speed 100000 mtu 9100
docker run -d --rm --network none --read-only --tmpfs /tmp --name "$side" \
    -v "$d/db:/var/run/redis:ro" -v "$d/out:/state" "$image" >/dev/null
for i in {1..100}; do grep -q Ethernet0 "$d/out/switch-driver.json" 2>/dev/null && break; sleep .1; done
grep -q Ethernet0 "$d/out/switch-driver.json" || { docker logs "$side"; exit 1; }
test "$(redis -n 14 dbsize)" = 0
docker stop "$side" >/dev/null
echo "PASS: standalone VS shadow read a private database and produced a port snapshot"
bundle=${BUNDLE:-dist/switch-driver-bookworm.tar.gz}
tar -C "$d" -xzf "$bundle"
original=$(cat "$d/opt/switch-driver/VERSION")
echo "rollout-fixture" > "$d/opt/switch-driver/VERSION"
make_fixture() {
    tar -C "$d" -czf "$d/$1.tar.gz" opt
    sha256sum "$d/$1.tar.gz" > "$d/$1.tar.gz.sha256"
}
make_fixture second
assert_running() {
    bash sd status spine1 | python3 -c '
import json,sys
s=json.load(sys.stdin)
assert s["running"] and s["healthy"] and s["current"]["version"]==sys.argv[1],s
assert sorted(s["stock"])==["orchagent","syncd"],s' "$1"
}
bash sd deploy spine1 --shadow "$bundle"
assert_running "$original"
bash sd upgrade spine1 "$d/second.tar.gz"
assert_running rollout-fixture
bash sd rollback spine1
assert_running "$original"
# Exercise automatic rollback after a process fails to start.
echo "startup-failure-fixture" > "$d/opt/switch-driver/VERSION"
cat >"$d/opt/switch-driver/bin/switch-driver" <<'STUB'
#!/bin/sh
if [ "$1" = --sai-version ]; then echo 'library=vs'; exit 0; fi
exit 1
STUB
make_fixture failed
if bash sd upgrade spine1 "$d/failed.tar.gz" >"$d/failure.log" 2>&1; then exit 1; fi
grep -q 'prior state restored' "$d/failure.log" || { cat "$d/failure.log"; exit 1; }
assert_running "$original"
bash sd stop spine1
bash sd status spine1 | python3 -c 'import json,sys; assert not json.load(sys.stdin)["running"]'
test "$(redis -n 14 dbsize)" = 0
echo 'PASS: stock sentinels, managed deploy, upgrade, rollback, failed startup recovery, stop'
