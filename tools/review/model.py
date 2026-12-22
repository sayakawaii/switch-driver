"""Offline normalization and comparison. No live database calls."""
from collections import Counter
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "compare"))
import compare  # noqa: E402

FORMAT = "sd-baseline-v1"
KINDS = ("route", "rif", "neighbor", "nexthop", "trap", "port_qos",
         "scheduler_uses", "queue_wred", "wred_uses")
FEATURES = ("routing", "ecmp", "feedback", "audit", "copp", "qos", "netflow",
            "drop", "vlan", "vrf", "vxlan", "warm")
STAGES = ("unknown", "unsupported", "partial", "implemented", "software", "virtual", "hardware")
PHASES = ("ready", "degraded", "pending", "failed", "delete_failed", "removed", "unknown")
STATUS = ("pass", "fail", "skip")
BUCKETS = ("changed", "left", "right", "exempt", "same")


def now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def obj(d):
    if not isinstance(d, dict):
        raise ValueError("expected a JSON object")
    return d


def rows(data):
    if not isinstance(data, list):
        raise ValueError("expected an array")
    return [obj(d) for d in data]


def load(path):
    def unique(pairs):
        d = dict(pairs)
        if len(d) != len(pairs):
            raise ValueError("duplicate fields in JSON input")
        return d

    with Path(path).open(encoding="utf-8-sig") as stream:
        return obj(json.load(stream, object_pairs_hook=unique))


def text(s, limit=100):
    if not isinstance(s, str) or len(s) > limit:
        raise ValueError(f"text fields must be strings up to {limit} characters")
    return s.strip()


def choice(value, options):
    if value not in options:
        raise ValueError("expected one of " + ", ".join(options))
    return value


def count(v):
    if type(v) is not int or v < 0:
        raise ValueError("expected a non-negative integer")
    return v


def evidence(data, details=False):
    # Retain only deliberate descriptors. Never expose raw logs, packet headers,
    # route keys or extra fields through an accidental dictionary merge.
    result = {k: text(data.get(k, "")) for k in ("version", "environment", "captured")}
    metrics = result["metrics"] = {}
    for key, item in obj(data.get("metrics", {})).items():
        if not re.fullmatch("[a-zA-Z][a-zA-Z0-9_./-]{0,63}", key):
            raise ValueError("metric id must be a short identifier")
        val = obj(item)["value"]
        if type(val) not in (int, float) or not math.isfinite(val):
            raise ValueError("metric value must be finite")
        metrics[key] = dict(value=val, label=text(item.get("label", key)), unit=text(item["unit"], 24))
    result["tests"] = [
        dict(name=text(t["name"], 180), status=choice(t["status"], STATUS),
             detail=text(t.get("detail", ""), 500) if details else "")
        for t in rows(data.get("tests", []))]
    result["telemetry"] = [
        dict(type=text(t["type"]), description=text(t.get("description", ""), 200),
             count=count(t["count"]), status=choice(t["status"], STATUS))
        for t in rows(data.get("telemetry", []))]
    labels = {}
    result["routes"] = []
    for row in rows(data.get("routes", [])):
        prefix = text(row["prefix"])
        labels.setdefault(prefix, f"路由 {len(labels) + 1}")
        result["routes"].append(dict(
            prefix=prefix if details else labels[prefix], phase=choice(row["phase"], PHASES),
            active=count(row["active"]), requested=count(row["requested"]), sequence=count(row["sequence"]),
            reason=text(row.get("reason", ""), 500) if details else ""))
    result["features"] = {}
    for key, meta in obj(data.get("features", {})).items():
        choice(key, FEATURES)
        result["features"][key] = dict(
            stage=choice(obj(meta)["stage"], STAGES),
            owner=text(meta.get("owner", "")) if details else "",
            ticket=text(meta.get("ticket", "")) if details else "")
    return result


def asic_snapshot(data):
    vrfs, prefixes = set(), set()
    for key in obj(data["asic"]):
        if key.startswith("ASIC_STATE:SAI_OBJECT_TYPE_ROUTE_ENTRY:"):
            entry = json.loads(key.split(":", 2)[2])
            vrfs.add((entry.get("switch_id"), entry.get("vr")))
            p = compare.prefix(entry["dest"])
            if len(vrfs) > 1 or p in prefixes:
                raise ValueError("select one switch and its default VRF before comparison")
            prefixes.add(p)
    facts, per_queue = compare.normalize_asic(data)
    return dict(facts=facts, per_queue=per_queue)


