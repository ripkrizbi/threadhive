# ESP-IDF patches

The SONOFF Dongle-M firmware currently requires a small set of changes to
upstream ESP-IDF.

## Upstream base

- ESP-IDF: v5.5.4
- Commit: `735507283d5b2f9fb363a1901172dbd9e847945d`

The patch was developed and tested against exactly this revision.

## Patch

`esp-idf-v5.5.4-sonoff-donglem.patch`

The patch contains four groups of changes:

1. **OpenThread TCP CLI output**
   - Adds an output tee to the ESP-IDF OpenThread CLI so the native
     OpenThread CLI can also be exposed over the Dongle-M TCP CLI.

2. **Non-blocking Ethernet startup**
   - Exposes the Ethernet startup helper independently of the blocking
     example connection helper.
   - Allows Ethernet and Wi-Fi to remain active simultaneously for
     runtime backbone failover.
   - Guards IPv4 and IPv6 connection semaphores when the blocking helper
     is not being used.

3. **TREL interface cleanup**
   - Clears the ESP-IDF TREL cached infrastructure netif when TREL is
     disabled.
   - This is required when the Border Router backbone changes at runtime;
     otherwise TREL continues attempting to use the previous interface.

4. **TREL backbone selection**
   - Restricts TREL peer discovery to the infrastructure netif currently
     selected as the OpenThread Border Router backbone.
   - Prevents TREL from binding nondeterministically to another active
     interface when both Ethernet and Wi-Fi are available.

## Applying

Start from a clean checkout of the ESP-IDF revision above, then run:

```sh
git -C ~/dev/esp-idf apply \
    ~/dev/thread/esp-thread-br/patches/esp-idf-v5.5.4-sonoff-donglem.patch
