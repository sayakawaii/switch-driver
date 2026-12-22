# Architecture

switch-driver merges SONiC's orchagent and syncd into one process: the
forwarding logic calls SAI directly, with no Redis hop and no virtual-to-real
object ID mapping. To keep the option of splitting per ASIC later, the logic and
the hardware are separated by one narrow interface.

```mermaid
flowchart TD
    applDb["APPL_DB: PORT / INTF / NEIGH / ROUTE / COPP"] --> source[sysdb::Source]
    configDb["CONFIG_DB: QoS, SD_SAMPLING, SD_DROP_MONITOR"] --> source
    source --> core["core::FwdCore: intent, resolve(intent, caps), delta"]
    core -->|"apply(delta)"| hw[hw::HwSwitch]
    hw --> fake[hw::FakeHwSwitch]
    hw --> sai[hw::SaiHwSwitch]
    sai --> progs["per-feature programmers, chosen by platform/*.json"]
    progs --> libsai["libsaivs / vendor libsai"]
    libsai -->|"sample_packet or TAM"| events["psample / NET_DM"]
    events --> exporter["sd-exporter netstream / dropmon"]
    settings["CONFIG_DB: SD_EXPORTER, SD_DROP_MONITOR"] --> exporter
    exporter -->|"UDP via selected interface"| collector["IPv4 or IPv6 collector"]
    hw -->|"status per object"| core
    core --> writer["sysdb::ResultWriter: APPL_STATE_DB + response channel"]
    hw -->|"optional route readback"| audit["core::RouteAuditor"]
    audit --> writer
    writer -->|"per-prefix snapshot and batch progress"| reader["sd-route-status (read only)"]
```

## Layers

**sysdb** reads SONiC-format tables, so the SONiC routing and config stack
feeds it unchanged: PORT_TABLE, INTF_TABLE, NEIGH_TABLE, ROUTE_TABLE and
COPP_TABLE from APPL_DB (what portsyncd, portmgrd, intfmgrd, neighsyncd,
fpmsyncd and coppmgrd write), and DSCP_TO_TC_MAP, TC_TO_QUEUE_MAP, TC_TO_PRIORITY_GROUP_MAP,
MAP_PFC_PRIORITY_TO_QUEUE, SCHEDULER, WRED_PROFILE, QUEUE and PORT_QOS_MAP from
CONFIG_DB. It publishes route results the way orchagent's ResponsePublisher
does, which is what fpmsyncd needs for suppress-fib-pending.

**core** holds the intent and derives the desired hardware state from it
(`resolve(intent, caps)`). `computeDelta()` diffs desired against what the
hardware has accepted and orders the changes so that no change references a
missing object: creates in `ObjectType` order, removes in reverse. Each object
type may only reference earlier types (`refsOf()`, checked by a test). The core
never sees an OID.

| Objects | From |
|---|---|
| port, hostif | APPL_DB PORT_TABLE (lanes, speed, admin status, MTU) |
| rif, neighbor, nexthop, nhg, route | INTF / NEIGH / ROUTE_TABLE, loopback addresses as ip2me routes |
| policer, trap_group, trap | COPP_TABLE |
| qos_map, scheduler, wred, queue, port_qos | CONFIG_DB QoS tables |
| samplepacket, port_sample | CONFIG_DB SD_SAMPLING, gated by PORT_TABLE and a sample_packet CoPP trap |
| drop_monitor | CONFIG_DB SD_DROP_MONITOR (global) |

**features** (`src/features/<name>/`) turn one feature's intent into objects,
using the chip's capabilities to drop or clamp what the chip cannot do (queue
indexes beyond the chip's queue count, fast ECN on chips without it, egress
sampling, drop monitor method). Feature code is chip-independent.

**hw** applies a delta synchronously and returns a status per change:

| Status | Meaning | Core reaction |
|---|---|---|
| Success | Programmed | Recorded as programmed |
| Full | Resource exhausted | Retry on reconciliation or the one-second timer. Report changed failures once |
| NotExecuted | A dependency is missing | Report pending. Retry rejected operations. Re-resolve missing paths on dependency changes |
| InUse or Internal on removal | Removal failed | Keep the former object and dependencies, report the error, schedule retry |
| Other errors | Invalid or unsupported operation | Park rejected creates and updates until their target changes. Report failed route deletions separately |

