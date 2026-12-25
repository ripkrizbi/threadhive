# TREL peer recovery after an Ethernet interruption

**Open fault.** After its Ethernet link was interrupted, a border router could stay without TREL peers for many minutes, although the network was back. The explanation below comes from reading the source and from simulation. It fits the hardware observations but **has not been proven on hardware**, and no fix has been chosen.

## Observed on hardware

Two Dongle-M units, A and B, on one Ethernet segment and within radio range. Firmware ELF `334a3dd06`, ESP-IDF 6.1.1, mDNS component 1.16.1. Only B was unplugged.

| | First interruption | Second interruption |
| --- | --- | --- |
| Ethernet down | 232 s | 154 s |
| Time until TREL restarted, from link loss | about 236.6 s | about 158.6 s |
| Outcome | Peer found about 315 s after the link returned, at the same time as a dataset change on A | No peer more than 14 minutes after the link returned |

- After the second interruption, B completed DHCP, selected its backbone and bound its TREL socket within 5 s. Only discovery failed.
- Thread traffic fell back to radio, with about 90 ms round trips, some loss and duplicates.
- Sending over TREL failed with `error:Abort`. OpenThread returns this when it knows no peer.
- Restarting B restored the peer 120 ms after the TREL socket was bound. A was left alone. A restart is not an acceptable solution.

## Likely cause

1. When Ethernet drops, ThreadHive stops TREL. OpenThread then clears its peer table, but the mDNS component keeps cached records.
2. A's address and port records expire after 120 s. The service pointer (PTR) lasts longer: up to 300 s once nobody is browsing.
3. After an outage between those times, only the pointer is left. TREL restarts and gets a cached result without an address, which the ESP-IDF TREL port ignores.
4. B queries again, but lists the pointer as a [known answer](https://www.rfc-editor.org/rfc/rfc6762#section-7.1). A therefore correctly stays silent.
5. Nothing asks for the missing records. B stays without a peer until the pointer is due for refresh, A announces itself, or another host's query prompts A to answer.

**Where the fault lies.** Both sides contribute. The mDNS component (1.16.0 and later) suppresses the answer without checking that it still has the service's other records. ThreadHive triggers this by stopping and restarting TREL around every loss of the backbone. The ESP-IDF 6.1.1 TREL port does not do that by itself. Other applications that stop browsing and resume a few minutes later could be affected.

## Reproduce it without hardware

[`tests/trel_recovery`](../tests/trel_recovery) links two copies of the unmodified mDNS component and lets them exchange real packets on a simulated clock. It needs gcc, the patched SDK and the component downloaded by a [build](building.md):

```sh
tests/trel_recovery/run.sh examples/basic_thread_border_router/managed_components/espressif__mdns "$IDF_PATH"
```

Results with mDNS 1.16.1, eight cache ages per outage length:

| Outage | TREL restarted, cable pulled | TREL restarted, cable left in | OpenThread-managed DNS-SD (model) |
| --- | --- | --- | --- |
| 5 and 15 s | 0 of 8 stuck | 0 of 8 | 0 of 8 |
| 30, 45, 60, 90 s | 1, 2, 3, 6 of 8 | 1, 2, 3, 6 of 8 | 0 of 8 |
| 120 to 290 s | **8 of 8** | **8 of 8** | 0 of 8 |
| 300 s and longer | 0 of 8 | 0 of 8 | 0 of 8 |

*Stuck* means no peer 60 s after the restart. Stuck runs took about 50 to 55 minutes to recover. Both hardware interruptions fall in the 120 to 290 s range. The second column shows that a cable is not needed to trigger the fault.

### Limits of the simulation

- The TREL port and OpenThread's peer table are models. lwIP, the Ethernet driver and its multicast filters are absent, so a pass does not prove that hardware works.
- It assumes that OpenThread accepts peers before the cached result arrives. In a variant with the opposite order, even a 5 s outage failed. Which order occurs on the device is unknown.
- The DNS-SD column models the sequence of lookups. The real OpenThread and Espressif library code was not run.

## Not explained by this

Ten minutes after the second interruption, B logged `MultiAilDetect: BRs on multi AIL detected`, although both units shared one segment. OpenThread raises this when other border routers are missing from Router Advertisements for 600 s. The timer started as the link returned.

A stale mDNS cache cannot cause that. B may also have lost some multicast reception after the link cycle. The ESP32 Ethernet controller has only eight multicast filter slots, so exhaustion is one possibility, but there is no direct evidence. The same warning has also appeared 600 s after a normal attachment.

## Hardware test

Hardware runs with interruptions of 15, 200 and 330 s are planned.

| Result | Meaning |
| --- | --- |
| 15 and 330 s recover, 200 s does not | Explanation supported |
| 15 s fails too | The order of startup events also matters |
| 330 s fails, or 200 s recovers by itself | Explanation wrong or incomplete |

While B is stuck, restarting TREL on A should restore B's peer. Use an isolated network. Other border routers or service browsers on it can hide the fault, because their queries prompt an answer.

## Options for a fix

| Option | Assessment |
| --- | --- |
| Let OpenThread manage discovery through its DNS-SD interface | Preferred direction. It looks up port, TXT data and address separately, so missing records are requested. Espressif added it to ESP-IDF `master` and `release/v5.5` in December 2026. It was not in v6.1.1 or the 6.x release branches on 25 December 2026. It also brings a newer OpenThread and prebuilt library, which need requalification |
| Make the mDNS component request the missing records | Small, and helps every user of the component. Needs upstream acceptance |
| Leave TREL running when the same interface returns | Not preferred: keeps stale peers and does not cover a change between Ethernet and Wi-Fi |

A fix must pass the simulation at every length, then restore the peer on hardware after 15, 154, 200, 232 and 330 s interruptions with traffic in both directions.

Related upstream report: [esp-idf #19017](https://github.com/espressif/esp-idf/issues/19017) describes a similar one-sided loss of peers with an older mDNS version. Its cause may differ.
