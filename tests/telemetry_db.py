#!/usr/bin/env python3
"""Private Redis integration test. No writes to a running SONiC database."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

from telemetry_udp import REASONS, drops, samples

ROOT = Path(__file__).resolve().parents[1]


def wait_for(predicate, label):
    until = time.monotonic() + 10
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(0.05)
    raise RuntimeError("timeout waiting for " + label)


def stop(proc):
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()


def test(db, path, driver, exporter, cli):
    dump = path / "state.json"
    platform = json.loads((ROOT / "platform/vs.json").read_text())
    platform["capabilities"].update(egress_sampling=True, drop_monitor="tam")
    profile = path / "fake.json"
    profile.write_text(json.dumps(platform))
    cmd = [driver, "--backend", "fake", "--mode", "shadow", "--platform", profile,
           "--db-config", db, "--dump-json", dump]
    proc = subprocess.Popen(cmd)
    try:
        def wait_state(expected, label):
            def check():
                if proc.poll() is not None:
                    raise RuntimeError("driver exited")
                return dump.exists() and expected(json.loads(dump.read_text()))
            wait_for(check, label)
            print(label)

        cli(4, "HSET", "SD_SAMPLING|Ethernet0", "ingress_rate", "1024", "egress_rate", "4096")
        cli(4, "HSET", "SD_DROP_MONITOR|global", "enabled", "true", "classes", ",".join(REASONS),
            "inner_headers", "true")
        cli(0, "HSET", "PORT_TABLE:Ethernet0", "lanes", "1,2,3,4", "admin_status", "up")
        wait_state(lambda s: len(s["drop_monitor"].get("global", {}).get("classes", [])) == 3
                   and "Ethernet0" in s["port"] and not s["port_sample"], "3 drop classes, sampling waits for CoPP")
        cli(0, "HSET", "COPP_TABLE:samples", "trap_ids", "sample_packet", "trap_action", "copy", "queue", "4",
            "meter_type", "packets", "cir", "1000", "cbs", "100")
        wait_state(lambda s: s["port_sample"].get("Ethernet0") ==
                   {"port": "Ethernet0", "ingress": "1024", "egress": "4096"}, "ingress 1024 / egress 4096")
        cli(4, "HSET", "SD_SAMPLING|Ethernet0", "ingress_rate", "128")
        wait_state(lambda s: set(s["samplepacket"]) == {"128", "4096"}, "ingress changed, egress retained")
        cli(4, "HDEL", "SD_SAMPLING|Ethernet0", "egress_rate")
        wait_state(lambda s: set(s["samplepacket"]) == {"128"}, "egress disabled")

        for mode, host, family, records in (("netstream", "127.0.0.1", socket.AF_INET, samples()),
                                             ("dropmon", "::1", socket.AF_INET6, drops())):
            with socket.socket(family, socket.SOCK_DGRAM) as collector:
                collector.bind((host, 0))
                collector.settimeout(3)
                cli(4, "HSET", "SD_EXPORTER|" + mode, "collector", host,
                    "port", str(collector.getsockname()[1]), "interface", "lo")
                events = path / "records.jsonl"
                events.write_text(json.dumps(next(records)) + "\n")
                subprocess.run([exporter, mode, "--db-config", db, "--replay", events], check=True, timeout=5)
                data, peer = collector.recvfrom(65535)
                assert peer[0] == host
                if mode == "netstream":
                    assert data[:2] == b"\0\x09"
                else:
                    assert json.loads(data)["vni"] == 5000
                print(mode, "read CONFIG_DB, collector received UDP on", host)

        cli(4, "DEL", "SD_SAMPLING|Ethernet0", "SD_DROP_MONITOR|global")
        wait_state(lambda s: not s["samplepacket"] and not s["port_sample"] and not s["drop_monitor"],
                   "all telemetry objects removed")
    finally:
        stop(proc)


def main(driver, exporter):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        sock = path / "redis.sock"
        db = path / "database_config.json"
        cfg = json.loads((ROOT / "tools/e2e/database_config.json").read_text())
        cfg["INSTANCES"]["redis"].update(unix_socket_path=str(sock), port=0)
        db.write_text(json.dumps(cfg))
        redis = subprocess.Popen(["redis-server", "--port", "0", "--unixsocket", sock,
                                  "--unixsocketperm", "700", "--dir", path, "--save", "",
                                  "--notify-keyspace-events", "KEA", "--loglevel", "warning"])
        try:
            wait_for(sock.exists, "private Redis")
            if driver in ("--sai-tests", "--isolated-tests"):
                subprocess.run([exporter], env=dict(os.environ, SD_TEST_DB_CONFIG=str(db)), check=True, timeout=50)
                return

            def cli(index, *args):
                subprocess.run(["redis-cli", "-s", sock, "-n", str(index), *args],
                               check=True, stdout=subprocess.DEVNULL, timeout=5)
            test(db, path, driver, exporter, cli)
        finally:
            stop(redis)


if __name__ == "__main__":
    main(*sys.argv[1:])
