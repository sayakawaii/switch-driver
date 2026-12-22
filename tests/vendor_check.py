"""Use a deliberately mismatched library and a private DB, never a physical SDK."""
import json
from pathlib import Path
import subprocess
import sys
from route_feedback_db import private_db


def reject(command, message):
    result = subprocess.run(command, text=True, capture_output=True, timeout=10)
    if result.returncode <= 0 or message not in result.stderr:
        raise RuntimeError(f"Expected '{message}' but got {result.returncode}: {result.stderr}")


driver = Path(sys.argv[1])
if "library=vendor" not in subprocess.check_output([driver,"--sai-version"], text=True):
    raise RuntimeError("Vendor link test did not select the test library")
reject([driver, "--mode", "shadow"], "vendor SAI needs")
with private_db(driver, driver.parent/"sd-appl-write") as lab:
    directory = lab.db.parent
    desc = directory/"test-platform.json"
    profile = directory/"sai.profile"
    desc.write_text(json.dumps({"name":"stub", "chip":"stub"}))
    profile.write_text("# No vendor data\n")
    reject([driver, "--mode","replace", "--db-config", lab.db, "--platform", desc,
            "--sai-profile", profile], "SAI API mismatch")
    assert lab.cli(14,"DBSIZE") == "0"
print("PASS: vendor test double refused Shadow and mismatched ABI before table lookup")
