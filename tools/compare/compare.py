#!/usr/bin/env python3
"""Compare switch-driver's programmed state with what orchagent put in ASIC_DB.

Shadow mode runs switch-driver next to orchagent on the same APPL_DB/CONFIG_DB.
Both sides are reduced to the same normalized facts (names instead of OIDs) and
diffed. Known, expected differences are filtered by an allowlist.

Usage:
  compare.py --driver sd.json --redis "docker exec clab-fabric-spine1 redis-cli"
  compare.py --driver sd.json --asic asic.json         # saved with --save-asic
  compare.py ... --allow extra-allow.txt --verbose

Exit status: 0 when all differences are allowlisted, 1 otherwise, 2 on usage errors.
"""
import argparse
import ipaddress
import json
import re
import shlex
import subprocess
import sys
from collections import Counter

# Expected differences between orchagent and switch-driver.
DEFAULT_ALLOW = [
    r"^route (0\.0\.0\.0/0|::/0) ",   # orchagent's default drop routes
    r"^route fe80:",                   # IPv6 link-local subnet and ip2me routes
    r"^route ff[0-9a-f]{2}:",          # IPv6 multicast
    r"nonport",                        # loopback / VLAN router interfaces and what uses them
    r"^trap SAI_HOSTIF_TRAP_TYPE_SAMPLEPACKET ",  # sFlow genetlink path, not in scope
]

DUMP_LUA = """
local r = {}
for _, pattern in ipairs(ARGV) do
  for _, k in ipairs(redis.call('KEYS', pattern)) do
    local h = redis.call('HGETALL', k)
    local t = {}
    for i = 1, #h, 2 do t[h[i]] = h[i + 1] end
    r[k] = t
  end
end
return cjson.encode(r)
"""

TRAP_NAMES = {
    "arp_req": "ARP_REQUEST", "arp_resp": "ARP_RESPONSE",
    "igmp_query": "IGMP_TYPE_QUERY", "igmp_leave": "IGMP_TYPE_LEAVE",
    "igmp_v1_report": "IGMP_TYPE_V1_REPORT", "igmp_v2_report": "IGMP_TYPE_V2_REPORT",
    "igmp_v3_report": "IGMP_TYPE_V3_REPORT", "sample_packet": "SAMPLEPACKET",
    "switch_cust_range": "SWITCH_CUSTOM_RANGE_BASE", "router_custom_range": "ROUTER_CUSTOM_RANGE_BASE",
    "neigh_discovery": "IPV6_NEIGHBOR_DISCOVERY", "mld_v1_v2": "IPV6_MLD_V1_V2",
    "mld_v1_report": "IPV6_MLD_V1_REPORT", "mld_v1_done": "IPV6_MLD_V1_DONE",
    "src_nat_miss": "SNAT_MISS", "dest_nat_miss": "DNAT_MISS",
}
METER = {"packets": "PACKETS", "bytes": "BYTES"}
MODE = {"sr_tcm": "SR_TCM", "tr_tcm": "TR_TCM", "storm": "STORM_CONTROL"}
QOS_PORT_ATTRS = {
    "SAI_PORT_ATTR_QOS_DSCP_TO_TC_MAP": "dscp_to_tc",
    "SAI_PORT_ATTR_QOS_TC_TO_QUEUE_MAP": "tc_to_queue",
    "SAI_PORT_ATTR_QOS_TC_TO_PRIORITY_GROUP_MAP": "tc_to_pg",
    "SAI_PORT_ATTR_QOS_PFC_PRIORITY_TO_QUEUE_MAP": "pfc_to_queue",
}
# key field, value field of sai_qos_map_t per map type
QOS_MAP_FIELDS = {
    "dscp_to_tc": ("dscp", "tc"),
    "tc_to_queue": ("tc", "qidx"),
    "tc_to_pg": ("tc", "pg"),
    "pfc_to_queue": ("prio", "qidx"),
}
NULL_OID = "oid:0x0"


