# Roadmap

ThreadHive aims to prove useful ideas and pass them upstream, not to grow into a separate firmware distribution. In order of priority:

1. **Upstream the TREL recovery fix.** Offer the [mDNS correction](trel-recovery.md) to Espressif, then drop the local copy. Move to OpenThread's own DNS-SD discovery once a suitable ESP-IDF release has it.
2. **TREL without a radio path.** Test units that can reach each other only over Ethernet, and a break between two switches.
3. **Multi-AIL warnings.** Find out why border routers on one segment sometimes do not see each other's Router Advertisements.
4. **Management security.** Authentication, encryption and access rules for the web interface, REST API and command line.
5. **Radio firmware mismatch.** Stop with a clear message instead of a boot loop, and detect the baud rate.
6. **Home Assistant.** Validate [setup and commissioning](home-assistant.md).
7. **Wi-Fi.** Qualify switching between Ethernet and Wi-Fi, and the Ethernet to Wi-Fi bridge.
8. **Supported interfaces.** Replace the private library calls used for [live rebinding](backbone-lifecycle.md) with an API that Espressif supports.
