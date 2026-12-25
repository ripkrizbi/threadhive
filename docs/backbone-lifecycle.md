# Backbone lifecycle

How ThreadHive keeps Thread running while its Ethernet or Wi-Fi backbone disappears, returns or changes. The code is in [`donglem_backbone`](../examples/basic_thread_border_router/components/donglem_backbone).

> [!IMPORTANT]
> Rebinding a running border router to another interface is **not a supported ESP-IDF operation**. The [public API](https://github.com/espressif/esp-idf/blob/051e4c4eb20346e043cdd47bc388fde75ff8af63/components/openthread/include/esp_openthread_border_router.h) expects Thread and IPv6 to be stopped before border routing is torn down. ThreadHive uses private entry points of Espressif's prebuilt library, matched to one exact version. A supported API would be a much better foundation.

## Behaviour

| Event | Action |
| --- | --- |
| Boot without a backbone | Thread starts and can form or join its network |
| Backbone usable (physical link and IPv4) | Bind border routing, multicast forwarding, NAT64 and TREL to it. Ethernet is preferred over Wi-Fi |
| Backbone lost | Stop TREL, new upstream DNS queries and border routing. Withdraw the Backbone Router service. Clear NAT64 sessions and routes. **Thread keeps running** |
| Same backbone returns | Bind again; replay multicast listeners |
| Change between Ethernet and Wi-Fi | Move the bindings; keep the Backbone Router service and its listeners |
| Binding fails | Suspend everything on the backbone side and report a fault. Thread keeps running. No automatic retry or reboot |
| Ethernet fails to start | Contain the fault for that boot; Wi-Fi station mode can still start |

## What changing the interface index misses

OpenThread allows the infrastructure interface index to change. The prebuilt library (ESP-IDF 6.1.1, SHA-256 `5e0b1df2decc454a214cf1e4d2ab72918d9138f0c2e0e72d5cf0cdcda0429595`) holds more state than that:

| State | Handling |
| --- | --- |
| NAT64 sessions, which must be cleared from the lwIP context | Cleared through a synchronous lwIP call, after the NAT64 interface is taken down |
| NAT64 raw sockets bound to the old interface | Taking the interface down makes the library rebind them |
| Route table entries | Cleared on suspension and again before binding |
| Multicast raw sockets | See below |
| The library's state callback, which can re-enable forwarding or NAT64 | Captured with a linker wrapper, removed on suspension and registered again after binding |

### Multicast sockets

The library frees its two multicast sockets on teardown but keeps the pointers. It decides whether to use them by checking a backbone interface that it never clears. Multicast Listener Discovery input could then use freed memory after suspension, or a null pointer before the first bind.

ThreadHive hides the backbone interface from the library whenever the sockets do not exist. It changes that state inside the same lwIP callback that creates or frees them, so there is no gap between the two.

One consequence: no leave reports are sent during teardown if the old backbone is still up. Routers there drop the membership when it times out.

### Backbone Router

The library enables the Backbone Router only from a Thread-interface event, which fires before the first bind and is not repeated. ThreadHive replays the event on binding.

It disables the service when no backbone is left. Otherwise the device could remain Primary and accept multicast registrations that it cannot serve. The sequence number is advanced before enabling it again, so that devices re-register.

### Locking

The backbone task holds OpenThread's outer lock for the whole transition. It releases only the inner task-switching lock while it waits for lwIP, so that queued traffic can finish. Queued lwIP work is drained before sockets are freed.

## Verification

| Check | What it covers |
| --- | --- |
| `test_idf61_binding.py` | The real adapter against a model of the library: 100 transitions, partial failures, multicast input at each handoff |
| `test_idf61_ethernet.py` | Startup failure containment, event handling and interface selection |
| `test_idf61_multicast_archive.py` | Runs the linked Xtensa instructions of the library in a small interpreter. The previous build fails, which confirms that the defects were real in the machine code |
| `check_idf61.py` | Structure layouts, library identity and wrapped calls in the linked firmware |

The first two also reject deliberately broken versions of the code. None of these tests covers real scheduling, radio behaviour or timing.

**On hardware**, Ethernet loss and return worked repeatedly, with Thread staying attached. See [hardware validation](hardware-validation.md). Switching between Ethernet and Wi-Fi, multicast payloads and pending DNS queries during a loss have not been tested on hardware with this version.