def prefix(p):
    return str(ipaddress.ip_network(p, strict=False))


def strip(v, enum_prefix):
    return v[len(enum_prefix):] if v.startswith(enum_prefix) else v


def fmt_map(entries):
    return "{" + ",".join(f"{k}:{v}" for k, v in sorted(entries.items(), key=lambda kv: int(kv[0]))) + "}"


def fmt_policer(meter, mode, cir, cbs, red):
    return f"{meter}/{mode}/{cir}/{cbs}/{red}"


def fmt_wred(ecn, colors):
    parts = [f"ecn={ecn}"]
    for name, (en, mn, mx, prob) in colors:
        parts.append(f"{name}=" + (f"{mn}-{mx}@{prob}" if en else "off"))
    return " ".join(parts)


def fmt_sched(typ, weight):
    return typ if typ == "STRICT" else f"{typ}/{weight}"


# ---------------------------------------------------------------- ASIC_DB side

def collect(redis_cmd, save=None):
    base = shlex.split(redis_cmd)

    def dump(db, *patterns):
        out = subprocess.run(base + ["-n", str(db), "--raw", "EVAL", DUMP_LUA, "0", *patterns],
                             check=True, capture_output=True, text=True).stdout.strip()
        return json.loads(out) if out else {}

    data = {"asic": dump(1, "ASIC_STATE:*"),
            "counters": dump(2, "COUNTERS_PORT_NAME_MAP", "COUNTERS_QUEUE_NAME_MAP")}
    if save:
        with open(save, "w") as f:
            json.dump(data, f, indent=1, sort_keys=True)
    return data


