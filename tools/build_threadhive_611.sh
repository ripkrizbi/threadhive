#!/usr/bin/env bash
# Run in a shell activated from the isolated, patched v6.1.1 checkout.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
: "${IDF_PATH:?Activate the isolated candidate SDK first}"
out=$(realpath -m "${1:?Supply a dedicated out-of-tree build directory}")
if [[ $(git -C "$IDF_PATH" rev-parse HEAD) != 051e4c4eb20346e043cdd47bc388fde75ff8af63 ]]; then
    echo "Expected ESP-IDF v6.1.1" >&2
    exit 1
fi
git -C "$IDF_PATH" apply --reverse --check "$root"/patches/esp-idf-v6.1.1-{netif,threadhive}.patch

# OpenThread uses CMake string(TIMESTAMP) independently of the app descriptor.
export SOURCE_DATE_EPOCH=1794565557
cd "$root/examples/basic_thread_border_router"
idf.py -B "$out" -DSDKCONFIG="$out/sdkconfig" -DIDF_TARGET=esp32 -DPROJECT_VER=threadhive-idf611 build
python "$root/patches/tests/check_idf61.py" "$out"
python "$root/patches/tests/test_mdns_patch.py" "$out"
cd "$out"
image=threadhive-611-standalone-16MiB.bin
python -m esptool --chip esp32 merge-bin --pad-to-size 16MB -o "$image" @flash_args
python -m esptool --chip esp32 image-info bootloader/bootloader.bin
python -m esptool --chip esp32 image-info esp_ot_br.bin
python - "$image" <<'PY'
from pathlib import Path
import sys

lines = Path("flash_args").read_text().splitlines()[1:]
pieces = sorted((int(address, 16), path) for address, path in (line.split() for line in lines if line))
if [address for address, _ in pieces] != [0x1000, 0x8000, 0xf000, 0x20000, 0x420000]:
    sys.exit("Unexpected flash layout")
expected = bytearray(b"\xff" * (16 << 20))
end = 0
for address, path in pieces:
    data = Path(path).read_bytes()
    if not data or address < end or address + len(data) > len(expected):
        sys.exit("Invalid or overlapping image")
    end = address + len(data)
    expected[address:end] = data
if expected != Path(sys.argv[1]).read_bytes():
    sys.exit("Image content or padding differs")
PY
sha256sum "$image" esp_ot_br.bin esp_ot_br.elf esp_ot_br.map sdkconfig
