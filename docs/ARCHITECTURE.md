# ThreadHive architecture

One classic ESP32 image hosts OpenThread and talks to the EFR32MG24 RCP
over Spinel UART. The launcher in `examples/common/thread_border_router/src/border_router_launch.c`
reads the active dataset and starts Thread independently of infrastructure.
Random creation requires both OpenThread reporting absence and NVS confirming
that the namespace or active key is absent. Other read errors defer
Thread startup while infrastructure initialization continues for recovery.
Network-key and PSKd Join use the same check under the OpenThread lock before
stopping Thread. Any existing record blocks these replacements,
including a generated first-boot record or a partial record.

## Dataset persistence limits

The independent lookup assumes the ESP-IDF settings namespace, default NVS
partition and singleton key format. Review these on SDK or partition changes. Absence cannot distinguish a fresh device from lost or
erased storage. TLV syntax checks do not prove dataset completeness.
Auto-start no longer saves a readable dataset again. On ESP-IDF v6.1.1
OpenThread keeps the Network Key and PSKc in PSA storage, and a save destroys
both before importing them again, so a power loss there loses the keys. A
dataset whose key reads as zeros defers Thread startup until it is replaced.

## Dataset transactions

To use the feature, see [dataset provisioning](dataset-provisioning.md).

Import, Form and REST PUT share `esp_br_dataset_apply()`. It checks a complete
active dataset before any mutation. It then stores the prior dataset with a
pending marker, writes, compares the stored result, restarts Thread and
commits. A failure rolls back. A reset before commit is undone at the next
boot before Thread starts; if that fails, Thread startup is deferred.

OpenThread reads the dataset while its instance is created. With one of the two
keys missing it imports both again and asserts on the one that exists, on every
boot. `esp_br_dataset_prepare_recovery()` therefore runs first. If a change is
pending, it erases the unfinished active record from NVS. The instance then
finds no dataset, and `esp_br_dataset_recover()` writes the prior one back from
the marker. The marker is removed last, so an interrupted recovery is repeated.

- **Join** needs confirmed absence of an active dataset.
- **Replace**, Form over an existing dataset and **Restore** need the revision
  (truncated SHA-256) of the dataset that the user was shown.
- PUT keeps the standard rule that Thread must be disabled first. It has no
  confirmation, merges into the stored dataset and leaves Thread disabled.
- Changes are refused while a pending dataset is stored.

Success means stored and verified, not attached. A dataset that never attaches
is not rolled back automatically; Restore puts the replaced one back.
The replaced dataset, including its credentials, stays in unencrypted NVS in
the `openthread` namespace until the next change or a settings wipe.
CLI writes, commissioner updates and network-key or PSKd Join on an empty
device bypass this transaction. So does `DELETE /node`, which also erases the
backup. These writes have no marker, so a reset between their two key imports
can still leave a device that asserts on every boot. `GET /node/dataset/*` still returns full
credentials, as the standard REST API does. Management has no authentication.

## Infrastructure

Components live under `examples/basic_thread_border_router/components/`.
`donglem_network_config` persists infrastructure settings including SoftAP
configuration. STA credentials use Espressif Wi-Fi NVS.

| Wi-Fi mode | Infrastructure behavior with Ethernet enabled |
| --- | --- |
| OFF | Physical Ethernet owns DHCP or static addressing |
| STA | Ethernet preferred, STA available for failover |
| AP | Ethernet and SoftAP are L2 ports of BR0 |
| STA_AP | Existing STA and conventional AP path, outside BR0 |

In AP mode, `donglem_bridge` owns Wi-Fi startup. Ethernet hooks clear
physical L3 flags and assemble the native ESP-NETIF bridge before driver
start. BR0 uses the Ethernet MAC and owns DHCP/static addressing, IPv6,
mDNS and management connectivity. The EMAC accepts promiscuous traffic.
Bridged clients use LAN DHCP without a local AP DHCP server or NAT.

`donglem_backbone` requires physical link plus usable Ethernet IPv4
(on BR0 when bridged), then prefers STA over no backbone. On loss
it stops TREL and suspends border routing. When a backbone is available again
it binds the services to it. Local Thread remains active throughout. The SDK
patch restricts TREL discovery to the selected interface.
See [backbone lifecycle](backbone-lifecycle.md) and
[TREL recovery](trel-recovery.md), which describes a corrected mDNS fault.

## ABI and management

The [lwIP patch](../patches/README.md) keeps
four inline lwIP client pointers and two external slots for ESP-NETIF and
bridgeif. The prebuilt BR library embeds a 560-byte NAT64 netif. [Dependency compatibility](dependency-compatibility.md)
has the measurements.

The web UI/API expose configuration and status. TCP port 2323 provides
native OpenThread CLI commands. Serial uses the Espressif wrapper.
LED states are red for fault, blinking green while attaching, green when
attached without infrastructure, cyan for Ethernet and yellow for STA.
