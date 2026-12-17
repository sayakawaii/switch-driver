#!/usr/bin/env bash
# Starts a local redis on SONiC's default socket and installs the database
# config where swss-common and libsaivs look for it. Idempotent.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p /var/run/redis/sonic-db
cp "$HERE/database_config.json" /var/run/redis/sonic-db/database_config.json

if ! redis-cli -s /var/run/redis/redis.sock ping >/dev/null 2>&1; then
    redis-server --daemonize yes --port 6379 --unixsocket /var/run/redis/redis.sock --unixsocketperm 777 \
        --save "" --appendonly no --databases 16 --logfile /tmp/redis.log --notify-keyspace-events AKE
    for _ in $(seq 50); do
        redis-cli -s /var/run/redis/redis.sock ping >/dev/null 2>&1 && break
        sleep 0.1
    done
fi
redis-cli -s /var/run/redis/redis.sock config set notify-keyspace-events AKE >/dev/null
redis-cli -s /var/run/redis/redis.sock flushall >/dev/null
