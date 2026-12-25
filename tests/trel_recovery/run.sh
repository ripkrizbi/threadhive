#!/usr/bin/env bash
# TREL peer recovery on a simulated clock. See docs/trel-recovery.md.
# Usage: run.sh <espressif__mdns directory> <IDF_PATH> [outage seconds ...]
set -euo pipefail

if [[ $# -lt 2 ]]; then
    sed -n '2,3p' "$0"
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
mdns=$(realpath "$1")
idf=$(realpath "$2")/components
shift 2
outages=("$@")
[[ ${#outages[@]} -gt 0 ]] || outages=(5 15 60 120 200 290 330)
tests=$mdns/tests/host_unit_test
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT

include=(-I"$here/shim" -I"$tests/stubs" -I"$tests" -I"$mdns" -I"$mdns/include" -I"$mdns/private_include"
         -I"$mdns/tests/host_test/components/esp_netif_linux/include")
for dir in esp_event/include esp_netif/include esp_common/include esp_system/include log/include \
           esp_hw_support/include esp_hw_support/etm/include esp_timer/include soc/linux/include \
           esp_rom/include heap/include esp_rom/linux/include/linux; do
    include+=(-I"$idf/$dir")
done

# Two copies, so that each border router has its own mDNS state.
gcc -w -g -O1 -shared -fPIC -Wl,-Bsymbolic -D_GNU_SOURCE \
    -DCONFIG_MDNS_PREDEF_NETIF_STA=1 -DCONFIG_SOC_WIFI_SUPPORTED=1 \
    "${include[@]}" -include stdbool.h -include "$here/shim/esp_random.h" -o "$work/a.so" \
    "$here"/{node,net,engine,events}.c "$tests/stubs/mdns_mem_caps.c" "$tests/stubs/esp_idf.c" \
    "$mdns"/mdns_{receive,utils,browser,querier,responder,send,pcb,netif,cache}.c
cp "$work/a.so" "$work/b.so"
gcc -Wall -o "$work/simulate" "$here/simulate.c" -ldl

declare -A title=(
    [cable]="Cable pulled, TREL restarted (current behaviour)"
    [toggle]="Cable in, TREL restarted"
    [dnssd]="Cable pulled, TREL restarted, OpenThread-managed DNS-SD (model)"
)
for scenario in cable toggle dnssd; do
    echo "${title[$scenario]}"
    for outage in "${outages[@]}"; do
        stuck=0
        longest=0
        for offset in 0 12 24 36 48 60 72 84; do
            waited=$("$work/simulate" "$work/a.so" "$work/b.so" "$scenario" "$outage" "$offset")
            [[ $waited -le 60 ]] || stuck=$((stuck + 1))
            [[ $waited -le $longest ]] || longest=$waited
        done
        printf '  %5s s: no peer after 60 s in %d of 8 runs, longest wait %d s\n' "$outage" "$stuck" "$longest"
    done
done
