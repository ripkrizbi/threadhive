# Hardware validation

Results from SONOFF Dongle-M units (classic ESP32, 16 MB flash, EFR32MG24 radio with SONOFF RCP firmware 2.4.5 at 115200 baud). December 2026.

This is prototype evidence from a few runs on a small bench. **It is not a qualification.**

## Current firmware

ESP-IDF 6.1.1 with the [corrected mDNS component](trel-recovery.md), ELF SHA-256 `2bb9ff436ea98cb62184a04aa5e90a9d38dc74958322431afcdbb5dd3d1805d8`. The firmware sources in this repository are those used for that build.

### TREL recovery trials

Two units, A and B, on one Ethernet segment and within radio range, with a test dataset. B's Ethernet cable was pulled four times. No reset or manual TREL command was used.

| Trial | Cable out | Link loss to TREL restart | Peer found after restart | Pings, cable out | Pings, restored |
| --- | --- | --- | --- | --- | --- |
| Medium I | ~182 s (inferred) | ~186.6 s | 150 ms | **A to B: 0 of 10** | 20 of 20, about 34 ms |
| Medium II | 148 s | 152.6 s | 120 ms | 60 of 60, about 96 ms | 20 of 20, 3 duplicates |
| Short | 18 s | 20.6 s | 0 to 30 ms | Not measured | 20 of 20, about 32 ms |
| Long | 408 s | 412.6 s | 120 ms | B to A: 10 of 10, 101 ms | 20 of 20, about 31 ms |

- More than six minutes after the last restart, both units still listed each other as peers. Neither had changed role or partition, or spent any further time detached.
- TREL counters: A 819 packets in and 958 out; B 809 in and 810 out, with 5 send failures.
- Persistence for five minutes was confirmed after Medium II and Long only.
- The failed radio fallback in Medium I is unexplained. It did not happen again.

[TREL recovery](trel-recovery.md#what-is-still-open) lists what these trials do not show.

## Same firmware before the mDNS correction

ELF SHA-256 starting `334a3dd06`. The later firmware differs only in the mDNS correction and in the source paths embedded in log texts. These results were not repeated with it.

**Two units, A and B, on one Ethernet segment and within radio range**, with a test dataset and no operational units

| Function | Result |
| --- | --- |
| Replace, restore and keep the active dataset | Pass |
| Both units join one partition and reach each other | Pass |
| Backbone Router election and NAT64 prefix coordination | Pass |
| Ethernet loss and return | Pass, except TREL recovery |
| TREL peer recovery after an Ethernet interruption | **Fail** after 2 to 5 minutes. Corrected in the current firmware |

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

- Link detection sometimes took 15 to 60 s after the cable was inserted, or after the Ethernet driver started.
- Router Solicitation errors appear before DHCP completes. They clear without action.
- An intermittent `ERR_IF` when sending over TREL on ESP-IDF 5.5.4 later stopped with the same firmware file. Cause unknown.
- "Multi-AIL" warnings appear although the units share one segment and TREL works, for example about ten minutes after the backbone returns.
- Duplicate replies appear briefly when traffic moves between radio and TREL.
- A 5.5.4 unit once entered a boot loop, and once left its Thread network. A partial dataset overwrite through the web interface is suspected. It prompted the dataset work.

## Not tested on hardware

- Units with **no radio path** between them
- A network break between two switches, where neither unit loses its link
- Switching between Ethernet and Wi-Fi on ESP-IDF 6.1.1
- The Ethernet to Wi-Fi bridge on ESP-IDF 6.1.1
- Power loss during a dataset change
- Multicast payloads and NAT64 traffic from end to end
- Home Assistant integration and Matter commissioning
- Long-term stability
