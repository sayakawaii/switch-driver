# Exporters (not implemented)

Processes that turn data coming off the ASIC into telemetry sent from the
management port. They are separate from switch-driver so a slow collector or a
crash in record building never stalls ASIC programming.

| Exporter | Input from switch-driver | Output |
|---|---|---|
| `netstream` | Sampled packets (ingress/egress, IPv4/IPv6) | NetStream V9 records to IPv4 or IPv6 collectors |
| `dropmon` | Drop records with drop reason and inner/outer headers | Drop reports to the collector |

Configuration (collectors, templates, source interface) is read from sysDB by
the exporter itself; switch-driver only programs sampling and drop monitoring on
the ASIC and delivers the data.
