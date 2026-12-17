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
| `sampling/` | Intent and Fake; SAI programmer is a placeholder | samplepacket, port_sample | egress sampling |
| `dropmon/` | Intent and Fake; SAI programmer is a placeholder | drop_monitor | drop monitor method (none, mirror-on-drop, TAM) |

## Not covered yet

| Module | Missing | Needs |
|---|---|---|
| `copp/` | CPU port queue scheduling and shaping, rate limit of forwarded punts, dynamic flow control loop | Extended SAI for the flow control loop |
| `qos/` | Buffer pools, profiles and PG, shaping | Fast ECN marking through Extended SAI (to confirm with Broadcom) |
| `sampling/` | sysDB source (SFLOW tables or own), SAI programming, packet delivery to the exporter | Broadcom sampling details, hardware flow records if used |
| `dropmon/` | sysDB source, SAI programming, record delivery | SAI TAM support or Broadcom Mirror-on-Drop |

## Process boundary

The driver programs the ASIC and gets sampled packets or drop records off it.
Building NetStream V9 records and drop reports and sending them over the
management port is a separate exporter process (see `exporters/`), so a slow
collector never stalls ASIC programming.
