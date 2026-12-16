# Architecture

switch-driver merges SONiC's orchagent and syncd into one process: the
forwarding logic calls SAI directly, with no Redis hop and no virtual-to-real
object ID mapping. To keep the option of splitting per ASIC later, the logic and
the hardware are separated by one narrow interface.

```mermaid
flowchart TD
    applDb["APPL_DB: INTF / NEIGH / ROUTE_TABLE"] --> source[sysdb::Source]
    source --> core["core::FwdCore: intent, resolve, delta"]
    core -->|"apply(delta)"| hw[hw::HwSwitch]
    hw --> fake[hw::FakeHwSwitch]
    hw --> sai[hw::SaiHwSwitch]
    sai --> libsai["libsaivs / vendor libsai"]
    hw -->|"status per object"| core
    core --> writer["sysdb::ResultWriter: APPL_STATE_DB + response channel"]
```

## Layers

**sysdb** reads SONiC-format tables (the same format intfmgrd, neighsyncd and
fpmsyncd write), so the SONiC routing stack can feed it unchanged. It also
publishes route results the way orchagent's ResponsePublisher does, which is
what fpmsyncd needs for suppress-fib-pending (advertise only installed routes).

**core** holds the intent and derives the desired hardware state from it
(`resolve()`): router interfaces, neighbors, next hops, next hop groups,
routes. `computeDelta()` diffs desired against what the hardware has accepted
and orders the changes so that no change references a missing object. The
core never sees an OID.

**hw** applies a delta synchronously and returns a status per change:

| Status | Meaning | Core reaction |
|---|---|---|
| Success | Programmed | Recorded as programmed |
| Full | Resource exhausted | Retried every second; route reported as `SWSS_RC_FULL` once |
| NotExecuted | A dependency is not programmed | Retried; not reported |
| Other errors | Invalid, unsupported, internal | Parked until the intent for that object changes |

Because the core only records what succeeded, a failed object never blocks
unrelated ones, and retrying is just reconciling again.

## Splitting per ASIC later

`HwSwitch::apply(const StateDelta&)` is the only call across the boundary and
carries no pointers or OIDs. Moving the hardware side into its own process (one
per ASIC, as FBOSS does with sw_agent and hw_agent) means adding an RPC
implementation of `HwSwitch`; the core does not change.

## Known gaps in this version

- Neighbors are read from NEIGH_TABLE. The design's flow, where the adapter
  writes the kernel FIB and lets the kernel resolve neighbors, comes next.
- Default VRF and port router interfaces only.
- No warm reboot. `SwitchState` is plain data so it can be serialized later.
- Port oper state from link scan is not wired.
- Feature modules for CoPP, QoS, sampling and drop monitoring are interface
  headers only (`src/features/`).
