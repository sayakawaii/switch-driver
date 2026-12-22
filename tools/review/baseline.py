#!/usr/bin/env python3
"""Export minimal SONiC build metadata offline, plus an optional private comparison snapshot."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

sys.dont_write_bytecode = True
from model import FORMAT, asic_snapshot, evidence, load, now, text


def git(root, *args):
    # No fetches (including lazy promisor fetches) and no remote URLs in output.
    env = {**os.environ, "GIT_ALLOW_PROTOCOL": "", "GIT_NO_LAZY_FETCH": "1",
           "GIT_OPTIONAL_LOCKS": "0", "GIT_TERMINAL_PROMPT": "0"}
    return subprocess.check_output(["git", "-C", root, *args], env=env,
                                   timeout=15, text=True, stderr=subprocess.DEVNULL).strip()


def header_version(path):
    content = path.read_text(encoding="utf-8")
    digits = []
    for part in ("MAJOR", "MINOR", "REVISION"):
        match = re.search(r"^\s*#define\s+SAI_" + part + r"\s+(\d+)\b", content, re.M)
        if not match:
            raise ValueError(f"SAI_{part} was not found in the version header")
        digits.append(str(int(match[1])))
    return ".".join(digits)


def manifest(args):
    result = dict(format=FORMAT, captured=now(), scenario=text(args.scenario),
                  declared_sai=text(args.sai), components={})
    if args.repo:
        result["commit"] = git(args.repo, "rev-parse", "--verify", "HEAD")
        names = ("sonic-swss", "sonic-swss-common", "sonic-sairedis", "sonic-frr")
        for name in names:
            path = "src/" + name
            row = git(args.repo, "ls-tree", "HEAD", "--", path)
            if row.startswith("160000 commit "):
                result["components"][name] = row.split()[2]
        sairedis = args.repo / "src" / "sonic-sairedis"
        pin = result["components"].get("sonic-sairedis")
        if pin and (sairedis / ".git").exists():
            row = git(sairedis, "ls-tree", pin, "--", "SAI")
            if row.startswith("160000 commit "):
                result["components"]["SAI"] = row.split()[2]
    if args.sai_header:
        result["header_sai"] = header_version(args.sai_header)
    if args.snapshot:
        result["snapshot"] = asic_snapshot(load(args.snapshot))
    if args.evidence:
        result["evidence"] = evidence(load(args.evidence), args.include_details)
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True, help="new JSON file, keep inside private workspace")
    p.add_argument("--repo", type=Path, help="local sonic-buildimage checkout")
    p.add_argument("--sai", default="", help="reported version, not treated as verified")
    p.add_argument("--sai-header", type=Path, help="saiversion.h from the target build")
    p.add_argument("--scenario", default="", help="public-safe identifier of the input/topology snapshot")
    p.add_argument("--snapshot", type=Path, help="optional ASIC_DB snapshot, retains private facts in output")
    p.add_argument("--evidence", type=Path, help="sanitized evidence as documented in docs/comparison.md")
    p.add_argument("--include-details", action="store_true", help="retain private test details and route keys")
    args = p.parse_args()
    if not any((args.repo, args.sai, args.sai_header, args.snapshot, args.evidence)):
        p.error("provide at least one baseline source")
    try:
        data = manifest(args)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        # Never overwrite input data or an earlier export.
        fd = os.open(args.out, os.O_CREAT | os.O_WRONLY | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False, indent=2)
            f.write("\n")
    except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError, AttributeError) as e:
        p.error(str(e))
    print(f"Wrote {args.out}. Keep baseline files private.")


if __name__ == "__main__":
    main()
