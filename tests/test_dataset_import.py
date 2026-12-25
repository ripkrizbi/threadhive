"""Exercise dataset transactions with OpenThread's real dataset code. No device access.

Usage: test_dataset_import.py IDF_PATH CJSON_DIR [--source TREE] [--expect-boot-loop]
The production module, REST handlers, startup helper and OpenThread's parser
and validator are compiled. NVS, the settings store, SHA-256 and Thread state
are simulated. Every write is failed and interrupted in turn. All datasets are
synthetic.

The key store follows the pinned DatasetManager and PSA code: reading a dataset
with a missing key imports both keys again, importing over an existing key fails,
and OpenThread asserts on that. Creating the instance performs such a read before
any recovery code of the application runs.

--source tests another checkout. --expect-boot-loop is the negative control: it
requires that an interrupted replacement can leave that checkout unable to boot.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import subprocess
import sys
import tempfile

expect_loop = '--expect-boot-loop' in sys.argv
root = Path(__file__).resolve().parents[1]
if '--source' in sys.argv:
    root = Path(sys.argv[sys.argv.index('--source') + 1]).resolve()
server = root / 'components/esp_ot_br_server'
ot = Path(sys.argv[1]).resolve() / 'components/openthread/openthread'
json = Path(sys.argv[2]).resolve()
api = (server / 'src/esp_br_web_api.c').read_text()
base = (server / 'src/esp_br_web_base.c').read_text()
header = (server / 'private_include/esp_br_web_base.h').read_text()
launch = (root / 'examples/common/thread_border_router/src/border_router_launch.c').read_text()

# The boot model runs the preparation only if the launcher does, before the instance exists.
prepare = launch.find('    esp_br_dataset_prepare_recovery();')
prepared = 0 <= prepare < launch.index('ESP_ERROR_CHECK(esp_openthread_start(config))')


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2] + '\n'


def tlv(kind, value):
    data = bytes.fromhex(value)
    return bytes([kind, len(data)]) + data


def dataset(seed, **change):
    fields = {
        'timestamp': tlv(14, '0000000000010000'), 'channel': tlv(0, '00000f'),
        'mask': tlv(53, '0004001fffe0'), 'extpan': tlv(2, f'{seed:02x}' * 8),
        'prefix': tlv(7, 'fd' + f'{seed:02x}' * 7), 'key': tlv(5, f'{seed + 1:02x}' * 16),
        'name': tlv(3, f'SYNTH-{seed:02x}'.encode().hex()), 'pan': tlv(1, f'12{seed:02x}'),
        'pskc': tlv(4, f'{seed + 2:02x}' * 16), 'policy': tlv(12, '02a0f7f8'),
    }
    fields.update(change)
    return b''.join(fields.values()).hex()


A, B = dataset(0x31), dataset(0x41)
field = {'timestamp': 'Active Timestamp', 'channel': 'Channel', 'mask': 'Channel Mask', 'extpan': 'Extended PAN ID',
         'prefix': 'Mesh-Local Prefix', 'key': 'Network Key', 'name': 'Network Name', 'pan': 'PAN ID',
         'pskc': 'PSKc', 'policy': 'Security Policy'}
bad = [('', 'empty'), ('0', 'odd'), (B[:-1], 'odd'), (B[:-2], 'truncated'), ('zz' + B[2:], 'non-hexadecimal'),
       (' ' + B[1:], 'non-hexadecimal'), (B + '00' * 200, 'longer'), (B + '05', 'truncated'),
       (B + tlv(1, '1234').hex(), 'Duplicate field: PAN ID'), (B + tlv(200, '01').hex() * 2, 'Duplicate field: TLV type 200'),
       (B + tlv(51, '0000000000010000').hex(), 'pending'), (B + tlv(52, '00007530').hex(), 'pending'),
       (dataset(0x41, pan=tlv(1, 'ffff')), 'Invalid field: PAN ID'),
       (dataset(0x41, key=tlv(5, '41' * 15)), 'Invalid field: Network Key'),
       (dataset(0x41, key=tlv(5, '00' * 16)), 'Invalid field: Network Key'),
       (dataset(0x41, pskc=tlv(4, '41' * 15)), 'Invalid field: PSKc'),
       (dataset(0x41, prefix=tlv(7, '20' * 8)), 'Invalid field: Mesh-Local Prefix'),
       (dataset(0x41, channel=tlv(0, '00001b')), 'Channel'),
       (dataset(0x41, mask=tlv(53, '000400000800')), 'not included')]
bad += [(dataset(0x41, **{key: b''}), 'Missing field: ' + name) for key, name in field.items()]

code = r"""
#include <assert.h>
#include <sanitizer/lsan_interface.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "nvs.h"
#include "openthread/dataset_ftd.h"
#include "openthread/instance.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/thread.h"
#include "openthread/platform/settings.h"

