"""Exercise the exact inline node helper without Docker, root or a SONiC host."""
from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import secrets
import subprocess
import tarfile
import tempfile
import types
import unittest
from unittest.mock import MagicMock, call, patch

LAB = Path(__file__).resolve().parents[1] / "tools/lab"
HELPER = LAB / "sd-node.sh"


class NodeLifecycle(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.t = Path(temp.name)
        node = self.n = types.ModuleType("isolated_node")
        code = HELPER.read_text().split("<<'PY'\n", 1)[1].rsplit("\nPY", 1)[0]
        exec(compile(code, str(HELPER), "exec"), vars(node))
        node.ROOT = self.t / "driver"
        node.PID = node.ROOT / "shadow.pid"
        node.PROC = self.t / "proc"
        node.PROFILE = self.t / "profile"
        node.VERSION = self.t / "sonic_version.yml"
        node.DUMP = self.t / "dump.json"
        node.LOG = self.t / "shadow.log"
        node.ROOT.mkdir()
        node.PROFILE.touch()
        node.VERSION.write_text("asic_type: 'vs'\n")
        # Prevent tests from signaling any real process, even on a regression.
        node.os = types.SimpleNamespace(**vars(os))
        node.os.geteuid = lambda: 0
        node.os.getenv = lambda *_: "off"
        node.os.kill = MagicMock()
        node.time = MagicMock()
        self.process(11, "orchagent")
        self.process(12, "syncd")

    def process(self, pid, name, executable=None, argv=None):
        proc = self.n.PROC / str(pid)
        proc.mkdir(parents=True, exist_ok=True)
        (proc / "comm").write_text(name)
        (proc / "cmdline").write_bytes(name.encode() + b"\0" if argv is None else argv)
        if executable:
            (proc / "exe").symlink_to(executable)

    def release(self, letter):
        node = self.n
        directory = node.ROOT / "releases" / (letter * 64)
        (directory / "bin").mkdir(parents=True)
        (directory / node.EXE).write_bytes(b"test")
        (directory / "VERSION").write_text("v" + letter)
        directory.with_suffix(".sha256").write_text(node.digest_tree(directory))
        return directory

    def running(self):
        node = self.n
        current = self.release("a")
        node.point("current", current)
        node.PID.write_text("35")
        self.process(35, "switch-driver", current / node.EXE, b"switch-driver\0--mode\0shadow\0")
        node.DUMP.write_text('{"port":{"Ethernet0":{}}}')
        return current

    def run_action(self, *args):
        log = io.StringIO()
        with redirect_stdout(log):
            self.n.main(list(args))
        return json.loads(log.getvalue())

    def test_stale_pid_and_zombie(self):
        node = self.n
        self.running()
        self.assertTrue(self.run_action("status")["healthy"])
        (node.PROC / "35/cmdline").write_bytes(b"")
        node.preflight()  # zombie is not an unmanaged process
        self.assertFalse(self.run_action("status")["running"])
        node.PID.write_text("11")
        result = self.run_action("stop")
        node.os.kill.assert_not_called()
        self.assertEqual(result["mode"], "off")
        self.assertFalse(result["healthy"])
        self.assertFalse(node.PID.exists())

    def test_refuse_second_driver_and_non_vs(self):
        self.process(35, "switch-driver", self.t / "other")
        with self.assertRaisesRegex(RuntimeError, "unmanaged driver"):
            self.n.preflight()
        self.n.VERSION.write_text("asic_type: bcm\n")
        with self.assertRaisesRegex(RuntimeError, "not a SONiC VS"):
            self.run_action("stop")
        self.n.os.kill.assert_not_called()

    def test_stop_works_when_stock_services_failed(self):
        node = self.n
        self.running()
        (node.PROC / "11/cmdline").write_bytes(b"")
        node.PROFILE.unlink()
        with self.assertRaisesRegex(RuntimeError, "stock orchagent"):
            node.preflight()
        node.os.kill.side_effect = lambda pid, sig: (node.PROC / str(pid) / "cmdline").write_bytes(b"")
        self.assertEqual(self.run_action("stop")["mode"], "off")
        node.os.kill.assert_called_once_with(35, node.signal.SIGTERM)
        self.assertFalse(node.DUMP.exists())

    def test_require_prior_release_for_upgrade(self):
        with self.assertRaisesRegex(RuntimeError, "deploy a shadow"):
            self.run_action("upgrade", "no-file", "x")

    def test_timeout_or_failed_pid_write_reaps_child(self):
        node = self.n
        path = self.release("a")
        child = MagicMock(pid=123)
        child.poll.return_value = None
        node.subprocess = MagicMock(wraps=subprocess)
        node.subprocess.check_output.return_value = "02:00:00:00:00:01"
        node.subprocess.Popen.return_value = child
        with patch.object(Path, "write_text", side_effect=OSError("disk full")):
            with self.assertRaisesRegex(OSError, "disk full"):
                node.start(path)
        child.terminate.assert_called_once()
        child.wait.assert_called_once()
        child.reset_mock()
        node.subprocess.TimeoutExpired = subprocess.TimeoutExpired
        child.wait.side_effect = [subprocess.TimeoutExpired("test", 5), 0]
        with self.assertRaisesRegex(RuntimeError, "no fresh port"):
            node.start(path)
        child.terminate.assert_called_once()
        child.kill.assert_called_once()
        self.assertFalse(node.PID.exists())

    def test_same_version_needs_healthy_snapshot(self):
        node = self.n
        current = self.running()
        node.stop, node.start = MagicMock(), MagicMock()
        node.activate(current)
        node.stop.assert_not_called()
        node.DUMP.write_text("{")
        self.assertFalse(self.run_action("status")["healthy"])
        node.activate(current)
        node.stop.assert_called_once()
        node.start.assert_called_once_with(current)

    def test_failed_upgrade_rolls_back_and_reports_double_failure(self):
        node = self.n
        current, old, new = self.running(), self.release("b"), self.release("c")
        node.point("previous", old)
        node.stop = MagicMock()
        node.start = MagicMock(side_effect=[RuntimeError("failed"), None])
        with self.assertRaisesRegex(RuntimeError, "prior state restored"):
            node.activate(new)
        self.assertEqual(node.start.call_args_list, [call(new), call(current)])
        self.assertEqual(node.link("current"), current)
        self.assertEqual(node.link("previous"), old)
        node.start.side_effect = RuntimeError("cannot start")
        with self.assertRaisesRegex(RuntimeError, "rollback FAILED"):
            node.activate(new)

    def test_corrupt_cached_release_refused_before_stop(self):
        node = self.n
        current = self.running()
        archive = Path("/tmp") / ("sd-" + secrets.token_hex(12) + ".tar.gz")
        with archive.open("xb") as f:
            self.addCleanup(archive.unlink, missing_ok=True)
            with tarfile.open(fileobj=f, mode="w:gz") as tar:
                for name, data in [("bin/switch-driver", b"executable"), ("VERSION", b"v1"),
                                   ("lib/libtest.so.0", b"library")]:
                    member = tarfile.TarInfo("opt/switch-driver/" + name)
                    member.size = len(data)
                    member.mode = 0o755
                    tar.addfile(member, io.BytesIO(data))
        sha = hashlib.sha256(archive.read_bytes()).hexdigest()
        node.subprocess = MagicMock()
        node.subprocess.check_output.return_value = "library=vs"
        target = node.unpack(str(archive), sha)
        self.assertEqual(target, node.unpack(str(archive), sha))
        (target / "lib/libtest.so.0").write_bytes(b"truncated")
        with self.assertRaisesRegex(RuntimeError, "damaged installed"):
            self.run_action("upgrade", str(archive), sha)
        (target / "VERSION").unlink()
        with self.assertRaisesRegex(RuntimeError, "damaged installed"):
            node.activate(target)
        node.os.kill.assert_not_called()
        self.assertEqual(node.link("current"), current)

    def test_cli_verifies_digest_and_pins_container(self):
        log = self.t / "log"
        docker = self.t / "docker"
        docker.write_text("""#!/bin/sh
echo "$@" >> "$LOG"
if [ "$1" = inspect ]; then printf '%064d\\n' 0; fi
if [ "$2" = -i ]; then cmp - "$HELPER" || exit 8; fi
""")
        docker.chmod(0o755)
        env = {**os.environ, "PATH": str(self.t) + os.pathsep + os.environ["PATH"],
               "LAB": "node-test", "LOG": str(log), "HELPER": str(HELPER)}
        bundle = self.t / "bundle with spaces.tar.gz"
        bundle.write_bytes(b"bundle")
        cmd = ["bash", LAB / "driver.sh", "deploy", "spine1", "--shadow", bundle]
        invalid = subprocess.run(cmd, env=dict(env, SD_BUNDLE_SHA="1" * 64), capture_output=True)
        self.assertNotEqual(invalid.returncode, 0)
        self.assertNotIn("cp ", log.read_text())
        env["SD_BUNDLE_SHA"] = hashlib.sha256(bundle.read_bytes()).hexdigest()
        subprocess.run(cmd, env=env, check=True)
        rows = log.read_text().splitlines()
        self.assertTrue(all("0" * 64 in row for row in rows[-3:]))
        self.assertIn("bash -s -- deploy", rows[-2])
        self.assertIn("rm -f -- /tmp/sd-", rows[-1])


if __name__ == "__main__":
    unittest.main()