def normalize_asic(data):
    objs = {}
    for key, attrs in data["asic"].items():
        _, otype, oid = key.split(":", 2)
        objs.setdefault(strip(otype, "SAI_OBJECT_TYPE_"), {})[oid] = attrs or {}
    counters = data.get("counters", {})
    port_names = {oid: name for name, oid in counters.get("COUNTERS_PORT_NAME_MAP", {}).items()}
    queue_names = {oid: name.replace(":", "|") for name, oid in counters.get("COUNTERS_QUEUE_NAME_MAP", {}).items()}
    get = lambda t: objs.get(t, {})
    facts = {}

    def add(kind, key, value=""):
        facts[f"{kind} {key}"] = value

    rifs = {}
    for oid, a in get("ROUTER_INTERFACE").items():
        if a.get("SAI_ROUTER_INTERFACE_ATTR_TYPE") == "SAI_ROUTER_INTERFACE_TYPE_PORT":
            rifs[oid] = port_names.get(a.get("SAI_ROUTER_INTERFACE_ATTR_PORT_ID"), "unknown-port")
            add("rif", rifs[oid])
        else:
            rifs[oid] = "nonport:" + strip(a.get("SAI_ROUTER_INTERFACE_ATTR_TYPE", "?"), "SAI_ROUTER_INTERFACE_TYPE_")
            add("rif", rifs[oid] + ":" + oid)

    nexthops = {}
    for oid, a in get("NEXT_HOP").items():
        k = f"{rifs.get(a.get('SAI_NEXT_HOP_ATTR_ROUTER_INTERFACE_ID'), 'nonport')}|{a.get('SAI_NEXT_HOP_ATTR_IP')}"
        nexthops[oid] = k
        add("nexthop", k)

    groups = {oid: [] for oid in get("NEXT_HOP_GROUP")}
    for a in get("NEXT_HOP_GROUP_MEMBER").values():
        g = a.get("SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_GROUP_ID")
        groups.setdefault(g, []).append(nexthops.get(a.get("SAI_NEXT_HOP_GROUP_MEMBER_ATTR_NEXT_HOP_ID"), "?"))
    groups = {oid: ",".join(sorted(m)) for oid, m in groups.items()}

    for key, a in get("NEIGHBOR_ENTRY").items():
        e = json.loads(key)
        add("neighbor", f"{rifs.get(e['rif'], 'nonport')}|{e['ip']}",
            a.get("SAI_NEIGHBOR_ENTRY_ATTR_DST_MAC_ADDRESS", "").lower())

    for key, a in get("ROUTE_ENTRY").items():
        e = json.loads(key)
        action = a.get("SAI_ROUTE_ENTRY_ATTR_PACKET_ACTION", "SAI_PACKET_ACTION_FORWARD")
        nh = a.get("SAI_ROUTE_ENTRY_ATTR_NEXT_HOP_ID", NULL_OID)
        if action == "SAI_PACKET_ACTION_DROP":
            target = "drop"
        elif nh in rifs:
            target = "rif " + rifs[nh]
        elif nh in nexthops:
            target = "nexthop " + nexthops[nh]
        elif nh in groups:
            target = "nhg " + groups[nh]
        else:
            target = "cpu"  # the CPU port is not in ASIC_DB by name
        add("route", prefix(e["dest"]), target)

    policers = {}
    for oid, a in get("POLICER").items():
        policers[oid] = fmt_policer(strip(a.get("SAI_POLICER_ATTR_METER_TYPE", ""), "SAI_METER_TYPE_"),
                                    strip(a.get("SAI_POLICER_ATTR_MODE", ""), "SAI_POLICER_MODE_"),
                                    a.get("SAI_POLICER_ATTR_CIR", "0"), a.get("SAI_POLICER_ATTR_CBS", "0"),
                                    strip(a.get("SAI_POLICER_ATTR_RED_PACKET_ACTION", "SAI_PACKET_ACTION_FORWARD"),
                                          "SAI_PACKET_ACTION_"))
    trap_groups = {}
    for oid, a in get("HOSTIF_TRAP_GROUP").items():
        pol = a.get("SAI_HOSTIF_TRAP_GROUP_ATTR_POLICER", NULL_OID)
        trap_groups[oid] = f"queue={a.get('SAI_HOSTIF_TRAP_GROUP_ATTR_QUEUE', '0')} policer={policers.get(pol, 'none')}"
    for a in get("HOSTIF_TRAP").values():
        add("trap", a.get("SAI_HOSTIF_TRAP_ATTR_TRAP_TYPE", "?"),
            f"action={strip(a.get('SAI_HOSTIF_TRAP_ATTR_PACKET_ACTION', ''), 'SAI_PACKET_ACTION_')} "
            f"prio={a.get('SAI_HOSTIF_TRAP_ATTR_TRAP_PRIORITY', '0')} "
            + trap_groups.get(a.get("SAI_HOSTIF_TRAP_ATTR_TRAP_GROUP"), "queue=0 policer=none"))

    qos_maps = {}
    for oid, a in get("QOS_MAP").items():
        typ = {"SAI_QOS_MAP_TYPE_DSCP_TO_TC": "dscp_to_tc", "SAI_QOS_MAP_TYPE_TC_TO_QUEUE": "tc_to_queue",
               "SAI_QOS_MAP_TYPE_TC_TO_PRIORITY_GROUP": "tc_to_pg",
               "SAI_QOS_MAP_TYPE_PFC_PRIORITY_TO_QUEUE": "pfc_to_queue"}.get(a.get("SAI_QOS_MAP_ATTR_TYPE"))
        if not typ:
            continue
        kf, vf = QOS_MAP_FIELDS[typ]
        lst = json.loads(a.get("SAI_QOS_MAP_ATTR_MAP_TO_VALUE_LIST", '{"list":[]}')).get("list", [])
        qos_maps[oid] = fmt_map({str(e["key"][kf]): str(e["value"][vf]) for e in lst})
    for oid, a in get("PORT").items():
        name = port_names.get(oid)
        if not name:
            continue
        for attr, typ in QOS_PORT_ATTRS.items():
            m = a.get(attr, NULL_OID)
            if m != NULL_OID:
                add("port_qos", f"{name} {typ}", qos_maps.get(m, "?"))
        pfc = a.get("SAI_PORT_ATTR_PRIORITY_FLOW_CONTROL")
        if pfc not in (None, "0"):
            add("port_qos", f"{name} pfc", pfc)

    scheds = {}
    for oid, a in get("SCHEDULER").items():
        scheds[oid] = fmt_sched(strip(a.get("SAI_SCHEDULER_ATTR_SCHEDULING_TYPE", ""), "SAI_SCHEDULING_TYPE_"),
                                a.get("SAI_SCHEDULER_ATTR_SCHEDULING_WEIGHT", "1"))
    uses = Counter()
    for t, attr in (("SCHEDULER_GROUP", "SAI_SCHEDULER_GROUP_ATTR_SCHEDULER_PROFILE_ID"),
                    ("QUEUE", "SAI_QUEUE_ATTR_SCHEDULER_PROFILE_ID")):
        for a in get(t).values():
            s = a.get(attr, NULL_OID)
            if s in scheds:
                uses[scheds[s]] += 1
    for s, n in uses.items():
        add("scheduler_uses", s, str(n))

    wreds = {}
    for oid, a in get("WRED").items():
        colors = []
        for c in ("GREEN", "YELLOW", "RED"):
            colors.append((c.lower(), (a.get(f"SAI_WRED_ATTR_{c}_ENABLE") == "true",
                                       a.get(f"SAI_WRED_ATTR_{c}_MIN_THRESHOLD", "0"),
                                       a.get(f"SAI_WRED_ATTR_{c}_MAX_THRESHOLD", "0"),
                                       a.get(f"SAI_WRED_ATTR_{c}_DROP_PROBABILITY", "100"))))
        wreds[oid] = fmt_wred(strip(a.get("SAI_WRED_ATTR_ECN_MARK_MODE", "SAI_ECN_MARK_MODE_NONE"),
                                    "SAI_ECN_MARK_MODE_"), colors)
    # Per queue when every WRED queue has a name in COUNTERS_QUEUE_NAME_MAP, else counts.
    wred_queues = [(oid, wreds[w]) for oid, a in get("QUEUE").items()
                   if (w := a.get("SAI_QUEUE_ATTR_WRED_PROFILE_ID", NULL_OID)) in wreds]
    per_queue = all(oid in queue_names for oid, _ in wred_queues)
    if per_queue:
        for oid, w in wred_queues:
            add("queue_wred", queue_names[oid], w)
    else:
        for w, n in Counter(w for _, w in wred_queues).items():
            add("wred_uses", w, str(n))
    return facts, per_queue