The core applies creates and updates before releasing old dependencies. A
rejected replacement keeps the last accepted route and its dependency chain.
Only a successful removal produces a removal confirmation. See
[route feedback and audit](state-loop.md) for the consumer contract, tests and
limits of readback.

## Chip abstraction

Changing chips changes only the implementation layer: a platform file and, where
the chip needs it, a programmer.

```mermaid
flowchart LR
    platform["platform/th5.json"] --> caps["Capabilities: queues, CPU queues, policers, ECN mode, sampling, drop monitor, buffer, ECMP"]
    platform --> map["programmers: feature -> implementation"]
    platform --> profile["SAI profile"]
    caps --> resolve["features: resolve(intent, caps)"]
    map --> registry["makeProgrammer(feature, impl)"]
```

- **`hw::Capabilities`** is what the chip can do. Features read it through
  `HwSwitch::capabilities()`; Fake takes it from the platform file too, so unit
  tests run with TH5 or TH6 limits.
- **Programmers** (`src/hw/sai/programmers/<feature>/<impl>`) translate one
  feature's objects to SAI. Every feature has a `standard` implementation in
  standard SAI. A chip overrides only what differs, by subclassing:
  `qos/tomahawk` adds a fast-ECN hook on top of `qos/standard`.
- **Platform files** (`platform/vs.json`, `th5.json`, `th6.json`) pick the
  capabilities, the SAI profile and the implementation per feature. Select one
  with `--platform NAME|PATH`.

| Feature | vs | th5 / th6 |
|---|---|---|
| port_hostif, route, copp | standard | standard |
| qos | standard | tomahawk (standard + fast ECN placeholder) |
| sampling | standard, ingress capability only | vendor placeholder |
| dropmon | standard TAM programmer, disabled by VS capabilities | vendor placeholder |

For a platform with confirmed standard SAI support, select `standard` for
`sampling` and `dropmon` in its platform file. Set `egress_sampling` only on
a capable device, and `drop_monitor` to `tam` only if the local collector can
deliver compatible hardware packet alerts. The existing VS profile,
capability values and unconfirmed Tomahawk mappings are unchanged.
See [the platform checks](telemetry-validation.md) before enabling a device.

The driver owns sampling profiles, port attributes, trap-specific hostif
channels and the switch TAM binding. The existing CoPP programmer owns
`sample_packet`. A missing port or delivery trap leaves the intent unbound.
Each exporter reads its own collector settings. Neither UDP nor packet
decoding executes in the reconcile loop. See [exporters](../exporters/README.md).

TH5 and TH6 numbers in the platform files and every Broadcom-specific part
(fast ECN marking, Mirror-on-Drop, sampling details, `SAI_INIT_CONFIG_FILE`)
are placeholders marked `_todo` until confirmed with Broadcom. Placeholder
programmers return `Unimplemented` with the reason, so an object that needs
them is parked with a clear log line instead of silently missing.

## Modes

| Mode | Reads | Writes | Use |
|---|---|---|---|
| `normal` | APPL_DB via ConsumerStateTable, CONFIG_DB | APPL_STATE_DB, route responses | Standalone |
| `shadow` | APPL_DB via SubscriberStateTable (does not pop), CONFIG_DB | nothing; own libsaivs instance with taps forced off | Run next to orchagent and compare (`tools/compare/compare.py`) |
| `replace` | as normal | as normal, plus `oper_status` in APPL_DB PORT_TABLE | Run instead of orchagent and syncd (`tools/sonic-vs/`) |

CONFIG_DB is always watched with SubscriberStateTable, which relies on Redis
keyspace notifications (`notify-keyspace-events AKE`, the SONiC default).

In replace mode the driver owns ports and host interfaces, as orchagent's
portsorch does: ports are bound to PORT_TABLE names by lanes, and created when
no SAI port has those lanes; every port gets a netdev host interface (a tap on
SAI VS); port state notifications set the host interface oper state and
APPL_DB PORT_TABLE `oper_status`. Consuming PORT_TABLE matters beyond the port
data: portsyncd only accepts a port's netdev, writes STATE_DB `state ok` and
finally `PortInitDone` once the port is in the consumed PORT_TABLE. A default
host interface table entry is created at init.

