# Building and installing

ThreadHive builds with ESP-IDF 6.1.1 for the classic ESP32. It needs a patched copy of the SDK, so use a separate one.

## Build

Keep the SDK in a directory named `idf611` next to this repository, because the dependency lock file refers to it. Run from the repository root, in a new shell:

```bash
set -e
git submodule update --init
base=$(dirname "$PWD")
export IDF_TOOLS_PATH="$base/tools611"
export IDF_COMPONENT_CACHE_PATH="$base/cache611"
git clone --depth 1 --branch v6.1.1 https://github.com/espressif/esp-idf.git "$base/idf611"
export IDF_PATH="$base/idf611"
test "$(git -C "$IDF_PATH" rev-parse HEAD)" = 051e4c4eb20346e043cdd47bc388fde75ff8af63
git -C "$IDF_PATH" submodule update --init --depth 1 -j4
git -C "$IDF_PATH" apply --check "$PWD"/patches/esp-idf-v6.1.1-*.patch
git -C "$IDF_PATH" apply "$PWD"/patches/esp-idf-v6.1.1-*.patch
"$IDF_PATH/install.sh" esp32
. "$IDF_PATH/export.sh"
tools/build_threadhive_611.sh "$base/build"
```

The script fixes the version and timestamp, checks the chip configuration, the structure layouts and that the corrected mDNS component was used, and writes a 16 MB image. Wi-Fi credentials are set at runtime, not in the build. Run the [tests](TESTING.md) afterwards.

## Before installing

- Use a **spare unit** and a test network.
- The radio must already run OpenThread RCP firmware at 115200 baud. Version 2.4.5 is the one tested. ThreadHive neither contains nor updates it. An incompatible version can cause a boot loop.
- Back up the whole flash first. The backup contains credentials; keep it private:

  ```sh
  esptool --chip esp32 --port <port> --baud 460800 read-flash 0 0x1000000 backup-PRIVATE.bin
  ```

## First installation

**This erases all stored settings and Thread credentials.** Run it in the build directory:

```sh
esptool --chip esp32 --port <port> --baud 460800 write-flash 0x0 threadhive-611-standalone-16MiB.bin
```

## Upgrade and keep settings

Write only the application and web files, and never use an erase option:

```sh
esptool --chip esp32 --port <port> --baud 460800 write-flash 0x20000 esp_ot_br.bin 0x420000 web_storage.bin
```

This applies only between ESP-IDF 6.1.1 builds with the same partition table and bootloader. First check in the serial log that the unit runs from `0x20000`. If it shows `0x220000`, the unit has had an over-the-air update and would ignore the new application.
