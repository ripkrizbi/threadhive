"""Compile production paths with real cJSON and fake OT/NVS. No device access."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
server = root / 'components/esp_ot_br_server'
idf = Path(sys.argv[1]).resolve() / 'components'
json = idf / 'json/cJSON'
ot = idf / 'openthread/openthread/include'
base = (server / 'src/esp_br_web_base.c').read_text()
header = (server / 'private_include/esp_br_web_base.h').read_text()
launch = (root / 'examples/common/thread_border_router/src/border_router_launch.c').read_text()


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2] + '\n'


code = r"""
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "cJSON.h"
#include "openthread/dataset_ftd.h"
#include "openthread/platform/settings.h"
#include "openthread/border_router.h"
#include "openthread/thread.h"
#define ESP_RETURN_VOID_ON_FALSE(x, ...) assert(x)
#define ESP_GOTO_ON_FALSE(x,e,label,...) do { if (!(x)) { ret = e; goto label; } } while (0)
#define otThreadGetDeviceRole(i) OT_DEVICE_ROLE_DISABLED
#define otDatasetGetPendingTlvs(i,t) (accesses++, OT_ERROR_FAILED)
#define Json2ActiveDataset(a,b) ((void)(a), ESP_FAIL)
#define Json2PendingDataset(a,b) ((void)(a), ESP_FAIL)
#define otDatasetUpdateTlvs(...) (mutations++, OT_ERROR_NONE)
#define otDatasetSetPendingTlvs(...) (mutations++, OT_ERROR_NONE)
static int accesses;
typedef int esp_err_t, nvs_handle_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_ARG, ESP_ERR_NVS_NOT_FOUND, NVS_READONLY };
#define ESP_RETURN_ON_FALSE(x, err, ...) do { if (!(x)) return err; } while (0)
#define ERROR_EXIT(x, label, ...) do { ret = (x); if (ret) goto label; } while (0)
#define ESP_LOGW(...)
#define ESP_LOGE(...)
#define ESP_LOGI(...)
static int opens, lookup, reads, parse, created, started, mutations, locks, joined;
static otOperationalDatasetTlvs record;
static int save_join(const otOperationalDataset *dataset) {
    assert(locks == 1 && dataset->mChannel == 15 && dataset->mPanId == 123);
    for (int i = 0; i < OT_NETWORK_KEY_SIZE; ++i)
        assert(dataset->mNetworkKey.m8[i] == i * 17);
    mutations++;
    joined++;
    return OT_ERROR_NONE;
}
static otInstance *esp_openthread_get_instance(void) { return NULL; }
static int nvs_open(const char *ns, int mode, int *h) {
    assert(!strcmp(ns,"openthread") && mode == NVS_READONLY);
    *h = 1;
    return opens;
}
static int nvs_find_key(int h, const char *key, void *type) {
    assert(h == 1 && !strcmp(key,"OT0100"));
    return lookup;
}
#define nvs_close(h) assert(h == 1)
#define otDatasetGetActiveTlvs(i,t) (accesses++, *(t) = record, reads)
#define otDatasetParseTlvs(t,p) ((void)(p), parse)
#define otDatasetCreateNewNetwork(i,d) (created++, memset(d,0,sizeof(*(d))), OT_ERROR_NONE)
#define esp_read_mac(m,b) ESP_FAIL
#define otDatasetConvertToTlvs(d,t) ((t)->mLength = 1)
#define esp_openthread_auto_start(t) (started++, ESP_OK)
#define esp_openthread_lock_acquire(t) assert(++locks == 1)
#define esp_openthread_lock_release() assert(--locks == 0)
#define otThreadSetEnabled(i,b) ((void)(i), mutations++, OT_ERROR_NONE)
#define otIp6SetEnabled(i,b) (mutations++, OT_ERROR_NONE)
#define otDatasetSetActive(i,d) save_join(d)
#define otJoinerStart(...) (s_join_state = OT_ERROR_NONE)
#define OT_ERROR_GENERIC OT_ERROR_FAILED
#define xSemaphoreTake(...) 1
#define pdTRUE 1
#define parse_ipv6_prefix_from_string(...) OT_ERROR_NONE
#define network_prefix_add(c) OT_ERROR_NONE
static otError s_join_state;
struct scan { int id, channel, panid; };
typedef struct node { struct scan *network; struct node *next; } thread_network_list_t;
static struct scan synthetic = {1, 15, 123};
static thread_network_list_t entry = {&synthetic, NULL}, *s_networkList = &entry;
static int s_networkList_count = 1;
"""
code += '\n'.join(line for line in header.splitlines() if line.startswith(
    ('#define NETWORK_PSKD_MAX_SIZE', '#define CREDENTIAL_TYPE_', '#define ESP_OT_REST_CONTENT_TYPE_',
     '#define ESP_OT_REST_DATASET_TYPE', '#define ESP_OT_DATASET_TYPE_'))) + '\n'
code += header[header.index('typedef struct thread_network_join_param'):header.index('} thread_network_join_param_t;')] + '} thread_network_join_param_t;\n'
code += '#include "esp_br_dataset.c"\n'
# Transactions have their own test. Here a PUT that reaches one is one mutation.
code += '#define esp_br_dataset_recover(i) OT_ERROR_NONE\n'
code += '#define esp_br_dataset_has_network_key(t) true\n'
code += '#define esp_br_dataset_apply(i,t,m,r,out) ((void)(out), mutations++, OT_ERROR_NONE)\n'
code += function(launch, 'static void start_thread_from_settings')
for name in ['esp_err_t string_to_hex', 'void network_join_param_reset',
             'esp_err_t network_join_param_json_convert2_struct']:
    code += function(base, name)
api = (server / 'src/esp_br_web_api.c').read_text()
code += function(api, 'otError handle_openthread_join_network_request')
code += function(api, 'void handle_ot_resource_node_set_dataset_request')
code += r"""
static int join(const char *key, bool pskd) {
    cJSON *request = cJSON_CreateObject(), *log = cJSON_CreateString("");
    cJSON_AddNumberToObject(request,"index",1);
    cJSON_AddStringToObject(request,"credentialType",pskd ? "pskdType" : "networkKeyType");
    if (key) cJSON_AddStringToObject(request,"networkKey",key);
    if (pskd) cJSON_AddStringToObject(request,"pskd","TEST1234");
    int result = handle_openthread_join_network_request(request,log);
    cJSON_Delete(request);
    cJSON_Delete(log);
    assert(!locks);
    return result;
}
static void put(const char *type, const char *data, int expected) {
    cJSON *request = cJSON_CreateObject(), *log = cJSON_CreateObject();
    cJSON_AddStringToObject(request,"Content-Type","text/plain");
    cJSON_AddStringToObject(request,"DatasetType",type);
    if (data) cJSON_AddStringToObject(request,"DatasetData",data);
    handle_ot_resource_node_set_dataset_request(request,log);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(log,"ErrorCode")) == expected);
    cJSON_Delete(request);
    cJSON_Delete(log);
    assert(!locks);
}
static char key[] = "0011223344556677" "8899aAbBcCdDeEfF";
static void blocked(void) {
    assert(join(key,false) != OT_ERROR_NONE);
    assert(!mutations && !joined);
}
static void unreadable(void) {
    blocked();
    start_thread_from_settings();
    assert(!started && !created);
}
int main(void) {
    uint8_t decoded[16] = {0};
    assert(string_to_hex(key, decoded, sizeof(decoded)) == ESP_OK);
    for (int i = 0; i < 16; ++i) assert(decoded[i] == i * 17);
    for (int i = 0; i < 32; ++i) {
        char saved = key[i];
        key[i] = 'z';
        assert(string_to_hex(key, decoded, sizeof(decoded)) != ESP_OK);
        blocked();
        key[i] = saved;
    }
    const char *invalid[] = {NULL, "", "0", "0102f", "00gg"};
    for (size_t i = 0; i < sizeof(invalid)/sizeof(*invalid); ++i) {
        put("active", invalid[i], 400);
        put("pending", invalid[i], 400);
    }
    assert(!accesses && !mutations && !created);
    // Simulate readable partial and commissioned records. OT parsing is mocked.
    memset(record.mTlvs, 0x5a, sizeof(record.mTlvs));
    record.mLength = 3;
    blocked();
    record.mLength = 0;
    unreadable();
    record.mLength = 80;
    assert(join(NULL,true) != OT_ERROR_NONE && !mutations); // PSKd is blocked too
    blocked();
    parse = OT_ERROR_INVALID_ARGS;
    unreadable();
    parse = 0;
    reads = OT_ERROR_FAILED;
    unreadable();
    reads = OT_ERROR_NOT_FOUND;
    lookup = ESP_OK; // masked blob read error
    unreadable();
    lookup = ESP_FAIL;
    unreadable();
    opens = ESP_FAIL;
    unreadable();
    opens = ESP_ERR_NVS_NOT_FOUND; // Blank NVS, no namespace yet
    start_thread_from_settings();
    assert(started == 1 && created == 1);
    started = created = 0;
    lookup = ESP_ERR_NVS_NOT_FOUND;
    opens = ESP_OK;
    assert(join(NULL,false) && join("",false) && join("aa",false));
    char oversized[34] = {0};
    memset(oversized, 'b', 33);
    assert(join(oversized,false) != OT_ERROR_NONE);
    assert(join(key,false) == OT_ERROR_NONE && joined == 1);
    assert(join(NULL,true) == OT_ERROR_NONE && joined == 1);
    start_thread_from_settings();
    assert(started == 1 && created == 1);
    reads = OT_ERROR_NONE;
    int enabled = mutations;
    start_thread_from_settings(); // Enables IPv6 and Thread without saving again
    assert(started == 1 && created == 1 && mutations == enabled + 2);
    int before = mutations;
    put("active", "0102007b", 200);
    assert(mutations == before + 2);
    puts("PASS: Join, full key decoding, PSKd, blank NVS, startup faults and dataset PUT");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / 'nvs.h').write_text('// NVS fakes declared by harness\n')
    exe = Path(tmp) / 'guards'
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                    '-fsanitize=address,undefined', '-I', str(ot), '-I', str(json),
                    '-I', tmp, '-I', str(server / 'src'), '-I', str(server / 'include'),
                    '-x', 'c', '-', str(json / 'cJSON.c'), '-lm', '-o', str(exe)],
                   input=code, text=True, check=True)
    subprocess.run([exe], check=True)
