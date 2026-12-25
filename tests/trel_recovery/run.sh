#!/usr/bin/env bash
# TREL peer recovery on a simulated clock. See docs/trel-recovery.md.
# Usage: run.sh [--expect-fault] <espressif__mdns directory> <IDF_PATH> [outage seconds ...]
# --expect-fault is the negative control for an unpatched component.
set -euo pipefail

expect_fault=0
if [[ ${1:-} == --expect-fault ]]; then
    expect_fault=1
    shift
fi
if [[ $# -lt 2 ]]; then
    sed -n '2,4p' "$0"
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
mdns=$(realpath "$1")
idf=$(realpath "$2")/components
shift 2
outages=("$@")
[[ ${#outages[@]} -gt 0 ]] || outages=(5 15 20.6 30 45 60 90 120 154 208.6 232 290 330 352.6)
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
    [cable]="Cable pulled, TREL restarted"
    [toggle]="Cable in, TREL restarted"
    [dnssd]="Cable pulled, TREL restarted, OpenThread-managed DNS-SD (model)"
)
simulate() {
    local result
    result=$("$work/simulate" "$work/a.so" "$work/b.so" "$1" "$2" "$3")
    # One write per line, because several of these run at once.
    printf '%s\n' "$1 $2 $3 $result"
}
export -f simulate
export work
for scenario in cable toggle dnssd; do
    for outage in "${outages[@]}"; do
        printf '%s\n' "$scenario $outage "{0,12,24,36,48,60,72,84}
    done
done | xargs -P 4 -L 1 bash -euc 'simulate "$@"' _ > "$work/results"
# Every run must have reported exactly one complete line.
awk -v want=$((3 * 8 * ${#outages[@]})) 'NF != 6 || seen[$1, $2, $3]++ { bad = 1 }
    END { exit bad || NR != want }' "$work/results" || { echo "FAIL incomplete results"; exit 1; }

failed=0
for scenario in cable toggle dnssd; do
    echo "${title[$scenario]}"
    for outage in "${outages[@]}"; do
        read -r stuck longest lapsed sent < <(awk -v s="$scenario" -v o="$outage" '$1 == s && $2 == o {
            if ($4 > 60) stuck++; if ($4 > longest) longest = $4; if ($5 != 1) lapsed++; if ($6 > sent) sent = $6
        } END { print stuck + 0, longest + 0, lapsed + 0, sent + 0 }' "$work/results")
        printf '  %5s s: stuck %d of 8, longest wait %4d s, records lapsed %d, packets sent %d\n' \
            "$outage" "$stuck" "$longest" "$lapsed" "$sent"
        [[ $((stuck + lapsed)) -eq 0 ]] || failed=$((failed + 1))
    done
done
if [[ $expect_fault -eq 1 ]]; then
    # The unpatched component must fail in both browse scenarios, and only there.
    awk '$1 != "dnssd" && $2 >= 120 && $2 <= 290 && $4 <= 60 { bad = 1 } $1 == "dnssd" && $4 > 60 { bad = 1 }
         END { exit bad }' "$work/results" || { echo "FAIL fault not reproduced as expected"; exit 1; }
    [[ $failed -gt 0 ]] || { echo "FAIL no fault reproduced"; exit 1; }
    echo "PASS negative control: fault reproduced"
else
    [[ $failed -eq 0 ]] || { echo "FAIL"; exit 1; }
    echo "PASS"
fi
