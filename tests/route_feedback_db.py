#!/usr/bin/env python3
"""Route lifecycle through the real SWSS producer and a private Redis socket."""
from contextlib import contextmanager
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from telemetry_db import ROOT, stop, wait_for


class Lab:
    def __init__(self, path, driver, producer):
        self.sock = path / "redis.sock"
        self.db = path / "database_config.json"
        self.dump = path / "driver.json"
        self.driver = driver
        self.producer = producer
        cfg = json.loads((ROOT / "tools/e2e/database_config.json").read_text())
        cfg["INSTANCES"]["redis"].update(unix_socket_path=str(self.sock), port=0)
        self.db.write_text(json.dumps(cfg))

    def cli(self, index, *args):
        result = subprocess.check_output(["redis-cli", "--raw", "-s", self.sock, "-n", str(index), *args],
                                         text=True, timeout=5)
        return result.removesuffix("\n")

    def state(self, key):
        fields = self.cli(14, "HGETALL", key).split("\n")
        return dict(zip(fields[::2], fields[1::2]))

    def write(self, *args):
        subprocess.run([self.producer, "--db-config", self.db, *args], check=True, timeout=10)

    @contextmanager
    def run(self, *args):
        self.dump.unlink(missing_ok=True)
        proc = subprocess.Popen([self.driver, "--backend", "fake", "--db-config", self.db,
                                 "--dump-json", self.dump, *args])
        self.proc = proc
        try:
            yield
            self.check_driver()
        finally:
            stop(proc)

    def check_driver(self):
        if self.proc.poll() is not None:
            raise RuntimeError(f"driver exited: {self.proc.returncode}")

    def await_state(self, key, **expected):
        row = {}

        def matches():
            nonlocal row
            self.check_driver()
            row = self.state(key)
            return all(row.get(k) == str(v) for k, v in expected.items())
        try:
            wait_for(matches, f"{key} {expected}")
        except RuntimeError as exc:
            raise RuntimeError(f"{exc}, last row: {row}") from exc
        return row

    def decision(self, prefix, expected, minimum=1):
        cmd = [sys.executable, "-B", ROOT / "tools/route_status.py", "--socket", self.sock,
               "--min-paths", str(minimum), prefix]
        report = json.loads(subprocess.check_output(cmd, timeout=6))
        assert report["decision"] == expected, report
        print(prefix, "min paths", minimum, expected, report["reason"])

    def feedback(self, prefix, phase, **expected):
        row = self.await_state("SD_ROUTE_FEEDBACK:" + prefix, phase=phase, prefix=prefix,
                               resp_key=prefix, **expected)
        progress = self.state("SD_ROUTE_PROGRESS")
        assert row["epoch"] == progress["epoch"], (row, progress)
        assert 0 < int(row["sequence"]) <= int(progress["sequence"]), (row, progress)
        assert "code" in row and "reason" in row, row
        installed = phase in ("ready", "degraded")
        assert self.cli(14, "EXISTS", "ROUTE_TABLE:" + prefix) == str(int(installed)), row
        print(prefix, phase, "generation", row["generation"], "sequence", row["sequence"],
              "active", row["active"], "/", row["requested"])
        return row


@contextmanager
def private_db(driver, producer):
    with tempfile.TemporaryDirectory() as tmp:
        lab = Lab(Path(tmp), driver, producer)
        redis = subprocess.Popen(["redis-server", "--port", "0", "--unixsocket", lab.sock,
                                  "--unixsocketperm", "700", "--dir", tmp, "--save", "",
                                  "--notify-keyspace-events", "KEA", "--loglevel", "warning"])
        try:
            wait_for(lab.sock.exists, "private Redis")
            yield lab
        finally:
            stop(redis)


