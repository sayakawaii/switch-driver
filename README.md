# switch-driver

A single-process switch driver: forwarding logic and SAI in one process, in
place of SONiC's separate swss and syncd containers. The logic and the hardware
are separated by a synchronous, per-object `HwSwitch::apply(delta)` interface so
the hardware side can later move to its own process per ASIC.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design.

## Start on WSL2 or Ubuntu 22.04 (amd64)

```bash
git clone https://github.com/sayakawaii/switch-driver.git
cd switch-driver
./install.sh --with-gh  # omit --with-gh to skip GitHub CLI
./sd demo --strict
```

Open `build/review/index.html` locally. Full development and the isolated demo
work without Docker. The demo compares a virtual driver with an ASIC fixture.
The team column stays unknown until you supply an offline snapshot.
See [installation](docs/installation.md), [offline comparison](docs/comparison.md)
and [image and node operations](docs/integration.md).

## Status

- Ports and host interfaces from APPL_DB PORT_TABLE (bound by lanes), router
  interfaces, connected, ip2me and loopback routes, neighbors, next hops, ECMP
  groups (next hops on down ports left out), routes (IPv4 and IPv6).
- CoPP from COPP_TABLE: policers, trap groups, traps.
- QoS from CONFIG_DB: DSCP/TC/PG/PFC maps, schedulers, WRED/ECN profiles, queue
  bindings, port QoS and PFC enable; per-queue counters through
  `HwSwitch::queueStats()`.
- Sampling and drop monitoring: CONFIG_DB, Fake, standard SAI samplepacket
  and TAM, Linux psample and NET_DM, separate V9 and drop-report exporters.
  See [configuration and replay](exporters/README.md) and
  [validation and hardware limits](docs/telemetry-validation.md).
  TH5/TH6 vendor-specific paths still require an SDK adapter.
- Chip abstraction: `platform/vs.json`, `th5.json`, `th6.json` select
  capabilities and per-feature programmers. Broadcom-specific parts are
  placeholders until confirmed with Broadcom.
- Route installation results retain the fpmsyncd notification format. The
  [route feedback and audit prototype](docs/state-loop.md) tracks each
  prefix through dependency loss, recovery, partial failure and deletion.
  Enable rolling readback with `--route-audit-interval 1` (off by default).
- Modes: `normal`, `shadow` (next to orchagent, writes nothing) and `replace`
  (instead of orchagent and syncd).

## Build and test

Alternatively use a dev image that builds SAI headers, swss-common and libsaivs
from source (pinned in `docker/Dockerfile`).

```bash
scripts/dev.sh image   # once; set http_proxy/https_proxy if behind a proxy
scripts/dev.sh test    # unit tests (core, features, parsing, Fake backend) + SAI VS tests
scripts/dev.sh e2e     # APPL_DB/CONFIG_DB in, SAI objects and route responses out; shadow mode and compare
```

### Portable CMake build without SONiC libraries

For a subset of the tests without the driver executable, use a C++20 toolchain, CMake, GoogleTest, nlohmann-json,
Python 3 and IPv4/IPv6 loopback. Use a separate build directory so this option
does not affect the normal SONiC build.

```bash
cmake -S . -B build/portable -DSD_PORTABLE=ON
cmake --build build/portable -j4
ctest --test-dir build/portable --output-on-failure
```

Set `-DSAI_INCLUDE_DIR=/path/to/SAI/inc` to also run the programmer tests
against SAI C API test doubles. The full build runs those tests, the libsaivs
suite and a private Redis test using the actual switch-driver and sd-exporter
executables. The live exporters run separately, one instance per feed.

## Running on SONiC VS (Fabric Lab)

docker-sonic-vs 202511 is Debian 12, so the bundle is built in a Debian 12 image
and carries its own libswsscommon and libsaivs under `/opt/switch-driver/lib`.

```bash
scripts/dev.sh image-bookworm            # once
scripts/dev.sh bundle                    # dist/switch-driver-bookworm.tar.gz
scripts/dev.sh bundle-check docker-sonic-vs:202511   # libraries resolve inside the VS image
scripts/dev.sh image-vs                  # docker-sonic-vs:sd = 202511 + bundle
```

With the sonic-fabric-lab kit (`KIT`, default `~/sonic-fabric-lab`):

```bash
# Shadow: stock nodes, switch-driver next to orchagent, compare with ASIC_DB
tools/lab/sd-lab.sh shadow-start spine1 leaf1
tools/lab/sd-lab.sh compare spine1 leaf1

# Replace: spines run switch-driver instead of orchagent and syncd
tools/lab/sd-lab.sh topo replace spine1 spine2 spine3 spine4
(cd ~/sonic-fabric-lab && SONIC_IMAGE=docker-sonic-vs:sd ./labctl deploy -t topology/fabric/fabric-sd.clab.yml)
tools/lab/sd-lab.sh status spine1
tools/lab/fib-pending.sh 1 4 1          # suppress-fib-pending on spine1, positive and negative
docker cp tools/lab/sd-qos.py clab-fabric-spine1:/tmp/ &&
    docker exec clab-fabric-spine1 python3 /tmp/sd-qos.py   # QoS in the driver's dump
```

Results are in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#validation-on-sonic-vs).

In `docker-sonic-vs:sd` the default `SD_MODE=off` runs stock orchagent and syncd.
Explicitly select `shadow` for observation or `replace` on an isolated test node. labctl applies
`SONIC_IMAGE` to every switch, so all switches run the `:sd` image and the ones
not under test get `SD_MODE=off`.

## Layout

| Path | Contents |
|---|---|
| `src/core/` | Intent, derived hardware state, delta computation, reconcile loop, JSON dump |
| `src/features/` | CoPP, QoS, sampling, drop monitoring: intent and chip-aware resolve |
| `src/hw/` | `HwSwitch` interface, capabilities and platform files, Fake backend, SAI backend |
| `src/hw/sai/programmers/` | Per-feature SAI programmers (`standard`, chip overrides, placeholders) |
| `src/sysdb/` | APPL_DB / CONFIG_DB reader and route result publisher (SONiC formats) |
| `platform/` | `vs`, `th5`, `th6` platform files |
| `exporters/` | sd-exporter, kernel sources, packet parsing, NetFlow V9 and JSON drop reports |
| `tools/` | `sd-appl-write`, e2e scripts, `compare/`, `sonic-vs/` image, `lab/` helper |
| `tests/` | GoogleTest suites |
