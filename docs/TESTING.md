# Testing

## Host tests

These run on a PC and need no hardware. [Build](building.md) first: the build downloads two components that some tests use. A C compiler with address and undefined-behaviour sanitizers is required. Run from the repository root with the SDK environment active; `BUILD` is the build directory.

```sh
COMPONENTS=examples/basic_thread_border_router/managed_components

# Datasets
python tests/test_dataset_import.py "$IDF_PATH" $COMPONENTS/espressif__cjson/cJSON
python patches/tests/test_idf61_dataset.py . "$IDF_PATH"

# Backbone lifecycle and SDK patches
python patches/tests/test_openthread_netif_lifecycle.py "$IDF_PATH"
python patches/tests/test_idf61_lifecycle.py "$IDF_PATH"
python patches/tests/test_idf61_binding.py "$IDF_PATH"
python patches/tests/test_idf61_ethernet.py

# Checks of the built firmware
python patches/tests/check_idf61.py "$BUILD"
python patches/tests/test_idf61_rcp_caps.py "$IDF_PATH" "$BUILD"
python patches/tests/test_idf61_multicast_archive.py xtensa-esp32-elf- "$BUILD/esp_ot_br.elf"

# TREL recovery, and proof that the build used the corrected mDNS component
python patches/tests/test_mdns_patch.py "$BUILD"
tests/trel_recovery/run.sh examples/basic_thread_border_router/components/espressif__mdns "$IDF_PATH"
```

[TREL recovery](trel-recovery.md#evidence-from-simulation) has the negative control for the last test. To see the dataset test catch a real defect, run it against a checkout of an older commit:

```sh
git worktree add ../threadhive-old ea2c6359
python tests/test_dataset_import.py "$IDF_PATH" $COMPONENTS/espressif__cjson/cJSON \
    --source ../threadhive-old --expect-boot-loop
```

Host tests cannot show flash durability, radio behaviour, timing or real network traffic.

## Hardware checks

Use an isolated network and a synthetic dataset. Back up the unit first. Record the firmware hash, conditions and result, and keep credentials out of logs.

- **Datasets:** import, replace, restore, reject malformed input, and keep the network across a power cycle.
- **Backbone:** unplug Ethernet and reconnect. Thread keeps its role; border routing, NAT64 and the Backbone Router return.
- **Switching:** Ethernet to Wi-Fi and back.
- **TREL:** traffic in both directions, confirmed on the other unit, then recovery after pulling the cable for about 20, 200 and 350 s. Pull it 5 to 15 minutes after the peers last found each other: later, even the uncorrected firmware can recover. Seeing a peer in the table does not prove that traffic flows.
- **Multi-AIL:** watch for more than 600 s after attachment or a link change.
- **Bridge:** Wi-Fi clients get LAN addresses, traffic passes both ways, and there is no second DHCP server.

What has been done so far is in [hardware validation](hardware-validation.md).
