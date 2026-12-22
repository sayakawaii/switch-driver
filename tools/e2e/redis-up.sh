#!/usr/bin/env bash
# Launched by run.sh in the foreground. Never reuse a socket, database or
# configuration from a running host, even if the test fails to start.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
if [[ $# != 1 || ! $1 =~ ^/tmp/sd-e2e\.[[:alnum:]]+$ || ! -O $1 || -L $1 || ! -d $1 ]]; then
    echo "Run tools/e2e/run.sh to create an isolated test directory." >&2
    exit 2
fi
umask 077
python3 - "$HERE/database_config.json" "$1" <<'PY'
import json, sys
from pathlib import Path
root = Path(sys.argv[2])
if (root / "redis.sock").exists() or (root / "dump.rdb").exists():
    raise SystemExit("refusing to reuse Redis state")
cfg = json.loads(Path(sys.argv[1]).read_text())
cfg["INSTANCES"]["redis"].update(port=0, unix_socket_path=str(root / "redis.sock"))
with (root / "database_config.json").open("x") as f:
    json.dump(cfg, f)
PY
exec redis-server --port 0 --unixsocket "$1/redis.sock" --unixsocketperm 700 \
    --dir "$1" --save "" --appendonly no --databases 16 --notify-keyspace-events AKE