/* One simulated flash with atomic blobs, as NVS provides. */
typedef struct { size_t size; uint8_t data[300]; } blob;
static blob active, pending, txn;
static blob keys[2]; /* PSA storage: Network Key and PSKc of the active dataset */
static bool thread_on, ip6_on, unreadable;
static int locks, writes, fail_at, cut_at, sticky, corrupt_active, generated, saves, free_entries;
static int imports, asserts, fail_erase;
static jmp_buf power;
static bool power_armed; /* A simulated reset needs a live setjmp. */
static void power_off(void) { assert(power_armed); power_armed = false; longjmp(power, 1); }
#define SURVIVES() (power_armed = true, !setjmp(power))

void otPlatAssertFail(const char *file, int line) { printf("OpenThread assert %s:%d\n", file, line); abort(); }
uint32_t otPlatAlarmMilliGetNow(void) { return 0; }

/* Count every mutation. Fail or lose power before the chosen one. */
static int step(void) {
    writes++;
    if (writes == cut_at) power_off();
    return writes == fail_at || (sticky && fail_at && writes > fail_at);
}
static int nvs_open(const char *ns, int mode, nvs_handle_t *h) {
    (void)mode;
    assert(!strcmp(ns, "openthread"));
    *h = 1;
    return ESP_OK;
}
#define nvs_close(h) assert(h == 1)
static int nvs_find_key(nvs_handle_t h, const char *key, void *type) {
    (void)type;
    assert(h == 1 && !strcmp(key, "OT0100"));
    return unreadable || active.size ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
static int nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size) {
    assert(h == 1 && !strcmp(key, "br_txn"));
    if (!txn.size) return ESP_ERR_NVS_NOT_FOUND;
    if (*size < txn.size) return ESP_FAIL;
    memcpy(out, txn.data, *size = txn.size);
    return ESP_OK;
}
static int nvs_set_blob(nvs_handle_t h, const char *key, const void *in, size_t size) {
    assert(h == 1 && !strcmp(key, "br_txn") && strlen(key) < 16 && size <= sizeof(txn.data));
    if (step()) return ESP_FAIL;
    memcpy(txn.data, in, txn.size = size);
    return ESP_OK;
}
static int nvs_erase_key(nvs_handle_t h, const char *key) {
    blob *b = !strcmp(key, "OT0100") ? &active : &txn;
    assert(h == 1 && (b == &active || !strcmp(key, "br_txn")));
    if (!b->size) return ESP_ERR_NVS_NOT_FOUND;
    if (step() || (b == &active && fail_erase)) return ESP_FAIL;
    b->size = 0;
    return ESP_OK;
}
#define nvs_commit(h) ESP_OK
static int nvs_get_stats(const char *part, nvs_stats_t *s) { (void)part; s->available_entries = free_entries; return ESP_OK; }

