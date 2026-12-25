# ThreadHive dependency compatibility

ThreadHive now builds with ESP-IDF v6.1.1 ([build steps](building.md),
[patches](../patches/README.md)). This page records why the lwIP workaround is
needed. The measurements were made on v5.5.4 and compared with later releases.

## Review of 24 December 2026

The review covered v5.5.4 and v5.5.7 for the classic ESP32-D0WDR2-V3 with an
EFR32MG24 RCP. The investigation compared source, archive machine code and target compiler
layout probes. No candidate firmware was built or tested on hardware.

| Dependency | v5.5.4 | v5.5.7 |
| --- | --- | --- |
| ESP-IDF | `735507283d5b2f9fb363a1901172dbd9e847945d` | `90072eb93770b5edeea9fe97456a240fc71645fd` |
| components/openthread/lib | `2e2d91a382ad6387ce77551c6adbb1514db12472` | `848c48ddc8f38a95cffdf1cbbf46acc8eb2311c8` |
| components/openthread/openthread | `a12ff0d0f54fd41954b45047fcdd08f302731c5f` | `f68b169415a074bb7e18caf8c2c30a52b70654ef` |
| components/lwip/lwip | `fd432e4ee2cfb7f7f1c7eb7227e0173412e7b84e` | `c6f2f878e7b0f86033214b85547d579be43351e3` |

SHA-256 of `components/openthread/lib/esp32/libopenthread_br.a`

