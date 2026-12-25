"""Check the host's required radio capabilities against the bench RCP.

Usage: test_idf61_rcp_caps.py IDF_PATH BUILD_DIR
Runs the SDK's own CheckRadioCapabilities on the mask compiled from the SDK's
own s_radio_caps initializer. It does not execute RCP firmware.
"""
from pathlib import Path
import json
import re
import subprocess as sp
import sys
import tempfile

sdk, build = Path(sys.argv[1]), Path(sys.argv[2])
ot = sdk / 'components/openthread'
glue = (ot / 'src/port/esp_openthread_radio_spinel.cpp').read_text()
spinel = (ot / 'openthread/src/lib/spinel/radio_spinel.cpp').read_text()
mask = re.search(r'static otRadioCaps s_radio_caps = .*?;', glue, re.S)[0]
start = spinel.index('otError RadioSpinel::CheckRadioCapabilities')
check = spinel[start:spinel.index('\n}', start) + 2].replace('RadioSpinel::', '')
enabled = bool(json.loads((build / 'config/sdkconfig.json').read_text()).get('OPENTHREAD_RX_ON_WHEN_IDLE'))

# Silicon Labs GSDK v4.4.5 (OpenThread 2.4.5) platform-abstraction/efr32/radio.c
# sRadioCapabilities, plus the retransmission support its RCP config enables in
# SubMac. Consistent with the bench log, which reported only rx-on-when-idle missing.
code = r"""
#include <cstdio>
#include <cstdlib>
#include <openthread/platform/radio.h>
#define SuccessOrExit(x) do { if ((x) != OT_ERROR_NONE) goto exit; } while (0)
#define LogCrit(...) do { printf(__VA_ARGS__); putchar('\n'); } while (0)
#define SPINEL_PROP_RADIO_CAPS 0
#define SPINEL_DATATYPE_UINT_PACKED_S ""
static otRadioCaps sRadioCaps;
static otError Get(int, const char *, unsigned int *caps)
{
    *caps = OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF | OT_RADIO_CAPS_ENERGY_SCAN |
            OT_RADIO_CAPS_SLEEP_TO_TX | OT_RADIO_CAPS_TRANSMIT_SEC | OT_RADIO_CAPS_TRANSMIT_TIMING |
            OT_RADIO_CAPS_RECEIVE_TIMING | OT_RADIO_CAPS_TRANSMIT_RETRIES;
    return OT_ERROR_NONE;
}
static void HandleCompatibilityError() { exit(3); }
""" + mask + '\n' + check + '\nint main() { return CheckRadioCapabilities(s_radio_caps); }\n'


def run(option):
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / 'caps'
        sp.run(['c++', '-std=c++17', '-Wall', '-Werror', '-I', ot / 'openthread/include',
                f'-DCONFIG_OPENTHREAD_RX_ON_WHEN_IDLE={int(option)}', '-x', 'c++', '-', '-o', exe],
               input=code, text=True, check=True)
        result = sp.run([exe], text=True, stdout=sp.PIPE)
        return result.returncode, [line.strip() for line in result.stdout.splitlines()[1:]]


assert run(True) == (3, ['rx-on-when-idle']), 'Bench failure not reproduced'
print('PASS negative control: enabled option reproduces the bench failure')
assert run(enabled) == (0, []), 'Build requires a capability the RCP does not provide'
print('PASS build requires only capabilities provided by the RCP')
