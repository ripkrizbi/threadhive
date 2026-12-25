# Hardware validation

Results from SONOFF Dongle-M units (classic ESP32, 16 MB flash, EFR32MG24 radio with SONOFF RCP firmware 2.4.5 at 115200 baud). December 2026.

This is prototype evidence from single runs on a small bench. **It is not a qualification.**

## Current firmware

ESP-IDF 6.1.1, ELF SHA-256 starting `334a3dd06`. The firmware sources in this repository are those used for that build.

**Two units, A and B, on one Ethernet segment and within radio range**, with a test dataset and no operational units

| Function | Result |
| --- | --- |
| Replace, restore and keep the active dataset | Pass |
| Both units join one partition and reach each other | Pass |
| Backbone Router election and NAT64 prefix coordination | Pass |
| Ethernet loss and return | Pass, except TREL recovery |
| TREL peer recovery after an Ethernet interruption | **Fail**, see [TREL recovery](trel-recovery.md) |

**Thread traffic with and without TREL**

| Phase | Mean round trip | Replies |
| --- | --- | --- |
| TREL on | 30.4 ms | 10 of 10 |
| TREL filtered; no outgoing TREL packets | 90.3 ms | 9 of 10 |
| TREL on again, settled | 30.3 ms | 10 of 10 |

Duplicate replies appeared briefly after TREL was turned on again. The units were in radio range, so this shows that TREL carried traffic, **not** that TREL alone can connect them.

## Earlier builds

**ESP-IDF 6.1.1 before dataset import** (ELF `7697519e6`), one unit:

- Started without Ethernet and became leader 8.4 s after boot.
- Completed three cable cycles with one attach attempt and no unexpected reset or detachment.
- Withdrew the Backbone Router on each removal and returned as Primary on each restoration.
- Suspension took 50 ms and rebinding 20 ms. DHCP completed about 4.6 s after link-up.

**First ESP-IDF 6.1.1 build.** Boot loop: it required a radio capability that the RCP does not provide. Fixed, with a build check to prevent it. Other RCP mismatches can still cause a boot loop.

**ESP-IDF 5.5.4 with dataset guards** (ELF `da13fa18`), one unit:

- Rejected 16 malformed dataset and join requests without changing the stored dataset.
- **Failed when Ethernet was removed** with no Wi-Fi configured: an upstream DNS error ended the OpenThread task and the unit rebooted. The dataset survived. This was not seen in the 6.1.1 cable cycles.

**ESP-IDF 5.5.4 with the bridge.** Forwarded LAN DHCP and internet traffic between Ethernet and Wi-Fi clients, with intermittent HTTP resets.

## Unexplained observations

- Link detection sometimes took 15 to 60 s after the cable was inserted.
- Router Solicitation errors appear before DHCP completes. They clear without action.
- An intermittent `ERR_IF` when sending over TREL on ESP-IDF 5.5.4 later stopped with the same firmware file. Cause unknown.
- "Multi-AIL" warnings appeared although the units shared one segment.
- A 5.5.4 unit once entered a boot loop, and once left its Thread network. A partial dataset overwrite through the web interface is suspected. It prompted the dataset work.

## Not tested on hardware

- Units with **no radio path** between them
- Switching between Ethernet and Wi-Fi on ESP-IDF 6.1.1
- The Ethernet to Wi-Fi bridge on ESP-IDF 6.1.1
- Power loss during a dataset change
- Multicast payloads and NAT64 traffic from end to end
- Home Assistant integration and Matter commissioning
- Long-term stability