- [v5.5.4 archive](https://github.com/espressif/esp-thread-lib/tree/2e2d91a382ad6387ce77551c6adbb1514db12472/esp32) — `f4d284260310e8b96f6efde5639b9d4fd4b2a107e922aac73cb4901fbe24cb1d`
- [v5.5.7 archive](https://github.com/espressif/esp-thread-lib/tree/848c48ddc8f38a95cffdf1cbbf46acc8eb2311c8/esp32) — `3450fec864d3bd41c49b2f940df3e04cdc32655c8b8e216b91e2ce3c04b448cb`

## Why native bridging requires the workaround

The [IDF build](https://github.com/espressif/esp-idf/blob/735507283d5b2f9fb363a1901172dbd9e847945d/components/openthread/CMakeLists.txt#L327)
links a target-specific prebuilt BR library. These measurements use the
Xtensa compiler flags with the layout macros varied in memory.

| struct netif property | ESP32 archive expectation and patched build | Unpatched bridge |
| --- | ---: | ---: |
| Size in bytes | 560 | 568 |
| Inline pointers | 4 | 6 |
| client_data | 0x1f0 | 0x1f0 |
| hostname | 0x200 | 0x208 |
| hwaddr | 0x208 | 0x210 |
| flags | 0x20f | 0x217 |
| num | 0x212 | 0x21a |

DHCP, ACD, IGMP and MLD6 occupy the four internal slots.
[lwipopts.h](https://github.com/espressif/esp-idf/blob/735507283d5b2f9fb363a1901172dbd9e847945d/components/lwip/port/include/lwipopts.h#L761)
reserves one ESP-NETIF owner slot when bridge or PPP is enabled.
`CONFIG_LWIP_NUM_NETIF_CLIENT_DATA=1` supplies the bridgeif slot.
ThreadHive keeps both extra IDs available out of line, including during
ESP-NETIF construction before netif_add. See the [full layout and lifecycle](../patches/esp-idf-v5.5.4-openthread-netif-abi.md).

In the pinned archive, esp_openthread_infra_if_init reads num at 0x212
and adds one. With six inline pointers this reads hwaddr[2], explaining
the invalid infrastructure index in [issue #19064](https://github.com/espressif/esp-idf/issues/19064).
The flags read is also misplaced. The library embeds and clears a 560-byte
s_nat64_netif passed to source-built lwIP. Growing the tail would still
exceed that allocation. This evidence does not explain every ND6 or TREL failure.

The archive member `esp_openthread_compat_test.c.obj` exports 19
`esp_openthread_check_netif_*_offset` functions and
`esp_openthread_check_netif_size`. Disassembly shows a supplied value
compared with a constant, returning 1 on equality or logging and returning
0 on mismatch.
No public prototypes or checker debug types were found. Verify signatures
before calling them on target. They cannot serve as C constant expressions.

## ESPHome and upstream comparison

[ESPHome PR #24609](https://github.com/esphome/esphome/pull/24609)
([head](https://github.com/esphome/esphome/commit/71cc162b07de659e968abd2aa3bba1634ce4c632),
[merge](https://github.com/esphome/esphome/commit/0b3f7e6869f7018eb54fc472b7a48146c0c619e2))
enables PPP only for P4 in `esphome/components/openthread/__init__.py`.
Its tests check generated configuration. The pinned P4 archive expects
564 bytes, flags at 0x213 and num at 0x216. PPP supplies the one extra
slot expected by that Ethernet build, consistent with [Espressif's P4 example](https://github.com/espressif/esp-idf/commit/ba9545abbf5b573b280a2c4c4c6e2c722ec43d94).
The bridge already triggers the same owner slot. Enabling PPP on ThreadHive
would leave the two extra slots in place and would not repair the mismatch.

In addition to the two pins above, these ESP32 archives all retained the
20 checks and the same size, state, hostname, flags and num expectations.

| Snapshot | ESP-IDF | esp-thread-lib |
| --- | --- | --- |
| v5.5.6 | `880a203ae603d08a94d06aa01e0d6761958e5e9e` | `33209823e559560f54dcd41cbf3dbdd27f46d569` |
| v6.0.3 | `76f5dedd9950a3012fee8fb7d5586df21fc67802` | `b6ec132ceaf84d5317b6bf78a5bb85b7cc9011ee` |
| v6.1.1 | `051e4c4eb20346e043cdd47bc388fde75ff8af63` | `4dd715391cfb2cf4d06825a17294514024e4dc12` |
| v6.2-beta1 | `9675f1c40ed1233502d2764767edf4537dec13e0` | `b7bc06ab3cb69d8058192f9177c01468880f4698` |
| master snapshot | `be3962c13405c525d8c5c5875ab1c0ef4b37b984` | `004b4f4cc0923e6253051997a41c345c641dda51` |

Both [v5.5.7 lwIP](https://github.com/espressif/esp-lwip/blob/c6f2f878e7b0f86033214b85547d579be43351e3/src/include/lwip/netif.h#L334)
and [master's lwIP](https://github.com/espressif/esp-lwip/blob/bff6b7d1b43765d392a578e9f77e576979080ffa/src/include/lwip/netif.h#L334)
still size the inline array by configuration. Both BR archives still embed
a 560-byte NAT64 netif. No inspected upgrade removes the need for compatibility work.

## Migration risks found for v5.5.7

- **Live failover is the main difficulty.** The [teardown contract](https://github.com/espressif/esp-idf/blob/90072eb93770b5edeea9fe97456a240fc71645fd/components/openthread/include/esp_openthread_border_router.h#L47)
  requires disabling Thread and IPv6 before BR deinit while the mainloop
  runs. ThreadHive keeps Thread active during backbone changes. See [backbone lifecycle](backbone-lifecycle.md)
  for how ThreadHive handles it on v6.1.1. The review did not establish runtime
  behavior outside the documented sequence.
- **Review patches hunk by hunk.** Upstream adds [TREL cleanup and counters](https://github.com/espressif/esp-idf/commit/6f09b0616f8c9ad6a26fa949da39100a04c22a9d)
  and [IPv6 discovery improvements](https://github.com/espressif/esp-idf/commit/8d1d263f101abd7733bc46d258c1f14c8920a784).
  Preserve ThreadHive's selected-backbone filter because [upstream discovery](https://github.com/espressif/esp-idf/blob/90072eb93770b5edeea9fe97456a240fc71645fd/components/openthread/src/port/esp_openthread_trel.c#L77)
  still caches the first matching interface. Recheck CLI and Ethernet hooks.
- **Requalify integration.** The [mainloop accessor fix](https://github.com/espressif/esp-idf/commit/7b91acd1386b8b8103dbef987a8a52f2f4b6b876)
  covers FD_SETSIZE only. Review [startup dataset behavior](https://github.com/espressif/esp-idf/commit/def9de4506c2f282a96afb513a07db7c40fcac86)
  and [Spinel buffer changes](https://github.com/espressif/esp-idf/commit/ebc05c49f7f37235e29cf826d5f3aad0ed6eb6f7).
  Verify persistence, memory use and EFR32MG24 UART operation at 115200 baud.

## Proposed regression gates

1. Verify the SDK and submodule revisions, compiler version, target, effective
   configuration and archive hash against a reviewed manifest before building.
2. Keep the existing static assertions. Compile a target probe with actual
   lwIP flags and compare size, alignment, all offsets and slot counts against
   the manifest. Check complete netif definitions in final ELF debug data.
3. Independently inspect archive checker constants and NAT64 symbol size.
   Stop for review on missing symbols, changed constants or unreadable formats.
   Optionally call verified checkers in a target test before network startup.
4. Require the unpatched bridge negative control to fail the layout check.
   Vary DHCP6, AUTOIP/ACD, PPP, IPv6 address count and extra slots in isolated
   CI. Reject incompatible layouts even when linking succeeds.
5. Run the [host sanitizer regression](../patches/tests/test_openthread_netif_lifecycle.py)
   for pre-add access, allocation failure, cleanup, removal and re-addition.
6. Before promotion, run [hardware checks](TESTING.md) for LAN DHCP,
   BR0 index and IPv6 discovery, NAT64, bidirectional TREL and repeated
   failover with continuous local Thread operation.
