# switch-driver

A single-process switch driver: forwarding logic and SAI in one process, in
place of SONiC's separate swss and syncd containers. The logic and the hardware
are separated by a synchronous, per-object `HwSwitch::apply(delta)` interface so
the hardware side can later move to its own process per ASIC.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design.

## Status

- Routing path works end to end on SAI VS: router interfaces, connected and
  ip2me routes, neighbors, next hops, ECMP groups, routes (IPv4 and IPv6).
- Install results are published in the format fpmsyncd expects.
- CoPP, QoS, sampling and drop monitoring: interfaces only, see
  [src/features/README.md](src/features/README.md).

## Build and test

Everything runs in a dev image that builds SAI headers, swss-common and libsaivs
from source (pinned in `docker/Dockerfile`).

```bash
scripts/dev.sh image   # once; set http_proxy/https_proxy if behind a proxy
scripts/dev.sh test    # unit tests (core, parsing, Fake backend) + SAI VS tests
scripts/dev.sh e2e     # APPL_DB in, SAI objects and route responses out
```

## Layout

| Path | Contents |
|---|---|
| `src/core/` | Intent, derived hardware state, delta computation, reconcile loop |
| `src/hw/` | `HwSwitch` interface, Fake backend, SAI backend |
| `src/sysdb/` | APPL_DB reader and route result publisher (SONiC formats) |
| `src/features/` | CoPP, QoS, sampling, drop monitoring interfaces |
| `exporters/` | NetStream and drop report exporters (separate processes, not implemented) |
| `tools/` | `sd-appl-write` (writes APPL_DB like SONiC producers), e2e scripts |
| `tests/` | GoogleTest suites |
