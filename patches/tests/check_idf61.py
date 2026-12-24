"""Verify the 6.1.1 BR archive against the actual ESP32 translation unit."""
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess as sp
import sys

build = Path(sys.argv[1]).resolve()
entry = next(e for e in json.loads((build / 'compile_commands.json').read_text())
             if e['file'].endswith('/lwip/lwip/src/core/netif.c'))
sdk = Path(entry['file']).parents[5]
archive = sdk / 'components/openthread/lib/esp32/libopenthread_br.a'


def output(*args):
    return sp.check_output(args, text=True).strip()


def require(condition, reason):
    if not condition:
        raise SystemExit(reason)


for path, pin in {
    '.': '051e4c4eb20346e043cdd47bc388fde75ff8af63',
    'components/openthread/lib': '4dd715391cfb2cf4d06825a17294514024e4dc12',
    'components/openthread/openthread': '43cc05a9bcf780bd758bad53d897e2d88cf8cb75',
    'components/lwip/lwip': 'c6f2f878e7b0f86033214b85547d579be43351e3',
}.items():
    require(output('git', '-C', sdk / path, 'rev-parse', 'HEAD') == pin, 'Wrong revision: ' + path)

require(hashlib.sha256(archive.read_bytes()).hexdigest() ==
        '5e0b1df2decc454a214cf1e4d2ab72918d9138f0c2e0e72d5cf0cdcda0429595', 'BR library changed')
config = json.loads((build / 'config/sdkconfig.json').read_text())
for option, expected in {
    'IDF_TARGET': 'esp32', 'ESPTOOLPY_FLASHSIZE': '16MB',
    'ESPTOOLPY_FLASHMODE': 'dio', 'ESPTOOLPY_FLASHFREQ': '40m',
    'APP_REPRODUCIBLE_BUILD': True, 'OPENTHREAD_BORDER_ROUTER': True,
    'OPENTHREAD_RADIO_TREL': True, 'OPENTHREAD_RADIO_SPINEL_UART': True,
    'PIN_TO_RCP_TX': 13, 'PIN_TO_RCP_RX': 17,
    'ETHERNET_PHY_IP101': True, 'ETHERNET_PHY_ADDR': 1,
    'ETHERNET_PHY_RST_GPIO': 5, 'ETHERNET_RMII_CLK_INPUT': True,
    'ETHERNET_RMII_CLK_GPIO': 0, 'ETHERNET_MDC_GPIO': 23, 'ETHERNET_MDIO_GPIO': 18,
    'EXAMPLE_CONNECT_ETHERNET': True, 'EXAMPLE_CONNECT_WIFI': True,
    'ESP_NETIF_BRIDGE_EN': True, 'LWIP_NUM_NETIF_CLIENT_DATA': 1,
    'LWIP_IPV6_NUM_ADDRESSES': 12, 'MDNS_MAX_INTERFACES': 4,
    'COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE': True,
}.items():
    require(config.get(option) == expected, 'Unexpected config: ' + option)
for option in ('AUTO_UPDATE_RCP', 'OPENTHREAD_RCP_COMMAND', 'EXAMPLE_WIFI_SSID', 'EXAMPLE_WIFI_PASSWORD'):
    require(not config.get(option), 'Expected unset or empty: ' + option)

cmd = shlex.split(entry['command'])
cc = next(x for x in cmd if x.endswith('gcc'))
prefix = cc[:-3]
version = output(cc, '--version').splitlines()[0]
print(version)
require('esp-15.2.0_20251204' in version, 'Unexpected compiler')
asm = output(prefix+'objdump', '-d', archive)
checks = {}
for block in asm.split('\n\n'):
    match = re.search(r'<esp_openthread_check_netif_(\w+)>:', block)
    if not match:
        continue
    name = match[1]
    # The pinned Xtensa code compares a2 against an immediate or a loaded constant.
    cmp = re.search(r'\bbeqi\s+a2, (\w+),', block)
    if not cmp:
        reg = re.search(r'\bbeq\s+a2, (a\d+),', block)
        require(reg, name + ': unknown comparison')
        cmp = re.search(r'\bmovi(?:\.n)?\s+' + reg[1] + r', (\w+)', block)
    require(cmp, name + ': unknown constant')
    checks[name] = int(cmp[1], 0)
require(len(checks) == 20 and checks.get('size') == 560, 'Incomplete ABI reference')
symbols = output(prefix+'nm', '-S', archive)
require(re.search(r'\b00000230 b _ZL13s_nat64_netif$', symbols, re.M), 'NAT64 size drift')
probe = '#include "lwip/opt.h"\n'
layout = '#include <stddef.h>\n#include "lwip/netif.h"\n'
for name, value in checks.items():
    field = 'sizeof(struct netif)' if name == 'size' else 'offsetof(struct netif, '+name[:-7]+')'
    layout += f'_Static_assert({field} == {value}, "archive {name}");\n'
layout += """
_Static_assert(_Alignof(struct netif) == 4, "alignment");
_Static_assert(offsetof(struct netif, client_data) == 496, "client_data");
_Static_assert(sizeof(((struct netif*)0)->client_data) == 4*sizeof(void*), "inline");
_Static_assert(LWIP_NUM_NETIF_CLIENT_DATA == 2, "external");
"""
flags = cmd[cmd.index(cc)+1:cmd.index('-o')]
for variant, change, reason in [
    ('production', '', ''),
    ('unpatched bridge', '#undef LWIP_ESP_BR_NETIF_ABI_COMPAT\n#define LWIP_ESP_BR_NETIF_ABI_COMPAT 0\n', 'archive size'),
    ('extra slot', '#undef LWIP_NUM_NETIF_CLIENT_DATA\n#define LWIP_NUM_NETIF_CLIENT_DATA 3\n', 'external'),
]:
    result = sp.run([cc, *flags, '-x', 'c', '-fsyntax-only', '-'], cwd=build,
                    text=True, input=probe+change+layout, stderr=sp.PIPE)
    require(bool(result.returncode) == bool(reason) and reason in result.stderr, result.stderr or variant)
    print('PASS', variant, 'rejected' if reason else '19 offsets + size, alignment and slots')
