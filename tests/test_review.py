"""Offline regression tests for study provenance, comparison and report safety."""
import base64
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/review"
FIXTURE = ROOT / "tools/compare/testdata/asic_orchagent.json"
DEMO = TOOL / "demo.json"


def read(p):
    return json.loads(p.read_text(encoding="utf-8"))


class Review(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.tmp = Path(folder.name)

    def write(self, name, data):
        p = self.tmp / name
        p.write_text(json.dumps(data), encoding="utf-8")
        return p

    def run_tool(self, tool, *args, code=0):
        r = subprocess.run([sys.executable, "-B", TOOL / tool, *args], cwd=self.tmp,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", timeout=20)
        self.assertEqual(r.returncode, code, msg=r.stderr + r.stdout)

    def report(self, *args, code=0):
        dest = self.tmp / "results"
        self.run_tool("report.py", "--out", dest, *args, code=code)
        if code != 2:
            return read(dest / "report.json")

    def baseline(self, *args, code=0):
        p = self.tmp / "baseline.json"
        self.run_tool("baseline.py", "--out", p, *args, code=code)
        return p

    def matching_driver(self):
        data = read(DEMO)
        data["route"]["192.168.0.0/24"] = {"target": "nhg", "key": "Ethernet0|10.0.0.1,Ethernet4|10.0.0.3"}
        return self.write("driver.json", data)

    def test_demo_is_explicit_and_strict_cannot_pass(self):
        data = self.report("--demo", "--team-sai", "16.1", "--strict", code=1)
        self.assertTrue(data["demo"])
        self.assertEqual(data["nodes"]["team"]["declared_sai"], "16.1")
        self.assertEqual(data["nodes"]["team"]["header_sai"], "")
        self.assertFalse(data["nodes"]["team"]["snapshot"])
        self.assertEqual(data["pairs"][0]["counts"], dict(changed=1, same=20, exempt=3, left=0, right=0))
        self.assertEqual(data["pairs"][1]["state"], "missing")
        self.report("--demo", "--team", FIXTURE, code=2)

    def test_gitlab_offline_baseline_without_private_paths_or_remote(self):
        git = ["git", "-C", self.tmp, "-c", "user.name=test", "-c", "user.email=lab@example.test"]
        subprocess.run(git + ["init", "-q"], check=True)
        subprocess.run(git + ["remote", "add", "origin", "https://private.invalid/private.git"], check=True)
        pin = "a" * 40
        subprocess.run(git + ["update-index", "--add", "--cacheinfo", "160000", pin, "src/sonic-swss"], check=True)
        subprocess.run(git + ["commit", "-qm", "test fixture"], check=True)
        header = self.tmp / "saiversion.h"
        header.write_text("#define SAI_MAJOR 1\n#define SAI_MINOR 16\n#define SAI_REVISION 1\n")
        p = self.baseline("--repo", self.tmp, "--sai", "16.1", "--sai-header", header)
        raw = read(p)
        self.assertEqual(raw["declared_sai"], "16.1")
        self.assertEqual(raw["header_sai"], "1.16.1")
        self.assertEqual(raw["components"]["sonic-swss"], pin)
        self.assertNotIn("snapshot", raw)
        self.assertNotIn("private.invalid", p.read_text())
        self.assertNotIn(self.tmp.name, p.read_text())
        self.baseline("--sai", "unexpected", code=2)
        self.assertEqual(raw, read(p))

    def test_three_way_and_privacy(self):
        team = self.baseline("--snapshot", FIXTURE, "--scenario", "leaf1")
        base = ["--upstream", FIXTURE, "--team", team, "--driver", self.matching_driver(), "--strict"]
        data = self.report(*base, "--scenario", "leaf1")
        self.assertEqual([p["counts"]["same"] for p in data["pairs"]], [21, 21, 24])
        self.assertEqual(data["pairs"][2]["counts"]["exempt"], 0)
        self.assertNotIn("192.168.", json.dumps(data))
        self.assertNotIn("fe80", json.dumps(data))
        self.assertNotIn("oid:", json.dumps(data))
        data = self.report(*base, "--scenario", "leaf2", code=1)
        self.assertEqual(data["pairs"][1]["state"], "incompatible")
        self.report(*base, code=1)  # raw snapshots lack a scenario
        data = self.report("--team", team, "--driver", DEMO, "--scenario", "leaf1", "--include-details")
        self.assertIn("192.168.", json.dumps(data))

    def test_no_exemptions_between_sonic_builds(self):
        team = read(FIXTURE)
        default = next(k for k in team["asic"] if "0.0.0.0/0" in k)
        del team["asic"][default]
        data = self.report("--upstream", FIXTURE, "--team", self.write("team.json", team),
                           "--driver", self.matching_driver(), "--scenario", "same", "--strict", code=1)
        self.assertEqual(data["pairs"][2]["counts"]["left"], 1)
        self.assertEqual(data["pairs"][2]["counts"]["exempt"], 0)

    def test_reject_multiple_vrfs_and_malformed_fields(self):
        snapshot = read(FIXTURE)
        route = next(k for k in snapshot["asic"] if "192.168.0.0/24" in k)
        snapshot["asic"][route.replace("oid:0x3000000000001", "second")] = snapshot["asic"][route]
        self.report("--upstream", self.write("multiple.json", snapshot), code=2)
        self.report("--driver", FIXTURE, code=2)
        for value in [{"metrics": {"cpu": {"value": float("inf"), "unit": "%"}}},
                      {"routes": [{"prefix": "test", "phase": "ready", "active": -1,
                                   "requested": 2, "sequence": 1}]},
                      {"features": {"warm": {"stage": "malformed"}}}]:
            self.report("--evidence", self.write("bad.json", value), code=2)

    def test_no_script_breakout_and_unexpected_fields_suppressed(self):
        payload = '</script><script>alert("untrusted")</script>'
        evidence = self.write("evidence.json", {
            "version": payload, "captured": "2026-01-01", "password": "sensitive",
            "tests": [{"name": payload, "status": "fail", "detail": "sensitive"}],
            "metrics": {"p99": {"value": 10.12, "unit": "ms", "label": payload}},
            "routes": [{"prefix": "192.0.2.3/32", "phase": "pending", "active": 0,
                        "requested": 2, "sequence": 1, "reason": "sensitive"}],
            "features": {"feedback": {"stage": "software", "owner": "sensitive"}},
            "telemetry": [{"type": "v9", "description": "loopback", "count": 2, "status": "pass"}]})
        summary = self.report("--upstream", FIXTURE, "--driver", self.matching_driver(),
                              "--scenario", "steady", "--evidence", evidence, "--strict", code=1)
        page = (self.tmp / "results/index.html").read_text(encoding="utf-8")
        self.assertNotIn("sensitive", page)
        self.assertNotIn("sensitive", json.dumps(summary))
        self.assertNotIn("192.0.2.3", page)
        self.assertNotIn(payload, page)
        self.assertNotIn("<script src=", page)
        self.assertIn('<meta name="sd-report" content="1">', page)
        self.assertEqual(page.count("</script>"), 2)
        script = page.split("<script>", 1)[1].split("</script>", 1)[0]
        digest = base64.b64encode(hashlib.sha256(script.encode()).digest()).decode()
        self.assertIn(f"script-src 'sha256-{digest}'", page)
        embedded = re.search(r'<script type="application/json" id="payload">(.*?)</script>', page, re.S)
        self.assertEqual(json.loads(embedded.group(1)), summary)

    def test_empty_snapshot_never_counts_as_success(self):
        raw = self.write("empty.json", {"asic": {}})
        driver = self.write("driver.json", {"route": {}})
        data = self.report("--team", raw, "--driver", driver, "--scenario", "idle", "--strict", code=1)
        self.assertEqual(data["pairs"][1]["state"], "empty")


if __name__ == "__main__":
    unittest.main()