Next hops on oper-down ports are left out of ECMP groups as long as one member
remains, as orchagent does. Port state comes from SAI port notifications in
normal and replace mode, and from orchagent's PORT_TABLE `oper_status` in
shadow mode.

## Validation on SONiC VS

`tools/compare/compare.py` reduces orchagent's ASIC_DB and switch-driver's
`--dump-json` to the same facts with names instead of OIDs (router interfaces,
next hops, neighbors, routes and their targets, traps with their group and
policer, port QoS maps and PFC, scheduler and WRED use) and diffs them. Known
differences (orchagent's default and link-local routes, loopback and VLAN
router interfaces) are allowlisted.

Results on the Fabric Lab 4x4 fabric (docker-sonic-vs 202511):

- Shadow on all 8 switches: no differences against ASIC_DB at steady state,
  after `labctl roce qos`, and after a spine failure recovers. While a spine is
  down, a leaf can briefly show a route the driver has and orchagent already
  withdrew (snapshots of the two databases are not taken at the same moment).
- Replace on all 4 spines and leaf1: `labctl verify` passes BGP, ECMP and host
  pings; the only failure is its ASIC_DB check on leaf1, as there is no ASIC_DB
  in replace mode. `labctl bgp traffic` spreads 16 flows over all spines;
  `labctl bgp spine-fail` fails over to the remaining spines and restores ECMP.
  After `labctl roce qos`, `tools/lab/sd-qos.py` shows the RoCE maps, PFC mask
  0x08, schedulers, WRED and queues in the driver's dump (labctl's ASIC_DB QoS
  checks fail in replace mode for the same reason). Leaf host VLANs work
  because SAI VS forwards through the kernel bridge vlanmgrd builds; the driver
  creates no VLAN objects.
- `tools/lab/fib-pending.sh` checks BGP `suppress-fib-pending` against a replace
  spine. Positive: a new route is reported installed, zebra marks it offloaded
  and the spine advertises it. Negative: with the next hop's neighbor removed
  from NEIGH_TABLE, the driver cannot program the route, so the spine holds it
  back and the observer leaf learns it only via the other spines; once the
  neighbor returns the route is installed and advertised. Stopping the driver
  with SIGSTOP does not work as a negative test on VS, because libsaivs forwards
  tap traffic inside the driver process and BGP would go down with it.

SAI VS checks object models and references, not chip behaviour. What VS cannot
tell: TH5/TH6 limits and Extended SAI, scheduling and shaping, ECN marking, PFC,
buffers, sampling and drop monitoring. Those need the chip.

## Splitting per ASIC later

`HwSwitch::apply(const StateDelta&)` is the only call across the boundary and
carries no pointers or OIDs. Moving the hardware side into its own process (one
per ASIC, as FBOSS does with sw_agent and hw_agent) means adding an RPC
implementation of `HwSwitch`; the core does not change.

## Known gaps in this version

- Neighbors are read from NEIGH_TABLE. The design's flow, where the adapter
  writes the kernel FIB and lets the kernel resolve neighbors, comes next.
- Default VRF and port router interfaces only: no VLAN, LAG or sub-interfaces,
  so leaf host-facing VLANs are not programmed (on SAI VS the kernel bridge
  still forwards them; on a chip it would not).
- Port speed, FEC and breakout are not programmed; lanes cannot change at
  runtime.
- Buffers (pools, profiles, PG) are not programmed.
- CoPP traps come from COPP_TABLE (coppmgrd) plus copporch's built-in TTL error
  trap; other traps orchagent adds by itself (for example per-feature traps
  enabled from CONFIG_DB) are not.
- Input reconstruction and an independent SAI VS checkpoint probe are available. A vendor warm reboot with object adoption and live traffic is still unqualified. See [state recovery](state-loop.md#restart-and-rescan).
- The bundle uses the node's `/usr/share/swss/*.lua` scripts (libswsscommon
  loads them from that fixed path).
