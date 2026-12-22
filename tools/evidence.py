"""Run the built tests and measure the *local*, isolated producer-to-feedback path."""
import argparse
import datetime
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from route_feedback_db import private_db


def measure(build, count):
    # Includes starting sd-appl-write and observing the result with redis-cli.
    # A user-visible turnaround metric, not ASIC programming latency.
    delays = []
    with private_db(build / "switch-driver", build / "sd-appl-write") as lab:
        with lab.run("--mode", "normal"):
            lab.await_state("SD_ROUTE_PROGRESS", sequence=0)
            proc = Path("/proc") / str(lab.proc.pid)

            def cpu():
                ticks = (proc / "stat").read_text().split()
                return sum(map(int, ticks[13:15])) / os.sysconf("SC_CLK_TCK")

            def commands():
                return int(re.search(r"total_commands_processed:(\d+)", lab.cli(0,"INFO","stats"))[1])

            before = commands()
            initial_cpu, start = cpu(), time.perf_counter()
            for i in range(count):
                prefix = f"198.18.{i//256}.{i%256}/32"
                begin = time.perf_counter()
                lab.write("ROUTE_TABLE", prefix, "protocol=static", "blackhole=true")
                while lab.cli(14, "HGET", "SD_ROUTE_FEEDBACK:" + prefix, "phase") != "ready":
                    lab.check_driver()
                    if time.perf_counter() - begin > 5:
                        raise RuntimeError("missing route response")
                delays.append((time.perf_counter()-begin)*1000)
            elapsed = time.perf_counter()-start
            used = cpu() - initial_cpu
            total = commands() - before
            rss = int(re.search(r"VmHWM:\s+(\d+)", (proc/'status').read_text())[1])/1024
    delays.sort()
    rows = [
        ("samples", "顺序黑洞路由样本", count, "条"),
        ("p50", "本地命令至回执 P50", delays[math.ceil(count*.5)-1], "ms"),
        ("p99", "本地命令至回执 P99", delays[math.ceil(count*.99)-1], "ms"),
        ("rss", "驱动峰值常驻内存", rss, "MiB"),
        ("cpu", "驱动单核 CPU 占用", used/elapsed*100, "%"),
        ("commands", "Redis 命令总数（含探测）", total, "次"),
    ]
    return {k: dict(label=label, value=round(value, 3), unit=unit) for k,label,value,unit in rows}


def collect(build, out, samples):
    out.mkdir(parents=True, exist_ok=True)
    junit = out/"ctest.xml"
    junit.unlink(missing_ok=True)
    rc = subprocess.run(["ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error",
                         "--test-output-size-passed", "1048576", "--output-junit", junit]).returncode
    cases = ET.parse(junit).findall(".//testcase")
    tests, routes, telemetry, features = [], [], [], {}
    for case in cases:
        name = case.attrib["name"]
        status = "fail" if case.find("failure") is not None else (
            "skip" if case.find("skipped") is not None else "pass")
        tests.append(dict(name=name, status=status, detail=case.get("time","")+" s"))
        if status != "pass":
            continue
        log = case.findtext("system-out", "")
        if name == "route_feedback_db":
            pattern = r"^(192\.168\.0\.0/24) (\w+) generation \d+ sequence (\d+) active (\d+) / (\d+)$"
            for prefix, phase, seq, active, requested in re.findall(pattern, log, re.M):
                if routes and int(seq) <= routes[-1]["sequence"]:
                    break  # restart starts a different epoch
                routes.append(dict(prefix=prefix, phase=phase, sequence=int(seq),
                                   active=int(active), requested=int(requested), reason="SWSS + Fake"))
            for key in ("routing","ecmp","feedback"):
                features[key] = {"stage":"software"}
        if name == "sai" and "AuditKnownRoutes" in log:
            features["audit"] = {"stage":"virtual"}
        if name == "restore":
            features["warm"] = {"stage":"partial"}
        if name == "telemetry_udp":
            for kind, pattern, label, key in [
                ("NetFlow V9", r"lo -> \S+: (\d+) NetFlow v9 records", "入出双向，IPv4 与 IPv6 回环", "netflow"),
                ("Drop JSON", r"lo -> \S+: (\d+) drop classes", "三种丢包原因，VXLAN 内外层头，回环", "drop")]:
                count = sum(map(int, re.findall(pattern, log)))
                if count:
                    telemetry.append(dict(type=kind, description=label, count=count, status="pass"))
                    features[key] = {"stage":"software"}
    full = any(t["name"]=="route_feedback_db" for t in tests)
    if full and not rc and (not routes or len(telemetry) != 2):
        raise RuntimeError("Incomplete test logs: missing route transitions or telemetry counts")
    version = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, text=True).strip()
    if subprocess.check_output(["git","status","--porcelain"], cwd=ROOT):
        version += "+local"
    data = dict(version=version, captured=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                environment="私有 Redis · Fake 转发 · 虚拟 SAI · 回环 UDP" if full else "Lite · Fake · 回环 UDP",
                tests=tests, routes=routes, telemetry=telemetry, features=features, metrics={})
    if not rc and full and samples:
        data["metrics"] = measure(build, samples)
    target = out/"evidence.json"
    target.write_text(json.dumps(data, indent=2, ensure_ascii=False)+"\n", encoding='utf-8')
    print(target)
    return rc


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--out", type=Path, default=Path("build/review"))
    ap.add_argument("--samples", type=int, default=100)
    a = ap.parse_args()
    if not 0 <= a.samples <= 4096:
        ap.error("samples must be between 0 and 4096")
    sys.exit(collect(a.build.resolve(), a.out.resolve(), a.samples))
