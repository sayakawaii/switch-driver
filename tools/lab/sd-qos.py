#!/usr/bin/env python3
"""Summarise QoS objects in a switch-driver JSON dump (replace mode has no ASIC_DB)."""
import json
import sys

d = json.load(open(sys.argv[1] if len(sys.argv) > 1 else "/var/log/swss/switch-driver.json"))
print({k: len(d.get(k, {})) for k in ("qos_map", "scheduler", "wred", "queue", "port_qos", "trap")})
for name, pq in sorted(d.get("port_qos", {}).items()):
    print(name, pq)