static uint8_t *key_value(uint8_t *data, size_t size, int i) {
    for (size_t at = 0; at + 2 <= size; at += 2 + data[at + 1])
        if (data[at] == (i ? 4 : 5)) return &data[at + 2];
    return NULL;
}
static void must(int failed) { if (failed) { asserts++; power_off(); } } /* SuccessOrAssert resets the device. */
/* DatasetManager::MoveKeysToSecureStorage. PSA never replaces an existing persistent key. */
static void move_keys(blob *b) {
    for (int i = 0; i < 2; i++) {
        uint8_t *value = key_value(b->data, b->size, i);
        if (!value) continue;
        must(keys[i].size != 0);
        must(step());
        imports++;
        memcpy(keys[i].data, value, keys[i].size = 16);
        memset(value, 0, 16);
    }
}
/* DatasetManager::Read. If any key is missing, EmplaceSecurelyStoredKeys imports both again. */
static otError get(const blob *b, otOperationalDatasetTlvs *t) {
    bool missing = false;
    memset(t, 0, sizeof(*t));
    if (!b->size || (b == &active && unreadable)) return OT_ERROR_NOT_FOUND;
    memcpy(t->mTlvs, b->data, t->mLength = b->size);
    for (int i = 0; b == &active && i < 2; i++) {
        uint8_t *value = key_value(t->mTlvs, t->mLength, i);
        if (value && keys[i].size) memcpy(value, keys[i].data, 16);
        else if (value) missing = true;
    }
    if (missing) {
        blob rest = {.size = t->mLength};
        memcpy(rest.data, t->mTlvs, rest.size);
        move_keys(&rest);
        must(step());
        active = rest;
    }
    return OT_ERROR_NONE;
}
/* Real validation, then the order of DatasetManager::LocalSave with key references. */
static otError set_active(const otOperationalDatasetTlvs *t) {
    otOperationalDataset parsed;
    assert(locks == 1 && !thread_on);
    if (otDatasetParseTlvs(t, &parsed) != OT_ERROR_NONE) return OT_ERROR_INVALID_ARGS;
    saves++;
    for (int i = 0; i < 2; i++) { /* A failed destroy is ignored here, but the import then asserts. */
        if (keys[i].size && !step()) keys[i].size = 0;
    }
    blob rest = {.size = t->mLength};
    memcpy(rest.data, t->mTlvs, rest.size);
    move_keys(&rest);
    if (!rest.size) { /* Settings::Delete ignores errors. */
        if (!step()) active.size = 0;
        return OT_ERROR_NONE;
    }
    must(step());
    active = rest;
    if (corrupt_active) active.data[active.size - 1] ^= 1;
    return OT_ERROR_NONE;
}
static otError set_thread(bool on) {
    if (on != thread_on && step()) return OT_ERROR_FAILED;
    if (on && !ip6_on) return OT_ERROR_INVALID_STATE;
    thread_on = on;
    return OT_ERROR_NONE;
}
static otError set_ip6(bool on) {
    if (on != ip6_on && step()) return OT_ERROR_FAILED;
    ip6_on = on;
    return OT_ERROR_NONE;
}
static otError create_network(otOperationalDataset *d) {
    otOperationalDatasetTlvs t;
    char message[96];
    assert(esp_br_dataset_decode(TEMPLATE, &t, message) == OT_ERROR_NONE);
    generated++;
    return otDatasetParseTlvs(&t, d);
}
#define otDatasetGetActiveTlvs(i, t) get(&active, t)
#define otDatasetGetPendingTlvs(i, t) get(&pending, t)
#define otDatasetSetActiveTlvs(i, t) set_active(t)
#define otDatasetSetPendingTlvs(i, t) OT_ERROR_FAILED
#define otDatasetCreateNewNetwork(i, d) create_network(d)
#define otThreadSetEnabled(i, on) ((void)(i), set_thread(on))
#define otThreadGetDeviceRole(i) (thread_on ? OT_DEVICE_ROLE_DETACHED : OT_DEVICE_ROLE_DISABLED)
#define otIp6SetEnabled(i, on) set_ip6(on)
#define otIp6IsEnabled(i) ip6_on
#define otLinkGetSupportedChannelMask(i) 0x07fff800u
static char logged[1024]; /* The latest log line; checked for credentials too. */
static void no_secrets(void);
#define LOG(...) do { snprintf(logged, sizeof(logged), __VA_ARGS__); no_secrets(); } while (0)
#define ESP_LOGE(tag, ...) LOG(tag __VA_ARGS__)
#define ESP_LOGW(tag, ...) LOG(tag __VA_ARGS__)
#define ESP_LOGI(tag, ...) LOG(tag __VA_ARGS__)
#define BASE_TAG "base "
#define TAG "main "
#define esp_openthread_lock_acquire(t) assert(++locks == 1)
#define esp_openthread_lock_release() assert(--locks == 0)
#define esp_openthread_get_instance() ((otInstance *)NULL)
#define esp_read_mac(m, b) ((void)(m), ESP_FAIL)
#define ESP_RETURN_ON_FALSE(x, err, ...) do { if (!(x)) return err; } while (0)
#define ESP_RETURN_VOID_ON_FALSE(x, ...) do { if (!(x)) return; } while (0)
#define ESP_GOTO_ON_FALSE(x, e, label, ...) do { if (!(x)) { ret = e; goto label; } } while (0)
#define ERROR_EXIT(x, label, ...) do { ret = (x); if (ret) goto label; } while (0)
#define Json2ActiveDataset(a, b) ((void)(a), ESP_FAIL)
#define Json2PendingDataset(a, b) ((void)(a), ESP_FAIL)
#define add_prefix_field(p) ((void)(p))
static esp_err_t esp_openthread_auto_start(otOperationalDatasetTlvs *t) {
    return set_active(t) || set_ip6(true) || set_thread(true) ? ESP_FAIL : ESP_OK;
}
#include "esp_br_dataset.c"
#include "esp_br_dataset_import.c"
"""
code = code.replace('#include "openthread/platform/settings.h"\n',
                    '#include "openthread/platform/settings.h"\n#include "esp_br_dataset.h"\n', 1)
code += '\n'.join(line for line in header.splitlines() if line.startswith(
    ('#define NETWORK_', '#define ESP_OT_REST_CONTENT_TYPE_', '#define ESP_OT_REST_DATASET_TYPE',
     '#define ESP_OT_DATASET_TYPE_'))) + '\n'
code += header[header.index('typedef struct thread_network_form_param'):
               header.index('} thread_network_formation_param_t;')] + '} thread_network_formation_param_t;\n'
code += 'static const char s_ot_state[5][10] = {"disabled", "detached", "child", "router", "leader"};\n'
for name in ['esp_err_t hex_to_string', 'esp_err_t string_to_hex', 'void network_formation_param_reset',
             'esp_err_t network_formation_param_json_convert2_struct']:
    code += function(base, name)
for name in ['otError handle_openthread_form_network_request', 'static cJSON *dataset_summary',
             'cJSON *handle_openthread_dataset_status_request',
             'otError handle_openthread_dataset_import_request',
             'void handle_ot_resource_node_set_dataset_request']:
    code += function(api, name)
code += function(launch, 'static void start_thread_from_settings')
code += r"""
static char text[4096]; /* last response or message */
static blob A, B;

