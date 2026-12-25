# TREL peer recovery after an Ethernet interruption

**Fixed.** After Ethernet was interrupted for roughly 2 to 5 minutes, a border router could stay without TREL peers for up to about 55 minutes, although the network was back. A small correction to the mDNS component solves this in simulation and, within the tested conditions, on hardware. The remaining limits are listed [below](#what-is-still-open).

## The fault

1. When Ethernet drops, ThreadHive stops TREL. OpenThread clears its peer table, but the mDNS component keeps cached records.
2. The peer's address and port expire after 120 s. The service pointer (PTR) stays for up to 300 s once nobody is browsing.
3. When TREL restarts in between, the query lists the pointer as a [known answer](https://www.rfc-editor.org/rfc/rfc6762#section-7.1). The peer correctly stays silent, so the missing address never arrives.

Both sides contribute. The mDNS component (1.16.0 and later) claims to know the answer without checking that it still has the service's other records. ThreadHive triggers this by stopping TREL whenever the backbone is lost. Any application that stops browsing and resumes a few minutes later could be affected.

## The fix

A cached service now counts as a known answer only while its port, TXT and address records are fresh too, meaning at least half of their lifetime is left. RFC 6762 sets the same limit for the pointer itself. Otherwise the peer is asked and sends everything again. The component's own one-shot queries already leave out incomplete services; its browse path did not.

- It is about 30 lines, kept as a [patch](../patches/espressif__mdns-1.16.1-known-answers.patch) for Espressif's mDNS 1.16.1. The build uses a [patched local copy](../examples/basic_thread_border_router/components/espressif__mdns) of that release.
- It adds no polling, delays or restarts, and needs no SDK change.
- The patch also applied to the component's `master` branch on 25 December 2026, which still had the fault. **It has not been submitted upstream yet.** Once a release contains a fix, the local copy can be deleted.

**Alternative for later.** OpenThread can manage discovery itself through its DNS-SD interface, which looks up each record separately. That is the better long-term direction and works with this fix. On 25 December 2026 it was not in ESP-IDF v6.1.1 or the 6.x release branches, and it brings a newer OpenThread and prebuilt library that need requalification.

## Evidence from simulation

[`tests/trel_recovery`](../tests/trel_recovery) links two copies of the real mDNS component and lets them exchange real packets on a simulated clock. It needs gcc and the patched SDK, and takes a few seconds:

```sh
mdns=examples/basic_thread_border_router/components/espressif__mdns
python patches/tests/test_mdns_patch.py
tests/trel_recovery/run.sh "$mdns" "$IDF_PATH"

# Negative control: the registry release must still show the fault.
cp -r "$mdns" /tmp/mdns-registry
patch -R -p1 -d /tmp/mdns-registry < patches/espressif__mdns-1.16.1-known-answers.patch
tests/trel_recovery/run.sh --expect-fault /tmp/mdns-registry "$IDF_PATH"
```

Eight cache ages per length. *Stuck* means no peer within 60 s of the TREL restart.

| Interruption | mDNS 1.16.1 | With the fix |
| --- | --- | --- |
| 5, 15, 20.6 s | 0 of 8 stuck | 0 of 8 |
| 30, 45, 60, 90 s | 1, 2, 3, 6 of 8 | 0 of 8 |
| 120, 154, 208.6, 232, 290 s | **8 of 8** | **0 of 8** |
| 330, 352.6 s | 0 of 8 | 0 of 8 |

Restarting TREL with the cable left in gave the same counts, so a cable is not needed to trigger the fault.

**Limits.** The TREL port and OpenThread's peer table are models. lwIP, the Ethernet driver and its multicast filters are absent. The test assumes that OpenThread accepts peers before the first cached result arrives, which the source makes very likely but does not guarantee.

## Evidence from hardware

Two units, A and B, on one Ethernet segment and within radio range. Only B's cable was pulled. Times run from link loss to the TREL restart.

| Previous firmware | Result | Firmware with the fix | Result |
| --- | --- | --- | --- |
| 20.6 s | Peer found in 20 ms | 20.6 s | Found within 30 ms |
| 158.6 s | **No peer for more than 14 minutes**, until B was reset | 152.6 s | **Found in 120 ms** |
| 208.6 s | **No peer for about 816 s**, until TREL was restarted on A | ~186.6 s | **Found in 150 ms** |
| 236.6 s | Returned about 315 s after the link, when the dataset on A changed | | |
| 352.6 s | Found in 140 ms | 412.6 s | Found in 120 ms |

With the fix, no reset or manual TREL command was needed. Pings then worked in both directions at about 32 ms, compared with 90 to 105 ms over radio. Both units kept their Thread roles and partition throughout. [Hardware validation](hardware-validation.md#trel-recovery-trials) has the details.

## What is still open

- **The mechanism is not proven on hardware.** The simulation shows how the fault arises and that the fix removes it. The hardware shows that recovery now works. No packet capture links the two.
- **The trials were few and not fully controlled.** Cache ages were not measured, and other border routers on the network may have influenced discovery.
- **Radio fallback failed once**, during the 186.6 s interruption: 0 of 10 pings. It worked in every later measurement. The cause is unknown.
- **No radio path.** The units could always reach each other by radio. TREL as the only connection is untested.
- **A break between two switches** does not restart TREL on either unit, so this fix does not act there.
- **"Multi-AIL" warnings** still appear about ten minutes after the backbone returns, although both units share one segment and TREL works. OpenThread raises them when it has not heard other border routers' Router Advertisements for 600 s. This is a separate, unexplained issue.

Related upstream report: [esp-idf #19017](https://github.com/espressif/esp-idf/issues/19017) describes a similar one-sided loss of peers with an older mDNS version. Its cause may differ.
