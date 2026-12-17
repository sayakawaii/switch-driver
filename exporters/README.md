# Exporters (interfaces and stubs)

Processes that turn data coming off the ASIC into telemetry sent from the
management port. They are separate from switch-driver so a slow collector or a
crash in record building never stalls ASIC programming.

| Exporter | Input from switch-driver | Output |
|---|---|---|
| `netstream` | Sampled packets (ingress/egress, IPv4/IPv6) | NetStream V9 records to IPv4 or IPv6 collectors |
| `dropmon` | Drop records with drop reason and inner/outer headers | Drop reports to the collector |

Each exporter is a source plus an encoder, so the chip-specific part (where the
data comes from) and the collector format change independently:

| Interface | Stub factory | Intended implementation |
|---|---|---|
| `SampleSource` (`SampleSource.h`) | `makePsampleSource(group)` | Linux psample genetlink group fed by the SAI samplepacket trap |
| `SampleEncoder` | `makeNetStreamV9Encoder(sourceId)` | NetStream V9 templates and flow records |
| `DropSource` (`DropSource.h`) | `makeMirrorOnDropSource(netdev)` | Mirror-on-Drop or TAM reports from the ASIC |
| `DropEncoder` | `makeDropReportEncoder()` | Collector-specific drop report |

The stubs build and are covered by `test_exporters`, but return no data.
Configuration (collectors, templates, source interface) is read from sysDB by
the exporter itself; switch-driver only programs sampling and drop monitoring on
the ASIC and delivers the data.