static void load(blob *b, const char *hex) {
    otOperationalDatasetTlvs t;
    char message[96];
    assert(esp_br_dataset_decode(hex, &t, message) == OT_ERROR_NONE);
    memcpy(b->data, t.mTlvs, b->size = t.mLength);
}
static bool same(const blob *a, const blob *b) {
    otOperationalDatasetTlvs t, expected = {.mLength = b->size};
    for (int i = 0; a == &active && i < 2; i++) { /* Avoid the side effects of reading without a key. */
        if (key_value(active.data, active.size, i) && !keys[i].size) return false;
    }
    get(a, &t);
    memcpy(expected.mTlvs, b->data, b->size);
    return t.mLength == b->size && (!b->size || otDatasetTlvsCompare(&t, &expected)); /* PUT may reorder TLVs. */
}
static void store(const blob *b) { /* Place a dataset as an earlier save left it. */
    memset(keys, 0, sizeof(keys));
    active = *b;
    for (int i = 0; i < 2; i++) {
        uint8_t *value = key_value(active.data, active.size, i);
        if (!value) continue;
        memcpy(keys[i].data, value, keys[i].size = 16);
        memset(value, 0, 16);
    }
}
static void no_secrets(void) {
    const char *secret[] = {KEY_A, KEY_B, PSKC_A, PSKC_B, HEX_A, HEX_B};
    for (int i = 0; i < 6; i++) assert(!strstr(text, secret[i]) && !strstr(logged, secret[i]));
}
static void reset(const blob *current) {
    memset(&active, 0, sizeof(active));
    memset(keys, 0, sizeof(keys));
    memset(&pending, 0, sizeof(pending));
    memset(&txn, 0, sizeof(txn));
    if (current) store(current);
    free_entries = 200;
    thread_on = ip6_on = current != NULL;
    unreadable = false;
    writes = fail_at = cut_at = sticky = corrupt_active = generated = locks = saves = 0;
}
static const char *revision(void) {
    static char value[ESP_BR_DATASET_REVISION_SIZE];
    cJSON *status = handle_openthread_dataset_status_request();
    assert(cJSON_PrintPreallocated(status, text, sizeof(text), false));
    no_secrets();
    char *found = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(status, "current"), "revision"));
    snprintf(value, sizeof(value), "%s", found ? found : "");
    cJSON_Delete(status);
    return found ? value : NULL;
}
static int import(const char *action, const char *hex, const char *rev) {
    cJSON *request = cJSON_CreateObject(), *log = cJSON_CreateString(""), *response = NULL;
    cJSON_AddStringToObject(request, "action", action);
    if (hex) cJSON_AddStringToObject(request, "dataset", hex);
    if (rev) cJSON_AddStringToObject(request, "revision", rev);
    int error = handle_openthread_dataset_import_request(request, &response, log);
    assert(response && !locks);
    assert(cJSON_PrintPreallocated(response, text, sizeof(text), false));
    strcat(text, cJSON_GetStringValue(log));
    no_secrets();
    cJSON_Delete(request);
    cJSON_Delete(log);
    cJSON_Delete(response);
    return error;
}
static int form(const char *rev) {
    cJSON *request = cJSON_CreateObject(), *log = cJSON_CreateString("");
    cJSON_AddStringToObject(request, "networkName", "SYNTH-FORM");
    cJSON_AddStringToObject(request, "networkKey", KEY_B);
    cJSON_AddStringToObject(request, "panId", "0x4321");
    cJSON_AddStringToObject(request, "extPanId", "0102030405060708");
    cJSON_AddNumberToObject(request, "channel", 20);
    if (rev) cJSON_AddStringToObject(request, "replaceRevision", rev);
    int error = handle_openthread_form_network_request(request, log);
    assert(!locks);
    cJSON_Delete(request);
    cJSON_Delete(log);
    return error;
}
static int put(const char *hex) {
    cJSON *request = cJSON_CreateObject(), *log = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "Content-Type", "text/plain");
    cJSON_AddStringToObject(request, "DatasetType", "active");
    cJSON_AddStringToObject(request, "DatasetData", hex);
    handle_ot_resource_node_set_dataset_request(request, log);
    int status = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(log, "ErrorCode"));
    assert(!locks);
    cJSON_Delete(request);
    cJSON_Delete(log);
    return status;
}
/* One boot attempt, optionally cut before mutation "cut". False if the device reset. */
static bool boot_once(int cut) {
    otOperationalDatasetTlvs t;
    thread_on = ip6_on = false;
    writes = fail_at = sticky = locks = 0;
    cut_at = cut;
    if (!SURVIVES()) return false;
#if PREPARED
    esp_br_dataset_prepare_recovery();
#endif
    get(&active, &t); /* otInstanceInit: Mle::Restore reads the dataset. */
    locks = 1;
    start_thread_from_settings();
    locks = 0;
    power_armed = false;
    return true;
}
static bool boots(void) { /* Uninterrupted boots. A state that resets five times never recovers. */
    for (int i = 0; i < 5; i++) if (boot_once(0)) return true;
    return false;
}
static void boot(void) { assert(boots()); }
static void untouched(const blob *expected) {
    assert(!writes && thread_on && ip6_on && !txn.size && same(&active, expected));
}
struct bad { const char *hex, *message; };
static const struct bad bad[] = { BAD };

