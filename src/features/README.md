# Feature modules

Each module defines the intent it reads from sysDB and a
`resolve(intent, caps, state)` that turns it into objects in the desired
`SwitchState`. Modules are chip-independent: what a chip can do comes in as
`hw::Capabilities`, how objects map to SAI is in the per-feature programmers
under `src/hw/sai/programmers/`.

| Module | State | Objects | Capability checks |
|---|---|---|---|
| `copp/` | Implemented: COPP_TABLE, Fake, SAI `standard` | policer, trap_group, trap | CPU queue count, policer count |
| `qos/` | Implemented: CONFIG_DB QoS tables, Fake, SAI `standard`, `tomahawk` hook | qos_map, scheduler, wred, queue, port_qos | queues per port, fast ECN |
| `sampling/` | SD_SAMPLING, CoPP dependency, Fake, standard SAI samplepacket | samplepacket, port_sample | egress sampling |
| `dropmon/` | SD_DROP_MONITOR, Fake, standard SAI TAM | drop_monitor | drop monitor method (none, mirror-on-drop, TAM) |

## Not covered yet

| Module | Missing | Needs |
|---|---|---|
| `copp/` | CPU port queue scheduling and shaping, rate limit of forwarded punts, dynamic flow control loop | Extended SAI for the flow control loop |
| `qos/` | Buffer pools, profiles and PG, shaping | Fast ECN marking through Extended SAI (to confirm with Broadcom) |
| `sampling/` | Target ASIC validation | Verify direction, rate and psample metadata on the target SDK |
| `dropmon/` | Broadcom Mirror-on-Drop adapter | Verify TAM, event names and inner-header truncation on target hardware |

## Process boundary

The driver programs the ASIC and gets sampled packets or drop records off it.
Building NetStream V9 records and drop reports and sending them over the
management port is a separate exporter process (see `exporters/`), so a slow
collector never stalls ASIC programming.
