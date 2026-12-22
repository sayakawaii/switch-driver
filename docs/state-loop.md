# Route feedback and readback

The prototype covers default-VRF protocol routes. It keeps the existing
APPL_DB producer interface and the fpmsyncd response channel. An independent
consumer can decide whether the latest route observation meets a path policy.
The consumer is read-only. It does not advertise, withdraw or reroute traffic.

## Observe a route

Run the driver in normal or replace mode. The optional rolling audit runs one
step per configured interval. Set `--route-audit-interval 1` to check up to
256 keys per timer tick. A zero interval disables hardware reads. Shadow
mode never takes a writer epoch or writes feedback.

Use Python 3 and redis-cli on the same host as the APPL_STATE_DB socket.
Substitute the actual socket and database number. The default database is
14 and the query uses SONiC's colon separator. The full install also supplies
the command as `sd-route-status`.

```sh
python3 tools/route_status.py --socket /var/run/redis/redis.sock \
    --database 14 --min-paths 2 192.168.0.0/24
```

| Decision | Meaning for a consumer |
|---|---|
| `allow` | A current observation satisfies the configured forwarding-path threshold and the last audit has no applicable blocking finding |
| `hold` | Do not admit a new route. For an advertised route the routing controller must check alternatives and decide on switching or withdrawal |
| `withdraw` | The driver has confirmed removal of the requested route |
| `unknown` | The snapshot is absent, stale or incomplete. Obtain current state before admitting new traffic |

### What to read in APPL_STATE_DB

| Key | Contents |
|---|---|
| `SD_ROUTE_PROGRESS` | Writer epoch, last published output sequence and batch count |
| `SD_ROUTE_LEASE` | Current epoch with a five-second expiry, renewed by commits and the one-second event loop |
| `SD_ROUTE_FEEDBACK:<prefix>` | Current phase, response key, generation, sequence, requested and active paths, presence of a programmed entry, code and reason |
| `SD_ROUTE_AUDIT` | Last completed scan, enumeration flag, category counts and up to 32 issue samples |

The reader checks the lease and epochs together in one Redis read. A new
writer increments the epoch. A previous writer cannot commit results or renew
its lease against a newer epoch. This fences publication in the same running
Redis instance. It does not fence SAI calls or protect against a rolled-back
Redis epoch counter.

An intent change gets a new driver-local generation. A dependency can change
health without changing that generation. The output sequence advances for
each changed observation. A batch can contain failures. Reading progress
alone cannot establish success for an individual route or detect missing
input events.

Each reconciliation publishes changed observations in groups of at most
100 with no wait to fill a batch. Each group uses one Redis script invocation
to update the current rows and progress before notifying subscribers. This
reduces client round trips. Redis still writes per-prefix state and sends
legacy notifications. There is no measured percentage saving in CPU, bytes
or end-to-end latency. A disconnect can lose notifications. Consumers should
reread the snapshot after reconnecting or after a timeout.

### Route phases

* `ready` means that the accepted route matches the resolved request and its
  dependencies are usable. A deliberate drop route can be installed with
  zero paths. The forwarding-path query requires at least one path.
* `degraded` means the installed path set is smaller than requested and all
  installed members are usable. The consumer can require a minimum path count.
* `pending` includes unresolved dependencies, disabled ports, and stale
  members that can still receive ECMP traffic. A stale member remaining in
  the group blocks admission even if another path works.
* `failed` and `delete_failed` retain the error. A previously accepted entry
  can still exist. Its presence alone does not authorize the current request.
* `removed` is a deletion confirmation retained for 300 seconds. Once that
  record expires, an absent observation returns unknown.

The legacy `ROUTE_TABLE` success row is cleared on loss of readiness during a
live run. It has no epoch or lease. A previous row may persist across restart
until its prefix is replayed. Use the versioned snapshot for new consumers.

## Restart and rescan

In normal or replace mode, `--restore` scans the materialized APPL_DB input
tables after subscribing. It applies the CONFIG_DB snapshot and drains queued
changes, including offline deletes, before the first reconciliation. Enable it
only with a single owner of the APPL_DB consumer queues. While it is enabled,
SIGUSR1 rebuilds subscriptions and intent without destroying SAI or the OID
map. The process applies the delta against the current programmed state.

The scan is not a transactional checkpoint across producers. Concurrent
changes may arrive after the last drain. Stale inputs and missing producer
updates still require upstream reconciliation. A cold start rebuilds driver
state and does not adopt a live ASIC. The independent
[VS warm probe](installation.md#virtual-sai-restart-qualification) tests
checkpoint support in libsaivs.

## Reproduce the validation

The repository's full build needs swss-common and its Lua scripts, libsaivs,
hiredis, Redis server and CLI, and the dependencies in the development image.
The tests use private Redis Unix sockets. Run from the repository root.

```sh
scripts/dev.sh test
# With a configured full build, rerun just the route and SAI coverage.
ctest --test-dir build -R '^(unit|sai|route_feedback_db|feedback_batch)$' --output-on-failure
```

| Test | Assertions in the WSL run |
|---|---|
| [Core](../tests/test_core.cpp) | Neighbor loss and restoration within one generation, ECMP degradation, rejected updates, removal retry, admin state changes and stale members |
| [Private Redis](../tests/route_feedback_db.py) | Real SWSS input and FakeHwSwitch. A one-path route reports ready, pending, ready with sequence 1, 2, 3. A one-of-two route passes a one-path policy and fails a two-path policy. Lease expiry and restart both invalidate the old result. Explicit replay restores readiness. Shadow writes nothing |
| [Batch boundary](../tests/test_feedback_batch.cpp) | The 42nd of 105 requests fails. Items 43 and 105 succeed. Two batches reach sequence 105. Retry publishes only the recovered item at 106. A superseded writer is rejected |
| [Fake audit](../tests/test_route_audit.cpp) | With 64,000 expected routes a clean scan uses 250 steps. After injecting 100 missing, 100 changed and one extra entry, 251 steps detect all 201 differences. Restoring the test fixture clears the report. The audit makes zero writes to the backend |
| [Restart](../tests/test_restore.py) | Rebuild consumed entries without producer replay, drain a queued delete, rescan missed updates and preserve unaffected observations |
| [Virtual SAI](../tests/test_sai.cpp) | Read four known keys using SAI GET. Detect mismatched actions, a changed forwarding target and a missing IPv6 route. Recheck after restoration |

## Deployment limits

The rolling audit compares the last accepted route with backend readback.
It does not take a table-wide snapshot. A key inserted behind the cursor
waits for the next cycle. The SAI backend reads the action and, for forward
entries, the target OID of known prefixes. It cannot enumerate unexpected
entries or prove that all group members and packet paths work. The audit
only reports differences. Test code performs repairs explicitly.

The full WSL run covers nine CTest groups, including the existing UDP and
telemetry database regressions. No physical ASIC, FRR peer or live traffic
was used. Production acceptance still needs producer-side replay and gap
detection, configuration subtree comparison, shared-memory consistency
checks, compensation for partial SDK writes, peer-visible failover and
traffic tests under load.
