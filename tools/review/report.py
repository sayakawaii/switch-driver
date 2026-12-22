#!/usr/bin/env python3
"""Build a self-contained Chinese SONiC comparison report. No browser/server needed to generate it."""
import argparse
import base64
import hashlib
import html
import json
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile

sys.dont_write_bytecode = True
from model import HERE, baseline, compare_pair, evidence, load, now, text


def make_report(args):
    raw = {k: load(getattr(args, k)) if getattr(args, k) else None
           for k in ("upstream", "team", "driver")}
    if args.demo:
        if any(v is not None for v in raw.values()):
            raise ValueError("--demo cannot mix simulated and imported snapshots")
        raw["upstream"] = load(HERE.parent / "compare/testdata/asic_orchagent.json")
        raw["driver"] = load(HERE / "demo.json")
    nodes, facts = {}, {}
    for name, snapshot in raw.items():
        scenario = ("demo" if args.demo else args.scenario) if snapshot is not None else ""
        nodes[name], facts[name] = baseline(snapshot, name == "driver", scenario, args.include_details)
    if args.team_sai:
        nodes["team"]["declared_sai"] = text(args.team_sai)
    if args.evidence:
        nodes["driver"]["evidence"] = evidence(load(args.evidence), args.include_details)
    pairs = [compare_pair(nodes, facts, a, b, args.include_details or args.demo)
             for a, b in [("upstream", "driver"), ("team", "driver"), ("upstream", "team")]]
    return dict(format="sd-report-v1", generated=now(), demo=args.demo,
                details=args.include_details, nodes=nodes, pairs=pairs)


def page(report):
    script = (HERE / "report.js").read_text(encoding="utf-8")
    css = (HERE / "report.css").read_text(encoding="utf-8")
    script_hash = base64.b64encode(hashlib.sha256(script.encode()).digest()).decode()
    data = json.dumps(report, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    data = data.replace("<", "\\u003c").replace(">", "\\u003e").replace("&", "\\u0026")
    labels = dict(upstream="原版 SONiC", team="团队版本", driver="Switch Driver")
    fallback = ["<h1>SONiC 转发对比</h1>", "<p>模拟快照</p>" if report["demo"] else "<p>离线快照</p>"]
    for pair in report["pairs"]:
        if pair["state"] == "compared":
            c = pair["counts"]
            diff = c["changed"] + c["left"] + c["right"]
            fallback.append(f'<p>{labels[pair["a"]]} / {labels[pair["b"]]}　'
                            f'一致 {c["same"]}　差异 {diff}　豁免 {c["exempt"]}</p>')
    for t in report["nodes"]["driver"]["evidence"]["tests"]:
        fallback.append(f'<p>{html.escape(t["name"])}　{t["status"]}</p>')
    return f"""<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="sd-report" content="1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'sha256-{script_hash}'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SONiC 转发对比 · Switch Driver</title>
<style>{css}</style></head>
<body>
<noscript><main>{''.join(fallback)}<p>下载报告后在浏览器中打开，可查看全部对比数据。</p></main></noscript>
<div id="app"></div>
<script type="application/json" id="payload">{data}</script>
<script>{script}</script>
</body></html>
"""


def save(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile("w", encoding="utf-8", newline="\n", dir=path.parent, delete=False) as out:
        out.write(value)
    Path(out.name).replace(path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, default=Path("build/review"))
    p.add_argument("--demo", action="store_true", help="simulate two snapshots with one injected ECMP mismatch")
    for key in ("upstream", "team"):
        p.add_argument("--" + key, type=Path, help="ASIC_DB snapshot or manifest produced by baseline.py")
    p.add_argument("--driver", type=Path, help="switch-driver --dump-json snapshot")
    p.add_argument("--scenario", default="", help="common scenario id for raw snapshots only")
    p.add_argument("--team-sai", default="", help="reported SAI version, unverified")
    p.add_argument("--evidence", type=Path, help="driver test, route, telemetry and metric evidence")
    p.add_argument("--include-details", action="store_true", help="include private diff samples, route keys, details")
    p.add_argument("--strict", action="store_true", help="return 1 for incomplete paired inputs, differences or failed tests")
    args = p.parse_args()
    if not any((args.upstream, args.team, args.driver, args.evidence, args.demo)):
        p.error("provide at least one input or --demo")
    try:
        output = (args.out / "index.html", args.out / "report.json")
        for source in (args.upstream, args.team, args.driver, args.evidence):
            if source and source.resolve() in [path.resolve() for path in output]:
                raise ValueError("input would be overwritten")
        report = make_report(args)
        rendered = page(report)
        save(output[1], json.dumps(report, ensure_ascii=False, allow_nan=False, indent=2) + "\n")
        save(output[0], rendered)
    except (OSError, TypeError, ValueError, KeyError, AttributeError, OverflowError) as exc:
        p.error(str(exc))
    print(f"Report: {output[0]}\nSummary: {output[1]}")
    if args.strict:
        inputs = {"driver"}
        if args.upstream:
            inputs.add("upstream")
        if args.team:
            inputs.add("team")
        if args.demo or len(inputs) < 2 or not args.driver:
            return 1
        for pair in report["pairs"]:
            if {pair["a"], pair["b"]} <= inputs and (
                pair["state"] != "compared" or not pair["scenario_match"] or not pair["counts"]["same"]
                or any(pair["counts"][k] for k in ("left", "right", "changed"))
            ):
                return 1
        for node in report["nodes"].values():
            if any(t["status"] == "fail" for k in ("tests", "telemetry") for t in node["evidence"][k]):
                return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
