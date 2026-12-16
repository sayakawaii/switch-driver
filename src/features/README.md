# Feature modules (interfaces only)

These four modules are in the first-phase scope but not implemented yet. Each
header defines the intent the module reads from sysDB and the object types it
will add to `core::ObjectType`, so the shape of the `HwSwitch` interface is
settled before implementation starts.

Implementation follows the routing path: parse sysDB into intent, `resolve()`
into objects, diff, and program them through `HwSwitch::apply()` with
synchronous per-object status.

| Module | Scope | SAI objects | Extended SAI |
|---|---|---|---|
| `copp/` | Protocol packet rate limit to CPU, CPU port rate limit, scheduling of punted packets, rate limit of forwarded punts | hostif trap, hostif trap group, policer, CPU port queues and scheduler | Dynamic flow control loop (flow control lib to sysDB to adapter to shaper) |
| `qos/` | Queue scheduling, buffer control, priority mapping, ECN marking, per-queue ECN counters | scheduler, scheduler group, buffer pool/profile, QoS map, WRED, queue stats | Fast ECN congestion marking (to confirm with Broadcom) |
| `sampling/` | NetStream V9 or equivalent, IPv4/IPv6 ingress and egress raw flow sampling, configurable rate, export from the management port | samplepacket, port ingress/egress samplepacket | Hardware flow records, if used instead of packet sampling |
| `dropmon/` | Drop monitoring for forwarding exceptions (FIB miss), buffer-full drops and normal drops (ACL deny), with inner and outer headers, reported from the management port | TAM (drop monitor) or mirror-on-drop | Broadcom Mirror-on-Drop if SAI TAM is not sufficient |

## Process boundary

The driver programs the ASIC and gets sampled packets or drop records off it.
Building NetStream V9 records and sending them to collectors over the management
port is a separate exporter process (see `exporters/`). The two talk through
sysDB for configuration and a local socket or shared ring for the data path; the
exact mechanism is decided when `sampling/` and `dropmon/` are implemented.

## Suggested order

1. `copp/`: needed before the protocol stack runs on real hardware; the static
   version uses standard SAI only.
2. `qos/`: standard SAI objects with a large reference in SONiC's `qosorch` and
   `bufferorch`.
3. `sampling/` and `dropmon/`: most ASIC-specific, depend on the exporter process
   and on what Broadcom exposes through Extended SAI.
