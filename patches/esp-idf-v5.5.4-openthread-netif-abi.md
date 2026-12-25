# ESP32 OpenThread BR / bridge netif ABI workaround

The v6.1.1 patch uses the same design. Offsets below were measured on v5.5.4.

Scope: ESP-IDF v5.5.4, commit 735507283d5b2f9fb363a1901172dbd9e847945d,
ESP32, OpenThread border router, native ESP-NETIF bridge.
Archive: esp-thread-lib commit 2e2d91a382ad6387ce77551c6adbb1514db12472.
Unmodified archive SHA-256:
`f4d284260310e8b96f6efde5639b9d4fd4b2a107e922aac73cb4901fbe24cb1d`.

## Audit and choice

Tail relocation was rejected. `nm -CS` identifies `s_nat64_netif` in
`nat64_netif.cpp.obj` as a 0x230-byte static object. Disassembly of
`nat64_netif_init` shows a 0x230-byte memset, followed by
`nat64_netif_do_init` passing that object to source-built `netif_add`.
Increasing the structure size therefore is not ABI-safe.

The infrastructure interface does receive the ESP-NETIF-owned pointer through
`esp_netif_get_netif_impl`; that does not cover the separately embedded NAT64
interface. ESP-NETIF allocates its objects with source-built sizeof(struct netif).

The archive reads num at 0x212 and flags at 0x20f, including infra init/state,
receive handling, and NAT64 initialization. Preserving only these two fields
would be insufficient: preserve every stock member and the 560-byte size.
The stock four internal client pointers remain at 0x1f0. No prebuilt object
needs the two newly allocated client IDs; these are used by source-built
ESP-NETIF and bridgeif through the client-data API. The only direct array
accesses found in source were the header API macro and the zeroing in netif_add.
Linked Wi-Fi archive symbol scans found no netif references; this is supporting
evidence, not proof about all opaque binary internals.

## Implementation

`lwipopts.h` enables a narrowly scoped local compatibility macro for
ESP32 + OpenThread BR + bridge. `netif.h` retains only the four internal
client slots in the struct. `netif.c` supplies a side table for additional IDs,
explicitly prepared during ESP-NETIF construction before its owner-pointer
write, or at netif_add entry for other netifs. Preparation is idempotent.
netif_add zeros all extra slots before initialization, matching the inline
client-data reset. Init failure and successful removal release the entry;
ESP-NETIF destruction also releases it, covering objects never added.
Release is idempotent, so destruction after removal cannot double-free. Internal IDs retain their inline addresses. Additional IDs retain
normal get/set lvalue behavior and per-netif isolation. The allocation API
and its ID limits are unchanged. A failed side-table allocation returns NULL
from netif_add; no undersized binary-owned netif is enlarged or overwritten.

The side-table list is protected during traversal/update. As with ordinary
client data, callers must preserve the netif lifetime while using its slot;
extra slots are valid after explicit preparation through remove callbacks.
Preparation/addition/destruction are serialized by the lwIP core; the getter
never allocates and does not require netif_list membership.
No dynamic bridge redesign or binary patching is included.

Both required slots remain available: LWIP_ESP_NETIF_DATA=1 plus
CONFIG_LWIP_NUM_NETIF_CLIENT_DATA=1. Each side-table entry is 16 bytes on ESP32
(two pointers and two data pointers), plus allocator overhead. Lookups of
extra IDs are linear in the small number of registered interfaces.

Compile-time assertions in netif.c check every measured field, sizeof, the
internal client-ID count, and minimum extra-slot count. Other layout-affecting
configuration changes must not bypass these guards; other targets/archives
need a separate audit. Keep the shipped archive unchanged.

## Compiler-measured layouts

Probe objects used the actual Xtensa compiler and project compilation flags,
then standalone linking and DWARF inspection. The stock probe used a temporary
copy of sdkconfig.h with only bridge disabled and client-data count zero.
The active project configuration was not changed for that probe.