/* Replace A by B, or join B on an empty device. True if power was lost before mutation "cut". */
static bool interrupted(int join, int cut) {
    reset(join ? NULL : &A);
    const char *rev = revision();
    cut_at = cut;
    if (!SURVIVES()) return true;
    assert(import(join ? "join" : "replace", HEX_B, rev) == OT_ERROR_NONE);
    power_armed = false;
    return false;
}
static void recovered(int join) { /* The prior dataset, or a new network where there was none. */
    assert(thread_on && !txn.size);
    assert(join ? generated && active.size && !same(&active, &B) : same(&active, &A) && !generated);
}

int main(void) {
    int cuts = 0, faults = 0, loops = 0;
    load(&A, HEX_A);
    load(&B, HEX_B);
    __lsan_disable(); /* A simulated reset abandons the request in progress. */

    /* Every single interruption of a replacement must leave a device that boots. */
    for (int cut = 1; interrupted(0, cut); cut++) {
        bool key = keys[0].size, pskc = keys[1].size;
        asserts = 0;
        if (!boots()) loops++;
        if (asserts) printf("cut before mutation %d: Network Key %s, PSKc %s: %s\n", cut, key ? "present" : "missing",
                            pskc ? "present" : "missing", boot_once(0) ? "extra reset" : "every boot asserts");
    }
    if (EXPECT_LOOP) {
        puts(loops ? "PASS negative control: boot loop reproduced" : "FAIL: no boot loop");
        return !loops;
    }
    if (loops) return puts("FAIL: boot loop"), 1;

    /* Malformed or incomplete input changes nothing and names the problem. */
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        reset(&A);
        const char *rev = revision();
        const char *actions[] = {"validate", "join", "replace"};
        for (int j = 0; j < 3; j++) {
            int error = import(actions[j], bad[i].hex, rev);
            if (error != OT_ERROR_INVALID_ARGS || !strstr(text, bad[i].message)) {
                printf("case %zu: expected \"%s\", got %d %s\n", i, bad[i].message, error, text);
                return 1;
            }
            untouched(&A);
        }
    }
    reset(&A);
    assert(import("validate", HEX_B, NULL) == OT_ERROR_NONE && strstr(text, "SYNTH-41"));
    assert(import("erase", HEX_B, revision()) == OT_ERROR_INVALID_ARGS);
    untouched(&A);

    /* Join, stale or absent confirmation, pending dataset, unreadable storage. */
    assert(import("join", HEX_B, NULL) == OT_ERROR_INVALID_STATE);
    assert(import("replace", HEX_B, NULL) == OT_ERROR_INVALID_STATE);
    assert(import("replace", HEX_B, "0000000000000000") == OT_ERROR_INVALID_STATE);
    assert(import("restore", NULL, revision()) == OT_ERROR_INVALID_STATE);
    assert(form(NULL) == OT_ERROR_INVALID_STATE);
    pending = B;
    assert(import("replace", HEX_B, revision()) == OT_ERROR_INVALID_STATE);
    pending.size = 0;
    untouched(&A);
    unreadable = true;
    assert(import("join", HEX_B, NULL) == OT_ERROR_FAILED);
    assert(import("replace", HEX_B, "0000000000000000") == OT_ERROR_FAILED);
    unreadable = false;
    free_entries = 63;
    assert(import("replace", HEX_B, revision()) == OT_ERROR_NO_BUFS);
    untouched(&A);

    /* A lost key defers startup, is reported, and can be repaired by import. */
    memset(keys, 0, sizeof(keys));
    generated = 0;
    boot();
    assert(keys[0].size && keys[1].size); /* OpenThread stored zeros as the keys. */
    assert(!thread_on && !generated && revision() && strstr(text, "\"networkKeySet\":false,\"pskcSet\":false"));
    free_entries = 200;
    assert(import("replace", HEX_B, revision()) == OT_ERROR_NONE && thread_on && same(&active, &B));

    /* Join an empty device; persists across a reboot. */
    reset(NULL);
    assert(import("replace", HEX_B, "x") == OT_ERROR_INVALID_STATE);
    assert(import("join", HEX_B, NULL) == OT_ERROR_NONE && strstr(text, "\"persisted\":true"));
    assert(thread_on && same(&active, &B));
    boot();
    assert(thread_on && !generated && same(&active, &B));

    /* Replace, reboot, restore. A used confirmation is stale. */
    reset(&A);
    char old[ESP_BR_DATASET_REVISION_SIZE];
    strcpy(old, revision());
    assert(import("replace", HEX_B, old) == OT_ERROR_NONE && thread_on && same(&active, &B));
    assert(import("replace", HEX_B, old) == OT_ERROR_INVALID_STATE);
    saves = imports = 0;
    boot();
    assert(same(&active, &B) && !generated && !saves && !imports); /* Boot does not rewrite the keys. */
    assert(import("restore", NULL, revision()) == OT_ERROR_NONE && same(&active, &A));

    /* A partial dataset from the original incident can be replaced. */
    blob partial;
    load(&partial, "000300000f" "01021234" "0510" KEY_A);
    reset(&partial);
    assert(import("replace", HEX_B, revision()) == OT_ERROR_NONE && same(&active, &B));

    /* Form uses the same confirmation. */
    reset(&A);
    assert(form(revision()) == OT_ERROR_NONE && thread_on && !same(&active, &A));
    assert(revision() && strstr(text, "SYNTH-FORM") && strstr(text, "SYNTH-31"));

    /* PUT: needs Thread disabled, keeps it disabled, refuses incomplete results. */
    reset(&A);
    assert(put(HEX_B) == 409);
    untouched(&A);
    thread_on = ip6_on = false;
    assert(put(HEX_B) == 200 && same(&active, &B) == true && !thread_on);
    store(&partial);
    assert(put("01024321") == 400 && same(&active, &partial));

    /* A write that stores the wrong bytes is detected by the readback. */
    reset(&A);
    const char *rev = revision();
    corrupt_active = 1;
    assert(import("replace", HEX_B, rev) == OT_ERROR_FAILED && strstr(text, "recovery_pending"));
    assert(import("replace", HEX_B, rev) == OT_ERROR_INVALID_STATE);
    corrupt_active = 0;
    boot();
    assert(thread_on && same(&active, &A) && !txn.size);

    /* Fail each mutation once, then persistently, for replace and join. */
    for (int from_empty = 0; from_empty < 2; from_empty++) {
        const blob none = {0}, *before = from_empty ? &none : &A;
        for (sticky = 0; sticky < 2; sticky++) {
            int keep = sticky;
            for (int n = 1;; n++) {
                reset(from_empty ? NULL : &A);
                rev = revision();
                sticky = keep;
                fail_at = n;
                if (!SURVIVES()) { /* OpenThread asserted; the device reset. */
                    faults++;
                    boot();
                    assert(thread_on && !txn.size);
                    assert(from_empty ? generated == 1 : same(&active, &A) && !generated);
                    continue;
                }
                int error = import(from_empty ? "join" : "replace", HEX_B, rev);
                power_armed = false;
                if (writes < n) {
                    assert(error == OT_ERROR_NONE && same(&active, &B));
                    break;
                }
                faults++;
                assert(error == OT_ERROR_FAILED && strstr(text, "\"persisted\":false"));
                if (!strstr(text, "recovery_pending")) assert(same(&active, before));
                if (!keep && !from_empty && !strstr(text, "recovery_pending")) assert(thread_on && ip6_on && same(&active, &A));
                boot();
                assert(thread_on && txn.size == 0);
                assert(from_empty ? generated == 1 : same(&active, &A) && !generated);
            }
            sticky = keep;
        }
    }

    /* Lose power before each mutation, then at any point of the next two boots. */
    for (int join = 0; join < 2; join++) {
        for (int first = 1; interrupted(join, first); first++) {
            for (int second = 1; interrupted(join, first) && !boot_once(second); second++) {
                for (int third = 1, done = 0; !done; third++) {
                    assert(interrupted(join, first) && !boot_once(second));
                    done = boot_once(third);
                    cuts++;
                    boot();
                    recovered(join);
                }
            }
            /* The same interruption on ten boots in a row does no lasting damage. */
            for (int again = 1; again < 16; again++) {
                assert(interrupted(join, first));
                for (int i = 0; i < 10; i++) boot_once(again);
                boot();
                recovered(join);
            }
            /* If the unfinished record cannot be erased, a later boot succeeds. */
            assert(interrupted(join, first));
            fail_erase = 1;
            boots();
            fail_erase = 0;
            boot();
            recovered(join);
        }
    }

    /* An unreadable recovery record never lets an absent dataset become a new network. */
    reset(&A);
    txn.size = 3;
    boot();
    assert(thread_on && same(&active, &A));
    active.size = 0;
    boot();
    assert(!thread_on && !generated);

    printf("PASS: %zu rejected inputs, %d injected faults, %d repeated power cuts; join, replace, restore, form, PUT and boot\n",
           sizeof(bad) / sizeof(*bad), faults, cuts);
}
"""


def key(hex_dataset, kind):
    data, i = bytes.fromhex(hex_dataset), 0
    while data[i] != kind:
        i += 2 + data[i + 1]
    return data[i + 2:i + 2 + data[i + 1]].hex()


defines = {'HEX_A': A, 'HEX_B': B, 'TEMPLATE': dataset(0x51), 'KEY_A': key(A, 5), 'KEY_B': key(B, 5),
           'PSKC_A': key(A, 4), 'PSKC_B': key(B, 4)}
prefix = ''.join(f'#define {name} "{value}"\n' for name, value in defines.items())
prefix += f'#define PREPARED {int(prepared)}\n#define EXPECT_LOOP {int(expect_loop)}\n'
prefix += '#define BAD ' + ', '.join(f'{{"{value}", "{message}"}}' for value, message in bad) + '\n'

core = ['api/dataset_api', 'api/ip6_api', 'meshcop/dataset', 'meshcop/meshcop_tlvs', 'meshcop/timestamp',
        'meshcop/network_name', 'common/tlvs', 'common/string', 'common/binary_search', 'mac/channel_mask',
        'mac/mac_types', 'net/ip6_address', 'radio/radio', 'thread/key_manager', 'thread/mle_tlvs',
        'common/offset_range', 'thread/mle_types', 'utils/parse_cmdline']
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / 'nvs.h').write_text('#pragma once\ntypedef int esp_err_t; typedef int nvs_handle_t;\n'
                               'enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_ARG, ESP_ERR_NVS_NOT_FOUND };\n'
                               'enum { NVS_READONLY, NVS_READWRITE };\n'
                               'typedef struct { size_t available_entries; } nvs_stats_t;\n')
    (tmp / 'esp_log.h').write_text('')
    (tmp / 'psa').mkdir()
    (tmp / 'mbedtls').mkdir()
    (tmp / 'mbedtls/version.h').write_text('#define MBEDTLS_VERSION_NUMBER 0x04000000\n')
    # A test-only digest; the transaction only needs distinct values.
    (tmp / 'psa/crypto.h').write_text(r"""