# ----------------------------------------------------------- switch-driver side

def normalize_driver(d, per_queue_wred):
    facts = {}

    def add(kind, key, value=""):
        facts[f"{kind} {key}"] = value

    for k in d.get("rif", {}):
        add("rif", k)
    for k in d.get("nexthop", {}):
        add("nexthop", k)
    for k, n in d.get("neighbor", {}).items():
        add("neighbor", k, n["mac"].lower())
    for k, r in d.get("route", {}).items():
        t = r["target"]
        add("route", prefix(k), t if t in ("cpu", "drop") else f"{t} {r['key']}")

    policers = {k: fmt_policer(METER.get(p["meter_type"], p["meter_type"]), MODE.get(p["mode"], p["mode"]),
                               p["cir"], p["cbs"], p["red_action"].upper())
                for k, p in d.get("policer", {}).items()}
    groups = {k: f"queue={g['queue']} policer={policers.get(g['policer'], 'none')}"
              for k, g in d.get("trap_group", {}).items()}
    for k, t in d.get("trap", {}).items():
        add("trap", "SAI_HOSTIF_TRAP_TYPE_" + TRAP_NAMES.get(k, k.upper()),
            f"action={t['action'].upper()} prio={t['priority']} " + groups.get(t["group"], "queue=0 policer=none"))

    maps = {k: fmt_map({str(a): str(b) for a, b in m["entries"].items()}) for k, m in d.get("qos_map", {}).items()}
    for port, pq in d.get("port_qos", {}).items():
        for typ, key in pq["maps"].items():
            add("port_qos", f"{port} {typ}", maps.get(key, "?"))
        if pq["pfc_mask"]:
            add("port_qos", f"{port} pfc", str(pq["pfc_mask"]))

    scheds = {k: fmt_sched(s["type"], s["weight"]) for k, s in d.get("scheduler", {}).items()}
    wreds = {}
    for k, w in d.get("wred", {}).items():
        ecn = w["ecn"].replace("ecn_", "").upper() if w["ecn"] != "ecn_none" else "NONE"
        wreds[k] = fmt_wred(ecn, [(c, (w[c]["enable"], str(w[c]["min"]), str(w[c]["max"]), str(w[c]["prob"])))
                                  for c in ("green", "yellow", "red")])
    uses, wred_uses = Counter(), Counter()
    for k, q in d.get("queue", {}).items():
        if q["scheduler"]:
            uses[scheds[q["scheduler"]]] += 1
        if q["wred"]:
            if per_queue_wred:
                add("queue_wred", k, wreds[q["wred"]])
            else:
                wred_uses[wreds[q["wred"]]] += 1
    for s, n in uses.items():
        add("scheduler_uses", s, str(n))
    for w, n in wred_uses.items():
        add("wred_uses", w, str(n))
    return facts