def baseline(raw, driver=False, scenario="", details=False):
    """Separate private comparison inputs from the public projection."""
    node = dict(scenario=text(scenario), commit="", declared_sai="", header_sai="",
                components={}, evidence=evidence({}))
    facts, per_queue = None, True
    if raw is not None:
        if raw.get("format") == FORMAT:
            if driver:
                raise ValueError("use a driver --dump-json file for --driver")
            for key in ("commit", "declared_sai", "header_sai", "captured", "scenario"):
                node[key] = text(raw.get(key, ""))
            for k, v in obj(raw.get("components", {})).items():
                if k in ("sonic-swss", "sonic-swss-common", "sonic-sairedis", "SAI", "sonic-frr"):
                    node["components"][k] = text(v, 64)
            node["evidence"] = evidence(obj(raw.get("evidence", {})), details)
            snap = raw.get("snapshot")
            if snap is not None:
                facts = obj(obj(snap)["facts"])
                per_queue = snap["per_queue"]
                if type(per_queue) is not bool:
                    raise ValueError("invalid WRED scope")
                for k, v in facts.items():
                    choice(k.split(" ", 1)[0], KINDS)
                    if not isinstance(v, str):
                        raise ValueError("invalid fact")
        elif driver:
            if not any(k in raw for k in ("route", "rif", "nexthop", "neighbor", "trap", "port_qos")):
                raise ValueError("--driver expects switch-driver --dump-json")
            if len({compare.prefix(p) for p in raw.get("route", {})}) != len(raw.get("route", {})):
                raise ValueError("duplicate normalized route prefix in driver snapshot")
            facts = compare.normalize_driver(raw, True)
        else:
            snap = asic_snapshot(raw)
            facts, per_queue = snap["facts"], snap["per_queue"]
    node.update(snapshot=facts is not None, fact_count=len(facts) if facts is not None else None,
                per_queue=per_queue)
    return node, facts


def collapse_wred(facts):
    agg = Counter(v for k, v in facts.items() if k.startswith("queue_wred "))
    out = {k: v for k, v in facts.items() if not k.startswith("queue_wred ")}
    out.update({f"wred_uses {key}": str(n) for key, n in agg.items()})
    return out


def compare_pair(nodes, facts, a, b, details):
    left, right = facts[a], facts[b]
    la, lb = nodes[a]["scenario"], nodes[b]["scenario"]
    pair = dict(a=a, b=b, state="missing", scenario_match=bool(la and la == lb))
    if left is None or right is None:
        return pair
    if la and lb and la != lb:
        pair["state"] = "incompatible"
        return pair
    if not nodes[a]["per_queue"] or not nodes[b]["per_queue"]:
        left, right = collapse_wred(left), collapse_wred(right)
        pair["aggregate_wred"] = True
    if not left and not right:
        pair["state"] = "empty"
        return pair
    groups, items = {}, []
    patterns = [re.compile(p) for p in compare.DEFAULT_ALLOW]
    counts = dict.fromkeys(BUCKETS, 0)
    for key in sorted(left.keys() | right.keys()):
        kind = key.split(" ", 1)[0]
        l, r = left.get(key), right.get(key)
        if l == r:
            status = "same"
        elif r is None:
            status, line = "left", compare.fact_line(key, l)
        elif l is None:
            status, line = "right", compare.fact_line(key, r)
        else:
            status, line = "changed", f"{key}: asic={l!r} driver={r!r}"
        rule = None
        if status != "same":
            # Only apply the existing driver allowlist to pairs with a driver.
            # Never dismiss a change between two SONiC builds.
            if b == "driver":
                rule = next((i for i, p in enumerate(patterns) if p.search(line)), None)
            if rule is not None:
                status = "exempt"
            if len(items) < 500 and details:
                items.append(dict(kind=kind, status=status, key=key, left=l, right=r, rule=rule))
        counts[status] += 1
        groups.setdefault(kind, dict.fromkeys(BUCKETS, 0))[status] += 1
    pair.update(state="compared", counts=counts, groups=groups, items=items)
    return pair