enum { PSA_SUCCESS, PSA_ALG_SHA_256 };
#define psa_crypto_init() PSA_SUCCESS
static int psa_hash_compute(int alg, const uint8_t *in, size_t n, uint8_t *out, size_t size, size_t *length) {
    uint64_t h = 1469598103934665603u;
    (void)alg;
    for (size_t i = 0; i < n; i++) h = (h ^ in[i]) * 1099511628211u;
    for (size_t i = 0; i < size; i++) out[i] = (uint8_t)(h >> i % 8 * 8);
    *length = size;
    return PSA_SUCCESS;
}
""")
    (tmp / 'test.c').write_text(prefix + code)
    sanitize = ['-g', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
    cxx = ['g++', '-std=c++17', '-c', '-w', '-g', '-O1', '-ffunction-sections', '-fdata-sections', '-fno-exceptions',
           '-fno-rtti', '-DOPENTHREAD_FTD=1', '-DOPENTHREAD_CONFIG_THREAD_VERSION=5',
           '-DOPENTHREAD_PROJECT_CORE_CONFIG_FILE="openthread-core-simulation-config.h"',
           '-I', ot / 'examples/platforms/simulation', '-I', ot / 'include', '-I', ot / 'src/core', '-I', ot / 'src', '-I', ot / 'src/include',
           # No cryptography is reached; the platform backend avoids mbedTLS headers.
           '-DOPENTHREAD_CONFIG_CRYPTO_LIB=2', '-DOPENTHREAD_CONFIG_AES_CONTEXT_SIZE=16',
           '-DOPENTHREAD_CONFIG_HMAC_SHA256_CONTEXT_SIZE=16', '-DOPENTHREAD_CONFIG_HKDF_CONTEXT_SIZE=16',
           '-DOPENTHREAD_CONFIG_SHA256_CONTEXT_SIZE=16', '-I', tmp]
    jobs = [cxx + [ot / f'src/core/{name}.cpp', '-o', tmp / (name.replace('/', '_') + '.o')]
            for name in core]
    jobs.append(['gcc', '-std=gnu11', '-c', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                 '-Wno-unused-function', '-Wno-sign-compare', '-Wno-clobbered', *sanitize, '-I', tmp, '-I', ot / 'include', '-I', json,
                 '-I', server / 'src', '-I', server / 'include', tmp / 'test.c', '-o', tmp / 'test.o'])
    jobs.append(['gcc', '-c', '-w', *sanitize, json / 'cJSON.c', '-o', tmp / 'cjson.o'])

    def compile_one(job):
        return subprocess.run(list(map(str, job)), text=True, capture_output=True)

    with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        for result in pool.map(compile_one, jobs):
            if result.returncode:
                sys.exit(result.stderr[:3000])
    exe = tmp / 'import'
    # Only the parsing and validation paths are reachable. Unreached references into
    # the rest of the stack stay unresolved and would crash if ever called.
    subprocess.run(['g++', '-no-pie', *sanitize, *map(str, tmp.glob('*.o')), '-lm', '-Wl,--gc-sections',
                    '-Wl,--unresolved-symbols=ignore-all', '-o', str(exe)], check=True)
    subprocess.run([exe], check=True, timeout=60)