| Field | Stock | Bridge before fix | Corrected |
|---|---:|---:|---:|
| `sizeof` | `0x230` (560) | `0x238` (568) | `0x230` (560) |
| `next` | `0x0` (0) | `0x0` (0) | `0x0` (0) |
| `ip_addr` | `0x4` (4) | `0x4` (4) | `0x4` (4) |
| `netmask` | `0x1c` (28) | `0x1c` (28) | `0x1c` (28) |
| `gw` | `0x34` (52) | `0x34` (52) | `0x34` (52) |
| `ip6_addr` | `0x4c` (76) | `0x4c` (76) | `0x4c` (76) |
| `ip6_addr_state` | `0x16c` (364) | `0x16c` (364) | `0x16c` (364) |
| `ip6_addr_valid_life` | `0x178` (376) | `0x178` (376) | `0x178` (376) |
| `ip6_addr_pref_life` | `0x1a8` (424) | `0x1a8` (424) | `0x1a8` (424) |
| `input` | `0x1d8` (472) | `0x1d8` (472) | `0x1d8` (472) |
| `output` | `0x1dc` (476) | `0x1dc` (476) | `0x1dc` (476) |
| `linkoutput` | `0x1e0` (480) | `0x1e0` (480) | `0x1e0` (480) |
| `output_ip6` | `0x1e4` (484) | `0x1e4` (484) | `0x1e4` (484) |
| `status_callback` | `0x1e8` (488) | `0x1e8` (488) | `0x1e8` (488) |
| `state` | `0x1ec` (492) | `0x1ec` (492) | `0x1ec` (492) |
| `client_data` | `0x1f0` (496) | `0x1f0` (496) | `0x1f0` (496) |
| `hostname` | `0x200` (512) | `0x208` (520) | `0x200` (512) |
| `mtu` | `0x204` (516) | `0x20c` (524) | `0x204` (516) |
| `mtu6` | `0x206` (518) | `0x20e` (526) | `0x206` (518) |
| `hwaddr` | `0x208` (520) | `0x210` (528) | `0x208` (520) |
| `hwaddr_len` | `0x20e` (526) | `0x216` (534) | `0x20e` (526) |
| `flags` | `0x20f` (527) | `0x217` (535) | `0x20f` (527) |
| `name` | `0x210` (528) | `0x218` (536) | `0x210` (528) |
| `num` | `0x212` (530) | `0x21a` (538) | `0x212` (530) |
| `ip6_autoconfig_enabled` | `0x213` (531) | `0x21b` (539) | `0x213` (531) |
| `rs_count` | `0x214` (532) | `0x21c` (540) | `0x214` (532) |
| `igmp_mac_filter` | `0x218` (536) | `0x220` (544) | `0x218` (536) |
| `mld_mac_filter` | `0x21c` (540) | `0x224` (548) | `0x21c` (540) |
| `acd_list` | `0x220` (544) | `0x228` (552) | `0x220` (544) |
| `loop_first` | `0x224` (548) | `0x22c` (556) | `0x224` (548) |
| `loop_last` | `0x228` (552) | `0x230` (560) | `0x228` (552) |
| `loop_cnt_current` | `0x22c` (556) | `0x234` (564) | `0x22c` (556) |
| `reschedule_poll` | `0x22e` (558) | `0x236` (566) | `0x22e` (558) |

## Verification and limits

The host sanitizer test compiles the actual side-table implementation and
the actual netif_add/netif_add_noaddr/netif_remove functions, with unrelated
IP/driver machinery disabled or stubbed. It checks construction-time access,
all six IDs inside an init callback before netif_list insertion, inline-slot
addresses, isolation, re-add zeroing, allocation failure, init failure with
and without prior preparation, removal callback access, destruction before
addition, repeated release and canary preservation. Run:

```bash
python patches/tests/test_openthread_netif_lifecycle.py "$IDF_PATH"
```

Target compile-time guards and final
ELF DWARF/disassembly are the independent target-layout checks. Host tests do
not exercise FreeRTOS synchronization or hardware traffic.

Hardware validation is required: LL-address log disappearance; actual BR0 index
versus OT infrastructure index; valid IPv6 link-local; successful outgoing RA,
RS and NS; NAT64 Thread-to-IPv4 traffic; LAN DHCP and transparent AP forwarding;
TREL peer/counter recovery; repeated Ethernet disconnect/reconnect without
panics, heap growth or BR/TREL loops. ND6 errors have a separate raw-send return
path: if they remain, collect the raw error and IPv6 source/destination state.

## Reboot diagnosis and lifecycle correction

The hardware-tested ELF SHA-256 was
`9f3c92210e2849bd1ad3f58e98bfe6add6dddc42fad950ab04d3184721b1b881`.
Its decoded call chain was:

```
tcpip_thread (tcpip.c:136)
  esp_netif_api_cb (esp_netif_lwip.c:200)
    esp_netif_new_api (esp_netif_lwip.c:855)
      lwip_set_esp_netif (esp_netif_lwip.c:410)
        netif_esp_br_client_data (netif.c:393)
          __assert_func (assert.c:81)
            esp_system_abort (esp_system_chip.c:87)
              panic_abort (panic.c:477)
```

These line numbers refer to that failing ELF. The object is the heap-allocated
OpenThread ESP-NETIF created by ot_task_worker after esp_openthread_init, before
its glue attachment and before Ethernet/BR0 startup. It is not s_nat64_netif.
The stack trace alone does not provide its numeric heap address. Requested ID
4 is ESP-NETIF's owner-pointer slot, reserved in tcpip_init_done; bridge uses 5.
The setter runs during esp_netif_new_api, before any netif_add call.
The original side-table allocation already preceded the init callback, but
incorrectly excluded this legitimate earlier ESP-NETIF construction lifecycle.
The previous helper-only tests did not exercise it.

netif_add_noaddr delegates to netif_add. After argument checks, netif_add
prepares and zeros extra slots, resets the inline slots and interface state,
sets address/state/input/number fields, then invokes the driver init callback.
Only after callback success does it resolve the unique number and insert the
netif into netif_list. Client-data access during this callback is legitimate.
Allocation failure returns NULL without invoking the callback. Init failure
releases the provisional entry. There are no further recoverable failures
after successful initialization in this configuration. Removal callbacks run
before side-table release. An unlisted object is ignored by netif_remove's
unlink path, so ESP-NETIF destruction explicitly releases any remaining entry.
ESP-NETIF preparation failure frees the new netif and parent allocations before
publishing the object; later configuration failures use the destroy path.
No generic lazy allocation, structure enlargement, or archive changes are used.

The companion .patch records four source changes with paths relative to
ESP-IDF, including its nested lwIP submodule. Do not discard existing IDF
patches when applying it to another checkout.
