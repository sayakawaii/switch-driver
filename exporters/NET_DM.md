# Checking hardware drop reports with NET_DM

The drop exporter subscribes to the Linux generic netlink family `NET_DM`,
group `events`. It leaves global drop-monitor settings alone. Use the procedure
below on an isolated lab switch whose driver exposes **devlink traps**. A SAI
TAM implementation that already emits compatible hardware alerts needs no
second producer. Check its actual message format first. A proprietary TAM or
Mirror-on-Drop record needs a platform adapter.

## Check the source

Run the following in the network namespace where the switch driver publishes
events. The exporter needs access to the NET_DM group. Some kernels require
`CAP_SYS_ADMIN` for this subscription.

```sh
devlink dev show
devlink -s trap show
devlink -s trap policer show
```

Confirm the relevant trap names and save the current actions and counters.

| Linux trap name (`detail`) | Exported `reason` | What to check |
|---|---|---|
| `ipv4_lpm_miss`, `ipv6_lpm_miss` | `forwarding_exception` | No matching route in the ASIC. Check CPU handling separately to determine final disposition. |
| `tail_drop` | `buffer_full` | The device could not enqueue the packet. NET_DM provides no hardware queue ID. |
| `ingress_flow_action_drop`, `egress_flow_action_drop` | `policy_drop` | Correlate the tuple and timestamp with the intended ACL rule and hit counter. |

A drop trap with action `drop` sends no copy to the CPU. If the platform
supports devlink-controlled drop traps, check policing and available CPU
capacity before a low-rate test. For example, where the original action
was `drop`, enable a single test trap using the actual device ID.

```sh
DEV=pci/0000:01:00.0
devlink trap set "$DEV" trap tail_drop action trap
```

Leave exception actions and SAI-managed traps under platform control.
If the device lacks the trap or its driver uses different names, verify the
platform mapping before relying on the results.

## Start a temporary hardware capture

Run `dropwatch` interactively with the privileges needed by the host kernel.
Check `help` for hardware and packet-mode support. Use `show` to save the old
alert mode and truncation length. These kernel settings affect other monitors.
If a capture is already running, coordinate with its owner and reuse its
packet feed. Only start a new session on an idle lab system.

```text
show
set sw false
set hw true
set alertmode packet
set trunc 256
start
```

Leave this session running. Start `sd-exporter dropmon` in another shell
with the [exporter configuration](README.md). On a shared host, set
`SD_EXPORTER|dropmon` field `netdev` to the actual input device name from
NET_DM. This field filters the incoming event. The separate `interface`
field selects the outgoing management device. Without a `netdev` filter,
all matching hardware traps in the feed can qualify, including unrelated
devices. NET_DM has no switch-driver session ID.

## Verify delivery and restore the lab

1. Send a small known test flow for each enabled class. Compare the device
   trap counter delta, the hardware alert in dropwatch and the UDP report
   on the collector. Confirm management egress with a narrow capture,
   e.g. `tcpdump -ni eth0 'udp and dst host 192.0.2.50 and dst port 9000'`
   using the real management interface and collector endpoint.
2. Check `reason`, `detail`, `ingress_port` and the outer tuple. For VXLAN
   (UDP 4789) or IP-in-IP, verify the inner tuple when enabled and captured.
   With `inner_headers=false`, both the decoded inner tuple and raw inner
   bytes are omitted. Test the same flow against IPv4 and IPv6 collectors.
3. Stop the capture you started with Ctrl-C. Check `stats` for kernel
   reporting losses. The dropwatch tail-drop statistic counts missed
   notifications in kernel queues. The switch's `tail_drop` trap describes
   a different event. Restore the saved settings with `set alertmode` and
   `set trunc`, check `show`, then `exit`. Restore any trap action changed
   for the test, e.g. `devlink trap set "$DEV" trap tail_drop action drop`
   if that was the saved action. Recheck `devlink -s trap show`.

The reader accepts kernel-originated hardware packet alerts with known trap
names and a captured Ethernet frame. It skips summary messages, software
drops, unknown traps and invalid lengths. If the device omits the ingress
name, the field is empty and an explicit input filter rejects the event.
Unknown timestamps, queue IDs and original lengths are omitted. The encoder
needs a decodable IPv4 or IPv6 header. Short captures may lack ports or the
inner header. The raw prefix ends at the decoded headers, up to 256 bytes.

See the [Linux devlink trap definitions](https://docs.kernel.org/networking/devlink/devlink-trap.html),
[kernel packet alert layout](https://github.com/torvalds/linux/blob/master/net/core/drop_monitor.c),
[dropwatch commands](https://manpages.debian.org/testing/dropwatch/dropwatch.1.en.html)
and [devlink trap commands](https://man7.org/linux/man-pages/man8/devlink-trap.8.html).
