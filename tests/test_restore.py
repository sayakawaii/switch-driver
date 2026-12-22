"""Recover consumed state, overlay queued deletes and update live subscriptions."""
import json
import signal
import sys
from route_feedback_db import private_db, wait_for


def test(lab):
    prefix, gone = "2001:db8:44::/64", "192.0.2.0/24"
    with lab.run("--mode", "normal"):
        for key in (prefix, gone):
            lab.write("ROUTE_TABLE", key, "protocol=bgp", "blackhole=true")
            old = lab.feedback(key, "ready")
    lab.write("--del", "ROUTE_TABLE", gone)
    epoch = str(int(old["epoch"]) + 1)
    with lab.run("--mode", "normal", "--restore"):
        lab.await_state("SD_ROUTE_PROGRESS", epoch=epoch, sequence=1)
        lab.feedback(prefix, "ready", epoch=epoch)
        # No optimistic ready followed by a delete in this epoch.
        assert lab.state("SD_ROUTE_FEEDBACK:" + gone).get("epoch") != epoch
        wait_for(lab.dump.exists, "restored driver dump")
        assert gone not in json.loads(lab.dump.read_text())["route"]
        another = "198.51.100.0/24"
        # Simulate a missing producer notification then request a rescan.
        lab.cli(0, "HSET", "ROUTE_TABLE:" + another, "protocol", "bgp", "blackhole", "true")
        lab.proc.send_signal(signal.SIGUSR1)
        lab.feedback(another, "ready", epoch=epoch, sequence=2)
        lab.feedback(prefix, "ready", epoch=epoch, sequence=1)
        lab.write("--del", "ROUTE_TABLE", another)
        lab.feedback(another, "removed", epoch=epoch, sequence=3)
        lab.write("INTF_TABLE", "Ethernet0", "mtu=9100")
        lab.write("NEIGH_TABLE", "Ethernet0:10.0.0.1", "neigh=00:00:00:00:00:01", "family=IPv4")
        lab.write("ROUTE_TABLE", gone, "protocol=bgp", "nexthop=10.0.0.1", "ifname=Ethernet0")
        lab.feedback(gone, "ready", active=1)
    with lab.run("--mode", "normal", "--restore"):
        lab.await_state("SD_ROUTE_PROGRESS", epoch=int(epoch)+1, sequence=2)
        lab.feedback(gone, "ready", active=1, programmed=1, epoch=int(epoch)+1)
        lab.write("--del", "NEIGH_TABLE", "Ethernet0:10.0.0.1")
        lab.feedback(gone, "pending", active=0, programmed=0)
    print("PASS consumed routes, queued delete, in-process rescan, dependency restoration")


if __name__ == "__main__":
    with private_db(*sys.argv[1:]) as db:
        test(db)
