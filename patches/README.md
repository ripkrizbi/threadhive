# ESP-IDF patches

ThreadHive needs a patched SDK. Apply the patches to a separate copy; [building](../docs/building.md) has the commands.

## Current: ESP-IDF v6.1.1

Base commit `051e4c4eb20346e043cdd47bc388fde75ff8af63`.

| Patch | Purpose |
| --- | --- |
| `esp-idf-v6.1.1-threadhive.patch` | Sends OpenThread command output to a second destination, for the TCP command line. Limits TREL discovery to the selected backbone interface |
| `esp-idf-v6.1.1-netif.patch` | Keeps lwIP's `struct netif` at the 560 bytes that Espressif's prebuilt border router library expects, while the Ethernet to Wi-Fi bridge is enabled. Also changes the nested `components/lwip/lwip` repository |

The second patch works around [esp-idf #19064](https://github.com/espressif/esp-idf/issues/19064). The [design and measurements](esp-idf-v5.5.4-openthread-netif-abi.md) were made on v5.5.4 and carried over. [Dependency compatibility](../docs/dependency-compatibility.md) compares other SDK versions.

Compile-time assertions stop the build if the layout changes. `tests/` holds the regression tests; see [testing](../docs/TESTING.md).

## mDNS component

`espressif__mdns-1.16.1-known-answers.patch` corrects [TREL peer recovery](../docs/trel-recovery.md). It is **already applied** to the copy of Espressif's mDNS 1.16.1 in `examples/basic_thread_border_router/components/espressif__mdns`, so there is nothing to do. It changes `mdns_browser.c`, `mdns_cache.c` and `private_include/mdns_private.h`; all other files are as released.

## Historical: ESP-IDF v5.5.4

Used by commits before the 6.1.1 migration, on base commit `735507283d5b2f9fb363a1901172dbd9e847945d`. Not needed for current builds.

- `esp-idf-v5.5.4-sonoff-donglem.patch`
- `esp-idf-v5.5.4-openthread-netif-abi.patch`
- `esp-idf/0001-openthread-cli-secondary-output.patch`, already part of the first

## Licensing

The patches change ESP-IDF and Espressif's mDNS component (both Apache-2.0), and ESP-IDF's copy of lwIP (BSD-3-Clause). Each change is under the licence of the file it modifies.