def lifecycle(lab):
    prefix = "192.168.0.0/24"
    first = "Ethernet0:10.0.0.1"
    with lab.run("--mode", "normal", "--route-audit-interval", "1"):
        lab.write("INTF_TABLE", "Ethernet0", "mtu=9100")
        lab.write("NEIGH_TABLE", first, "neigh=00:00:00:00:00:01", "family=IPv4")
        lab.write("ROUTE_TABLE", prefix, "protocol=bgp", "nexthop=10.0.0.1", "ifname=Ethernet0")
        ready = lab.feedback(prefix, "ready", requested=1, active=1, programmed=1)
        lab.decision(prefix, "allow")
        lab.write("--del", "NEIGH_TABLE", first)
        lost = lab.feedback(prefix, "pending", requested=1, active=0, programmed=0)
        lab.decision(prefix, "hold")
        lab.write("NEIGH_TABLE", first, "neigh=00:00:00:00:00:01", "family=IPv4")
        restored = lab.feedback(prefix, "ready", requested=1, active=1, programmed=1)
        lab.decision(prefix, "allow")
        assert ready["generation"] == lost["generation"] == restored["generation"]
        assert int(ready["sequence"]) < int(lost["sequence"]) < int(restored["sequence"])

        lab.write("INTF_TABLE", "Ethernet4", "mtu=9100")
        lab.write("ROUTE_TABLE", prefix, "protocol=bgp", "nexthop=10.0.0.1,10.0.0.3",
                  "ifname=Ethernet0,Ethernet4")
        degraded = lab.feedback(prefix, "degraded", requested=2, active=1, programmed=1)
        lab.decision(prefix, "allow", 1)
        lab.decision(prefix, "hold", 2)
        assert int(degraded["generation"]) > int(ready["generation"])
        lab.write("NEIGH_TABLE", "Ethernet4:10.0.0.3", "neigh=00:00:00:00:00:03", "family=IPv4")
        full = lab.feedback(prefix, "ready", requested=2, active=2, programmed=1)
        assert full["generation"] == degraded["generation"]
        lab.decision(prefix, "allow", 2)
        audit = lab.await_state("SD_ROUTE_AUDIT", sequence=full["sequence"], checked=1, missing=0, unexpected=0,
                                mismatched=0, unknown=0, enumerated=1)
        print("Fake audit", audit)
        lab.write("--del", "ROUTE_TABLE", prefix)
        removed = lab.feedback(prefix, "removed", programmed=0)
        lab.decision(prefix, "withdraw")
        assert int(removed["sequence"]) > int(full["sequence"])
        lab.write("ROUTE_TABLE", prefix, "protocol=bgp", "nexthop=10.0.0.1", "ifname=Ethernet0")
        previous = lab.feedback(prefix, "ready", programmed=1)
        assert int(previous["generation"]) > int(removed["generation"])
        lab.decision(prefix, "allow")
    # No producer or driver traffic. An old ready record alone must not admit traffic.
    wait_for(lambda: lab.cli(14, "EXISTS", "SD_ROUTE_LEASE") == "0", "driver lease expiry")
    assert lab.state("SD_ROUTE_FEEDBACK:" + prefix) == previous
    print("lease expired while the last observation was ready")
    lab.decision(prefix, "unknown")
    with lab.run("--mode", "normal"):
        new_epoch = int(previous["epoch"]) + 1
        lab.await_state("SD_ROUTE_PROGRESS", epoch=new_epoch, sequence=0)
        assert lab.cli(14, "GET", "SD_ROUTE_LEASE") == str(new_epoch)
        lab.decision(prefix, "unknown")
        # Explicitly replay the inputs. Starting the process does not replay APPL_DB.
        lab.write("INTF_TABLE", "Ethernet0", "mtu=9100")
        lab.write("NEIGH_TABLE", first, "neigh=00:00:00:00:00:01", "family=IPv4")
        wait_for(lambda: lab.dump.exists() and "Ethernet0|10.0.0.1" in json.loads(lab.dump.read_text())["nexthop"],
                 "replayed next hop")
        lab.write("ROUTE_TABLE", prefix, "protocol=bgp", "nexthop=10.0.0.1", "ifname=Ethernet0")
        newer = lab.feedback(prefix, "ready", programmed=1, requested=1, active=1, epoch=new_epoch)
        assert int(newer["sequence"]) == 1
        lab.decision(prefix, "allow")
        print("driver restart and explicit replay, epoch", previous["epoch"], "->", newer["epoch"])


def shadow(lab):
    with lab.run("--mode", "shadow", "--route-audit-interval", "1"):
        prefix = "192.0.2.0/24"
        lab.cli(0, "HSET", "ROUTE_TABLE:" + prefix, "protocol", "bgp", "blackhole", "true")
        wait_for(lambda: lab.dump.exists() and prefix in json.loads(lab.dump.read_text())["route"],
                 "shadow observed route")
        time.sleep(1.2)  # include a heartbeat and a scheduled audit
        assert lab.cli(14, "DBSIZE") == "0", lab.cli(14, "KEYS", "*")
        print("shadow programmed privately, APPL_STATE_DB stayed empty")


def mixed_batch(lab):
    # Preload the producer queue so all 100 routes fit in one SWSS pop (128).
    prefixes = [f"198.18.{i}.0/24" for i in range(100)]
    # Copy a staged SWSS hash inside this test's private DB to avoid 99 processes.
    lab.write("ROUTE_TABLE", prefixes[0], "protocol=bgp", "blackhole=true")
    queued = lab.cli(0, "EVAL", """
        local fields = redis.call('HGETALL', KEYS[1])
        for _, p in ipairs(ARGV) do
            redis.call('HSET', '_ROUTE_TABLE:' .. p, unpack(fields))
            redis.call('SADD', KEYS[2], p)
        end
        return redis.call('SCARD', KEYS[2])
    """, "2", "_ROUTE_TABLE:" + prefixes[0], "ROUTE_TABLE_KEY_SET", *prefixes[1:])
    assert queued == "100", queued
    with lab.run("--mode", "normal", "--fake-capacity", "route=99"):
        progress = lab.await_state("SD_ROUTE_PROGRESS", sequence=100, batches=1)
        # Read all results in one snapshot. Never infer per-route success from progress.
        snapshot = lab.cli(14, "EVAL", """
            local rows = {}
            for _, p in ipairs(ARGV) do
                local row = redis.call('HMGET', 'SD_ROUTE_FEEDBACK:' .. p, 'phase', 'code', 'sequence', 'epoch')
                row[5] = redis.call('EXISTS', 'ROUTE_TABLE:' .. p)
                rows[p] = row
            end
            return cjson.encode(rows)
        """, "0", *prefixes)
        rows = json.loads(snapshot)
        assert {int(r[2]) for r in rows.values()} == set(range(1, 101)), rows
        assert {r[3] for r in rows.values()} == {progress["epoch"]}
        installed = [p for p, r in rows.items() if r[0] == "ready" and r[4] == 1]
        failed = [p for p, r in rows.items() if r[0] == "failed" and r[1] == "SWSS_RC_FULL" and r[4] == 0]
        assert len(installed) == 99 and len(failed) == 1, rows
        print("100 observations, one batch, 99 ready, 1 SWSS_RC_FULL")
        lab.write("--del", "ROUTE_TABLE", installed[0])
        lab.feedback(installed[0], "removed", programmed=0)
        lab.feedback(failed[0], "ready", programmed=1)
        print("previous failure recovered after freeing a slot")


if __name__ == "__main__":
    for scenario in (lifecycle, shadow, mixed_batch):
        with private_db(*sys.argv[1:]) as session:
            scenario(session)
