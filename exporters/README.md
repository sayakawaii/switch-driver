# NetStream and drop report exporters

Run one `sd-exporter` process per feed. The switch driver programs the ASIC.
Each exporter reads a kernel multicast group, encodes the captured Ethernet
header and sends UDP through the configured management interface. This keeps
collector I/O outside the forwarding loop.

| Command | Linux input | UDP output |
|---|---|---|
| `sd-exporter netstream` | `psample/packets` | NetFlow V9 template and one sampled IPv4 or IPv6 record |
| `sd-exporter dropmon` | `NET_DM/events` hardware packet alerts | One JSON drop report per matching event |

## Configuration

The full build reads CONFIG_DB. Run the two commands above in separate
processes. Use `--db-config FILE` for a nondefault SONiC database description.
Use `--config FILE` for a JSON snapshot instead. The portable build requires
this option. The following example uses the same table names and string
values in both cases. Replace the documentation addresses and `eth0` with
the actual management endpoints.

```json
{
  "SD_SAMPLING": {
    "Ethernet0": {"ingress_rate": "1024", "egress_rate": "4096"}
  },
  "SD_DROP_MONITOR": {
    "global": {
      "enabled": "true",
      "classes": "forwarding_exception,buffer_full,policy_drop",
      "inner_headers": "true"
    }
  },
  "SD_EXPORTER": {
    "netstream": {
      "collector": "192.0.2.50", "port": "2055", "interface": "eth0",
      "source_id": "42", "group": "packets"
    },
    "dropmon": {
      "collector": "2001:db8::50", "port": "9000", "interface": "eth0",
      "netdev": "Ethernet0"
    }
  }
}
```

* `switch-driver` reads `SD_SAMPLING` and `SD_DROP_MONITOR` from CONFIG_DB.
  Each nonzero rate requests one packet in N for that direction. A missing
  or zero rate disables that direction. The platform must support the
  requested operation. Sampling also needs a CoPP `sample_packet` trap.
* The exporter reads its own `SD_EXPORTER` row. Each mode accepts one
  literal IPv4 or IPv6 collector and UDP port 1–65535. The collector family
  is independent of the sampled flow. The socket uses `SO_BINDTODEVICE`.
  Ensure the interface has a route to the collector in the exporter's
  network namespace. An invalid interface or bind error stops startup.
* The drop exporter also reads the global policy and filters by `classes`.
  Optional `netdev` selects the incoming event's interface. `interface`
  always selects the outgoing management device.
* Live exporters poll configuration every two seconds. Removing the
  CONFIG_DB exporter row disables that feed. A disabled drop policy also
  stops drop export. A JSON snapshot only configures the exporter. It
  cannot program the ASIC.

## NetStream V9

The source reads the kernel's sampling interval, original length, captured
frame and interface indices. The `packets` setting subscribes to all sample
groups. Set `group` to a decimal string to filter a single group. Following
the [SONiC sFlow design](https://github.com/sonic-net/SONiC/blob/master/doc/sflow/sflow_hld.md),
group 1 means ingress and 2 means egress, even if the switch knows both
interfaces. Other groups require exactly one nonzero input or output index.
The source expects Linux ifIndex values. Platforms reporting only ASIC OIDs
need a mapping in the source adapter.

Each [RFC 3954](https://www.rfc-editor.org/rfc/rfc3954.html) datagram carries
its own template (256 for IPv4, 257 for IPv6) and one record. This lets a
collector decode a packet after missing an earlier one. The sequence number
increments per datagram and resets when the encoder restarts. The default
source ID is 0.

| Fields | Meaning |
|---|---|
| 60, 61, 4, 5 | IP version, direction (0 ingress, 1 egress), protocol and ToS |
| 8/12 or 27/28, 7/11 | IPv4 or IPv6 address pair and L4 ports, zero for missing ports |
| 10, 14 | Input and output ifIndex, zero if unknown |
| 34, 2, 1 | Sampling interval, one observed packet, original frame length in bytes |
| 22, 21, 6 | Exporter uptime at observation in milliseconds for both timestamps, TCP flags |

Counts are unscaled. Account for field 34 once when estimating traffic.
Choose the sample rates with CoPP capacity and export bandwidth in mind.
Each sample produces a 144-byte IPv4 or 168-byte IPv6 UDP payload, before
the outer management network headers.

## Drop reports

See [Checking hardware drop reports](NET_DM.md) for trap names, capture
setup and platform checks. The collector must accept the project's JSON
format. Each version 1 report contains `reason`, `ingress_port`, `outer`
and `header_hex`. Optional fields include `detail`, `queue`, `timestamp_ns`,
`original_length`, `vni`, `inner` and `header_truncated`. The exporter
can decode VXLAN and IP-in-IP if enough bytes were captured.
Setting `inner_headers` to `false` excludes inner fields and inner header
bytes. Check the platform's event format before enabling a new chip.
Proprietary Mirror-on-Drop records require a compatible adapter.

## Replay without a switch

Run the automated check from the repository root on Linux with IPv4 and
IPv6 loopback, CMake, a C++20 compiler, GoogleTest, nlohmann-json and Python 3.

```sh
cmake -S . -B build/portable -DSD_PORTABLE=ON
cmake --build build/portable -j4
python3 tests/telemetry_udp.py build/portable/sd-exporter
```

The [UDP test](../tests/telemetry_udp.py) starts local collectors, feeds
JSONL observations to both processes and decodes real UDP datagrams. It
checks the two directions, both IP families, all three drop classes,
VXLAN inner and outer headers, filtering and invalid configurations.

For manual replay, use the JSON example above with `interface` set to
`lo` and collectors set to `127.0.0.1` and `::1`. Start UDP listeners on
the chosen ports. Each input line represents one observation that already
passed sampling or drop detection.

```sh
cat > sample.jsonl <<'EOF'
{"direction":"ingress","rate":1024,"iif":7,"oif":9,"original_length":60,"header_hex":"00000000000000000000000008004500001c0000000040110000c0000201c633640704d2003500080000"}
EOF
cat > drop.jsonl <<'EOF'
{"ingress_port":"Ethernet0","reason":"buffer_full","detail":"tail_drop","queue":3,"header_hex":"00000000000000000000000008004500001c0000000040110000c0000201c633640704d2003500080000"}
EOF
build/portable/sd-exporter netstream --config config.json --replay sample.jsonl
build/portable/sd-exporter dropmon --config config.json --replay drop.jsonl
```

Replay exercises parsing, encoding, policy filtering and management socket
selection. Confirm live sampling rates, hardware drop reasons, truncation
and physical management egress separately on the target device. UDP sends
can succeed even when a remote collector receives nothing.
