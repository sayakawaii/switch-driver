#!/usr/bin/env python3
"""Exercise sd-exporter with JSONL replay and real IPv4/IPv6 UDP sockets on lo."""

import ipaddress
import json
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile
import unittest

HOSTS = ("127.0.0.1", "::1")
FLOWS = {
    4: ("192.0.2.1", "198.51.100.7"),
    6: ("2001:db8::1", "2001:db8::2"),
}
REASONS = {"forwarding_exception": "ipv4_lpm_miss", "buffer_full": "tail_drop",
           "policy_drop": "ingress_flow_action_drop"}
PAYLOAD = b"private payload"


def frame(version, dport=53, payload=PAYLOAD):
    """Ethernet, IP and UDP headers. Replay does not require valid checksums."""
    src, dst = (ipaddress.ip_address(a).packed for a in FLOWS[version])
    udp = struct.pack("!HHHH", 1234, dport, 8 + len(payload), 0) + payload
    if version == 4:
        ip = struct.pack("!BBHHHBBH", 0x45, 0, 20 + len(udp), 1, 0, 64, 17, 0)
        ethertype = 0x0800
    else:
        ip = struct.pack("!IHBB", 6 << 28, len(udp), 17, 64)
        ethertype = 0x86DD
    return bytes(12) + struct.pack("!H", ethertype) + ip + src + dst + udp


def samples():
    for version in FLOWS:
        packet = frame(version)
        for direction, rate in (("ingress", 1024), ("egress", 4096)):
            yield dict(direction=direction, rate=rate, iif=7, oif=9, original_length=len(packet),
                       header_hex=packet[:-len(PAYLOAD)].hex())


def drops():
    vxlan = struct.pack("!II", 0x08000000, 5000 << 8)
    packet = frame(4, 4789, vxlan + frame(6))
    for reason, detail in REASONS.items():
        yield dict(ingress_port="Ethernet0", reason=reason, detail=detail, queue=3,
                   original_length=len(packet), header_hex=packet.hex())


class TelemetryUDP(unittest.TestCase):
    def replay(self, host, mode, records, expected, classes=REASONS, inner=True, invalid=None):
        family = socket.AF_INET6 if ":" in host else socket.AF_INET
        with socket.socket(family, socket.SOCK_DGRAM) as sock, tempfile.TemporaryDirectory() as tmp:
            sock.bind((host, 0))
            sock.settimeout(2)
            target = dict(collector=host, port=str(sock.getsockname()[1]), interface="lo")
            if mode == "netstream":
                target["source_id"] = "42"
            if invalid:
                target.update(invalid)
            policy = dict(enabled="true", classes=",".join(classes), inner_headers=str(inner).lower())
            config = {"SD_EXPORTER": {mode: target}, "SD_DROP_MONITOR": {"global": policy}}
            cfg = Path(tmp, "config.json")
            replay = Path(tmp, "events.jsonl")
            cfg.write_text(json.dumps(config))
            replay.write_text("".join(json.dumps(r) + "\n" for r in records))
            proc = subprocess.run([EXPORTER, mode, "--config", cfg, "--replay", replay],
                                  capture_output=True, text=True, timeout=10)
            self.assertEqual(proc.returncode, 1 if invalid else 0, proc.stderr)
            if invalid:
                self.assertIn("sd-exporter:", proc.stderr)
            packets = []
            for _ in range(expected):
                packet, peer = sock.recvfrom(65535)
                self.assertEqual(peer[0], host)
                packets.append(packet)
            self.assertFalse(select.select([sock], [], [], 0)[0], "unexpected UDP datagram")
            return packets

    def decode_v9(self, packet, seq, version):
        v, count, _, _, sequence, domain = struct.unpack_from("!HHIIII", packet)
        self.assertEqual((v, count, sequence, domain), (9, 2, seq, 42))
        kind, size, template, n = struct.unpack_from("!HHHH", packet, 20)
        self.assertEqual((kind, size, template), (0, 8 + 4 * n, 256 if version == 4 else 257))
        data_id, length = struct.unpack_from("!HH", packet, 20 + size)
        self.assertEqual((data_id, length, length % 4), (template, len(packet) - 20 - size, 0))

        # Decode from the transmitted template, without relying on field order.
        pos = 24 + size
        fields = {}
        for field, width in struct.iter_unpack("!HH", packet[28:20 + size]):
            self.assertNotIn(field, fields)
            value = packet[pos:pos + width]
            self.assertEqual(len(value), width)
            fields[field] = (str(ipaddress.ip_address(value)) if field in (8, 12, 27, 28)
                             else int.from_bytes(value, "big"))
            pos += width
        self.assertEqual(packet[pos:], bytes((-pos) % 4))
        return fields

    def test_netstream(self):
        for host in HOSTS:
            records = list(samples())
            packets = self.replay(host, "netstream", records, 4)
            for seq, (packet, record) in enumerate(zip(packets, records)):
                version = 4 if seq < 2 else 6
                fields = self.decode_v9(packet, seq, version)
                src, dst = (8, 12) if version == 4 else (27, 28)
                self.assertEqual((fields[src], fields[dst]), FLOWS[version])
                self.assertEqual((fields[4], fields[7], fields[11]), (17, 1234, 53))
                self.assertEqual((fields[10], fields[14]), (7, 9))
                self.assertEqual((fields[60], fields[61], fields[34]), (version, seq % 2, record["rate"]))
                self.assertEqual((fields[2], fields[1]), (1, record["original_length"]))
            print(f"lo -> {host}: 4 NetFlow v9 records, IPv4/IPv6 x ingress 1:1024 / egress 1:4096")

    def test_dropmon(self):
        for host in HOSTS:
            records = list(drops())
            packets = self.replay(host, "dropmon", records, 3)
            for packet, record in zip(packets, records):
                report = json.loads(packet)
                for key in ("reason", "detail", "queue", "ingress_port", "original_length"):
                    self.assertEqual(report[key], record[key])
                self.assertEqual((report["version"], report["vni"]), (1, 5000))
                for key, version, dport in (("outer", 4, 4789), ("inner", 6, 53)):
                    flow = report[key]
                    self.assertEqual((flow["src"], flow["dst"]), FLOWS[version])
                    self.assertEqual((flow["protocol"], flow["src_port"], flow["dst_port"]), (17, 1234, dport))
                self.assertEqual(report["header_hex"], record["header_hex"][:-2 * len(PAYLOAD)])
            print(f"lo -> {host}: 3 drop classes, VXLAN VNI 5000, outer IPv4 / inner IPv6, payload excluded")

    def test_drop_policy(self):
        packets = self.replay(HOSTS[0], "dropmon", drops(), 1, classes=["policy_drop"], inner=False)
        report = json.loads(packets[0])
        self.assertEqual(report["reason"], "policy_drop")
        self.assertNotIn("inner", report)
        self.assertEqual(len(bytes.fromhex(report["header_hex"])), 14 + 20 + 8 + 8)
        print("Drop policy: 1 of 3 forwarded, inner headers suppressed")

    def test_invalid_config(self):
        invalid = [{"interface": "missing-sd0"}, {"port": "0"}, {"port": "65536"},
                   {"collector": "bad-address"}, {"collector": "0.0.0.0"}, {"collector": "::"}]
        for override in invalid:
            with self.subTest(override=override):
                self.replay(HOSTS[0], "netstream", samples(), 0, invalid=override)
        print(f"Rejected {len(invalid)} invalid collector configurations")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(f"usage: {sys.argv[0]} PATH_TO_SD_EXPORTER")
    EXPORTER = Path(sys.argv.pop()).resolve()
    unittest.main()