def fact_line(key, value):
    return f"{key} {value}".rstrip()


def compare(asic, driver, allow):
    pats = [re.compile(p) for p in allow]
    allowed = lambda line: any(p.search(line) for p in pats)
    diffs, ignored = [], []
    for key in sorted(set(asic) | set(driver)):
        if key not in driver:
            entry = ("only-in-asic", fact_line(key, asic[key]))
        elif key not in asic:
            entry = ("only-in-driver", fact_line(key, driver[key]))
        elif asic[key] != driver[key]:
            entry = ("differs", f"{key}: asic={asic[key]!r} driver={driver[key]!r}")
        else:
            continue
        (ignored if allowed(entry[1]) else diffs).append(entry)
    return diffs, ignored


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--driver", required=True, help="switch-driver --dump-json output")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--redis", help='redis-cli command for the node, e.g. "docker exec spine1 redis-cli"')
    src.add_argument("--asic", help="ASIC_DB snapshot saved with --save-asic")
    ap.add_argument("--save-asic", help="also save the collected snapshot here")
    ap.add_argument("--allow", action="append", default=[], help="file with extra allowlist regexes, one per line")
    ap.add_argument("--verbose", "-v", action="store_true", help="also print allowlisted differences")
    args = ap.parse_args()

    if args.redis:
        data = collect(args.redis, args.save_asic)
    else:
        with open(args.asic) as f:
            data = json.load(f)
    with open(args.driver) as f:
        driver_json = json.load(f)

    allow = list(DEFAULT_ALLOW)
    for path in args.allow:
        with open(path) as f:
            allow += [l.strip() for l in f if l.strip() and not l.startswith("#")]

    asic, per_queue = normalize_asic(data)
    driver = normalize_driver(driver_json, per_queue)
    diffs, ignored = compare(asic, driver, allow)

    kinds = Counter(k.split(" ", 1)[0] for k in asic)
    print("asic facts:   " + ", ".join(f"{k}={n}" for k, n in sorted(kinds.items())))
    kinds = Counter(k.split(" ", 1)[0] for k in driver)
    print("driver facts: " + ", ".join(f"{k}={n}" for k, n in sorted(kinds.items())))
    for what, line in diffs:
        print(f"DIFF    {what:15} {line}")
    if args.verbose:
        for what, line in ignored:
            print(f"allowed {what:15} {line}")
    print(f"RESULT: {len(diffs)} differences, {len(ignored)} allowlisted")
    return 1 if diffs else 0


if __name__ == "__main__":
    sys.exit(main())
