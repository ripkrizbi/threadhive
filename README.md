# ThreadHive

ThreadHive is experimental firmware that turns the **SONOFF Dongle-M** into a standalone, Ethernet-connected Thread border router. Its focus is keeping a Thread network running, and connected between border routers, when radio coverage or the wired network is imperfect.

> [!WARNING]
> **This is engineering work in progress, not production firmware.** There are no binary releases. The management interface has no authentication and can reveal Thread network credentials, so use it only on a trusted, isolated network. See [limitations](#current-limitations).

## Origins and thanks

ThreadHive owes a great deal to **[Scoobler's standalone OTBR firmware for the SONOFF Dongle-M](https://github.com/Scoobler/esp-thread-br-sonoff-donglem)**. Scoobler's pioneering work showed that this small device can be a complete Thread border router in its own right, and it was an important inspiration for this project. ThreadHive's RGB LED driver is adapted from Scoobler's code. If you want Dongle-M firmware with releases, a web flasher and documentation today, start there.

ThreadHive began as an exploration of complementary questions: how Thread can keep running when the backbone disappears, how stable TREL is, and how border routers can recover on their own. The projects are meant to complement each other, not compete.

The hoped-for outcome is convergence: contributing what proves useful to Scoobler's project, Espressif and OpenThread, and then following a maintained upstream firmware instead of keeping a permanent fork. This is the author's intention. No collaboration or endorsement has been agreed.

## Why

The original problem is a multi-floor home where reinforced concrete makes Thread radio links between floors unreliable. Ethernet already reaches every floor. With a border router on each one, Thread traffic can cross between floors over the cable using **TREL** (Thread Radio Encapsulation Link), while each border router serves the devices near it by radio.

The broader aim is to stop radio propagation from dictating the shape of a Thread network. Separate areas of coverage should act as one logical network over an existing IP backbone, even where no direct IEEE 802.15.4 path exists between them. Possible uses:

- Multi-floor buildings with poor radio propagation between floors
- Large buildings with gaps in Thread coverage
- Separate buildings on a suitable shared network
- Automation sites with Ethernet but no continuous Thread coverage

Home Assistant is the main intended environment, providing home automation and Matter management. The border routers run on their own and should not need Home Assistant to be available. Nothing in the design is meant to be specific to Home Assistant.

A second use is combining a Thread border router with a Wi-Fi access point, so that one PoE-powered device per location provides both.

## Architecture

```mermaid
flowchart TB
    subgraph LAN["Shared Ethernet segment (same VLAN)"]
        HA["Home Assistant<br/>Matter controller"]
        OTBR["Home Assistant's<br/>border router"]
        A["ThreadHive A<br/>Ethernet / PoE"]
        B["ThreadHive B<br/>Ethernet / PoE"]
    end
    HA --- OTBR
    HA --- A
    HA --- B
    OTBR <-. "TREL" .-> A
    A <-. "TREL" .-> B
    OTBR <-. "TREL" .-> B
    A == "802.15.4 radio" ==> D1["Thread devices, area 1"]
    B == "802.15.4 radio" ==> D2["Thread devices, area 2"]
```

*Intended deployment. Operation with no radio path at all between areas has not been tested yet.*

All border routers share one Thread operational dataset. Inside the Dongle-M, a classic ESP32 runs OpenThread and the border router, and an EFR32MG24 acts as the Thread radio (RCP). [Architecture](docs/ARCHITECTURE.md) has the details.

**What TREL needs from the network.** Border routers find each other with link-local mDNS and exchange Thread frames over IPv6 UDP. They must therefore share one Layer 2 segment that passes IPv6 and multicast. Ordinary routing between subnets or sites is not enough; separate sites would need a suitable Layer 2 extension.

**TREL is not bridging.** TREL carries *Thread* traffic between border routers. The Ethernet to Wi-Fi bridge carries *ordinary LAN* traffic for Wi-Fi clients. They are separate features and neither depends on the other.

## Status

| Label | Meaning |
| --- | --- |
| **Hardware** | Observed on real Dongle-M units, within the limits stated |
| **Host-tested** | Implemented and covered by tests on a PC, not confirmed on hardware |
| **Planned** | Not finished or not started |
| **Partial** | Explained in the row |

| Function | Status | Notes |
| --- | --- | --- |
| Thread starts and stays up without a backbone | **Hardware** | Started offline, then stayed attached through three cable cycles |
| Ethernet loss and return without restarting Thread | **Hardware** | Border routing resumes |
| Live switching between Ethernet and Wi-Fi | **Host-tested** | Relies on [private ESP-IDF interfaces](docs/backbone-lifecycle.md); needs hardware qualification |
| Backbone Router (BBR) and NAT64 around backbone loss | **Hardware** | Withdrawn on loss, restored on return, coordinated between two units. End-to-end multicast and NAT64 traffic is untested |
| Thread traffic over TREL | **Hardware** | Two units: about 30 ms round trip with TREL, 90 ms without. They were also in radio range |
| TREL between areas with no radio path | **Planned** | The main goal; not yet tested |
| TREL recovery after an Ethernet interruption | **Hardware** | Four of four trials recovered within 150 ms, after a [correction to the mDNS component](docs/trel-recovery.md). Few trials, always within radio range |
| Replacing, restoring and keeping a Thread dataset | **Hardware** | [Validated before writing](docs/dataset-provisioning.md), with a stored copy for rollback |
| Dataset recovery after power loss during a write | **Host-tested** | 974 simulated power cuts |
| Transparent Ethernet to Wi-Fi access point bridge | **Partial** | Forwarded LAN DHCP and internet traffic in an earlier ESP-IDF 5.5.4 build, with HTTP stability problems. Host-tested only on the current version |
| Home Assistant integration | **Planned** | Interfaces [compared in source only](docs/home-assistant.md) |
| Management authentication and HTTPS | **Planned** | |

Test conditions, firmware versions and negative results are in [hardware validation](docs/hardware-validation.md).

### Home Assistant

The intended setup is that Home Assistant and every border router use the same operational dataset, and Matter devices commissioned through Home Assistant join that network through whichever border router is closest.

- **Implemented:** the standard OTBR REST calls for reading and setting the active dataset, and a web page for importing a complete dataset.
- **Expected from source review:** adding the router to Home Assistant's OpenThread Border Router integration by entering its URL.
- **Not validated:** that setup, credential sharing through it, and commissioning Matter devices through ThreadHive.
- **Missing:** some newer REST interfaces, including those needed to change the channel from Home Assistant.

Details are in [Home Assistant](docs/home-assistant.md).

## Current limitations

- **Resilience is not qualified.** TREL has not been tested as the only path between units, or with a break between two switches. Radio fallback failed once in the trials, for an unknown reason.
- **Management is open.** The web interface, REST API and the OpenThread command line on TCP port 2323 have no authentication or encryption. The standard dataset API returns full credentials.
- **Stored credentials are not encrypted**, including the copy kept for dataset rollback.
- **A mismatched radio firmware can cause a boot loop.**
- **The SDK is patched**, and live backbone switching relies on undocumented parts of Espressif's prebuilt border router library.
- **"Multi-AIL" warnings** appear, suggesting that border routers do not always see each other as on the same link.

The [roadmap](docs/ROADMAP.md) lists what comes next.

## Finding your way around

| Looking for | Start here |
| --- | --- |
| Design | [Architecture](docs/ARCHITECTURE.md) |
| Keeping Thread alive through backbone loss; multicast, BBR and NAT64 | [Backbone lifecycle](docs/backbone-lifecycle.md) and [`donglem_backbone`](examples/basic_thread_border_router/components/donglem_backbone) |
| The TREL recovery fix, its evidence and a reproduction that needs no hardware | [TREL recovery](docs/trel-recovery.md) and [`tests/trel_recovery`](tests/trel_recovery) |
| Safe dataset changes | [Dataset provisioning](docs/dataset-provisioning.md) |
| Other Dongle-M code: bridge, LED, network settings, web interface | [Components](examples/basic_thread_border_router/components) |
| Changes to ESP-IDF | [Patches](patches/README.md) and [dependency compatibility](docs/dependency-compatibility.md) |
| Tests and evidence | [Testing](docs/TESTING.md) and [hardware validation](docs/hardware-validation.md) |

## Hardware and building

ThreadHive supports only the SONOFF Dongle-M: classic ESP32 with 16 MB flash, IP101 Ethernet and an EFR32MG24 radio. The radio must already run OpenThread RCP firmware at 115200 baud; version 2.4.5 is the one tested. **ThreadHive does not include or update the radio firmware.**

ThreadHive builds with ESP-IDF 6.1.1 and the OpenThread version it includes. The SDK must be patched first; follow the [build and installation guide](docs/building.md).

> [!CAUTION]
> Writing a full 16 MB image erases stored settings and Thread credentials. Back up the device first. Use a spare unit and a test network, never one you rely on.

## How it is developed

ThreadHive is an owner-led, AI-assisted engineering project by one person. Its author sets the direction and requirements, makes the technical decisions, and carries out the hardware experiments and validation. AI coding and research tools assist extensively with implementation, source analysis and testing. Behind it is a considerable personal investment in source-level investigation, architectural exploration, regression testing and time at the bench.

Early development took place in a private repository. This one keeps Espressif's history and ThreadHive's implementation commits, and presents the findings as standalone documents.

## Upstream projects and licence

ThreadHive is a derivative of Espressif's [ESP Thread Border Router SDK](https://github.com/espressif/esp-thread-br), whose history and copyright notices are kept. It modifies some of those files; the Git history shows each change. For the original SDK, its other supported boards and its documentation, see [Espressif's guide](https://docs.espressif.com/projects/esp-thread-br/).

| Project | Relationship |
| --- | --- |
| [Espressif esp-thread-br](https://github.com/espressif/esp-thread-br) | Code base this repository derives from (Apache-2.0) |
| [ESP-IDF](https://github.com/espressif/esp-idf) | SDK, obtained separately. `patches/` contains changes to it (Apache-2.0) and to its copy of [lwIP](https://savannah.nongnu.org/projects/lwip/) (BSD-3-Clause) |
| [Espressif mDNS](https://github.com/espressif/esp-protocols) | Component version 1.16.1, included with [one correction](patches/README.md#mdns-component) (Apache-2.0) |
| [OpenThread](https://github.com/openthread/openthread) | Thread implementation, obtained with ESP-IDF (BSD-3-Clause) |
| [Scoobler's Dongle-M firmware](https://github.com/Scoobler/esp-thread-br-sonoff-donglem) | Inspiration, and a parallel derivative of the same Espressif SDK (Apache-2.0). [The LED driver](examples/basic_thread_border_router/components/donglem_led/donglem_led.c) is adapted from Scoobler's code (Apache-2.0, partly marked CC0-1.0) |

The repository is licensed under the [Apache License 2.0](LICENSE). Files with their own notices keep them.

SONOFF's radio firmware is not part of this repository and is not covered by its licence. ThreadHive is an independent project, not affiliated with or endorsed by SONOFF, Espressif, the Thread Group, Home Assistant or Scoobler. Product names belong to their owners.
