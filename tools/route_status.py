#!/usr/bin/env python3
"""Read one coherent feedback snapshot. This never changes a route or speaks BGP."""
import argparse
import ipaddress
import json
import subprocess

# Ignore pub/sub delivery order. A reconnect or a missed final notification is
# handled by re-reading the current observation and producer progress together.
READ = """
local function fields(key)
  local flat = redis.call('HGETALL', key)
  local record = {}
  for n=1,#flat,2 do record[flat[n]]=flat[n+1] end
  return record
end
return cjson.encode({progress=fields(KEYS[1]), lease=redis.call('GET',KEYS[2]),
                     route=fields(KEYS[3]), audit=fields(KEYS[4])})
"""


def decide(snapshot, minimum):
    progress, row = snapshot["progress"], snapshot["route"]
    epoch = progress.get("epoch")
    if not epoch or snapshot["lease"] != epoch or row.get("epoch") != epoch:
        return "unknown", "missing or stale observation"
    if int(row["sequence"]) > int(progress["sequence"]):
        return "unknown", "incomplete batch"
    phase = row["phase"]
    if phase == "removed":
        return "withdraw", "deletion confirmed"
    if phase not in ("ready", "degraded") or row["programmed"] != "1":
        return "hold", row["reason"] or phase
    if int(row["active"]) < minimum:
        return "hold", "insufficient active paths"
    audit = snapshot["audit"]
    if audit.get("epoch") == epoch:
        for issue in json.loads(audit["issues"]):
            if issue["prefix"] == row["prefix"]:
                return "hold", "audit " + issue["kind"]
        total = sum(int(audit[k]) for k in ("missing", "unexpected", "mismatched", "unknown"))
        if total > len(json.loads(audit["issues"])):
            return "unknown", "truncated audit report"
    return "allow", "driver observation meets path policy"


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--socket", required=True, help="Redis Unix socket")
    ap.add_argument("--database", type=int, default=14)
    ap.add_argument("--min-paths", type=int, default=1)
    ap.add_argument("prefix")
    args = ap.parse_args()
    if args.min_paths < 1:
        ap.error("min-paths must be positive")
    prefix = str(ipaddress.ip_network(args.prefix, strict=False))
    try:
        cmd = ["redis-cli", "--raw", "-s", args.socket, "-n", str(args.database),
               "EVAL", READ, "4", "SD_ROUTE_PROGRESS", "SD_ROUTE_LEASE",
               "SD_ROUTE_FEEDBACK:" + prefix, "SD_ROUTE_AUDIT"]
        snapshot = json.loads(subprocess.check_output(cmd, timeout=3))
        decision, reason = decide(snapshot, args.min_paths)
        print(json.dumps(dict(decision=decision, reason=reason, progress=snapshot["progress"],
                              route=snapshot["route"], min_paths=args.min_paths)))
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(json.dumps(dict(decision="unknown", reason=str(error))))
        raise SystemExit(1)


if __name__ == "__main__":
    main()
