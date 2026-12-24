"""Host regressions for #5 and #12. Extract pinned code, fake hardware boundaries."""
from pathlib import Path
import subprocess
import sys
import tempfile

ot = Path(sys.argv[1]) / 'components/openthread'
src = ot / 'src'
app = Path(__file__).resolve().parents[2] / 'examples/basic_thread_border_router/components/donglem_backbone'


def fn(path, signature):
    text = path.read_text()
    start = text.index(signature)
    return text[start:text.index('\n}', start) + 2] + '\n'


header = (ot / 'private_include/esp_openthread_platform.h').read_text()
platform = src / 'esp_openthread_platform.cpp'
code = r'''
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdio>
using otInstance = int;
using esp_openthread_mainloop_context_t = int;
using esp_err_t = int;
using otError = int;
enum {ESP_OK, ESP_FAIL, ESP_ERR_INVALID_ARG, ESP_ERR_NO_MEM, ESP_ERR_INVALID_STATE};
#define ESP_RETURN_ON_FALSE(x, err, ...) do { if (!(x)) return err; } while(0)
#define ESP_LOGE(...)
#define ESP_LOGI(...)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) assert((x)==0)
#define OT_ERROR_NONE 0
#define portMAX_DELAY 99
'''
code += header[header.index('#define WORKFLOW_MAX_NAMELEN'):header.index('} esp_openthread_platform_workflow_t;')+len('} esp_openthread_platform_workflow_t;')]
code += '''
static esp_openthread_platform_workflow_t *s_workflow_list;
static int visits, updates;
static bool resolver;
void update(int*) { assert(resolver); ++updates; }
int process(int*, const int*) { ++visits; return resolver ? ESP_OK : ESP_FAIL; }
'''
for sig in ('esp_err_t esp_openthread_platform_workflow_register',
            'void esp_openthread_platform_workflow_unregister',
            'void esp_openthread_platform_update(', 'esp_err_t esp_openthread_platform_process('):
    code += fn(platform, sig)
code += '''
using TickType_t = int;
using BaseType_t = int;
int outer, inner, closes, instance;
int *s_openthread_mutex = &outer, *s_openthread_task_mutex = &inner;
#define pdTRUE 1
int xSemaphoreTakeRecursive(int *m,int) { assert(!*m); return ++*m; }
void xSemaphoreGiveRecursive(int *m) { assert(*m==1); --*m; }
#define xSemaphoreGetMutexHolder(m) (*(m))
#define xTaskGetCurrentTaskHandle() 1
'''
for sig in ('bool esp_openthread_lock_acquire', 'void esp_openthread_lock_release',
            'bool esp_openthread_task_switching_lock_acquire',
            'void esp_openthread_task_switching_lock_release'):
    code += fn(src / 'esp_openthread_lock.c', sig)
code += '''
struct udp_pcb {} pcb;
struct otUdpSocket { void *mHandle; };
void udp_remove(udp_pcb *arg) { assert(arg==&pcb); ++closes; }
void tcpip_callback(void (*f)(void*),void *arg) { assert(outer && !inner); f(arg); }
'''
udp = src / 'port/esp_openthread_udp.c'
code += fn(udp, 'static void udp_close_task(void *ctx)\n{')
code += fn(udp, 'otError otPlatUdpClose')
code += '''
int *esp_openthread_get_instance() { return &instance; }
void otInstanceFinalize(int*) {
    assert(inner && outer);
    otUdpSocket live{&pcb}, empty{nullptr};
    assert(!otPlatUdpClose(&live) && !otPlatUdpClose(&empty));
    assert(inner && outer);
}
int esp_openthread_platform_deinit() { assert(!outer && !inner); return ESP_OK; }
'''
code += fn(src / 'esp_openthread_instance.cpp', 'void esp_openthread_instances_deinit')
code += fn(src / 'esp_openthread.cpp', 'esp_err_t esp_openthread_deinit(void)')
code += '''
using esp_netif_t = int;
int eth, sta, starts, switches, stops, mc, fault;
int *preferred, *s_active, *s_bound, *selected;
bool s_binding_fault, s_trel_restore_pending, trel=true, dns, routing;
int *preferred_backbone() { return preferred; }
bool otTrelIsEnabled(int*) { return trel; }
void otTrelSetEnabled(int*,bool x) { assert(inner && outer); trel=x; }
void otDnssdUpstreamQuerySetEnabled(int*,bool x) { dns=x; }
int otBorderRoutingSetEnabled(int*,bool x) { routing=x; return 0; }
int nat64_remove_all_sessions() { assert(!routing && !dns && !trel); return 0; }
void *esp_netif_get_netif_impl(int *n) { return n; }
void esp_openthread_set_backbone_netif(int *n) { assert(!routing && !mc); selected=n; }
int esp_openthread_border_router_init() { ++starts; routing=true; ++mc; return 0; }
void esp_openthread_multicast_router_deinit() { assert(mc==1); --mc; }
int esp_openthread_infra_if_deinit() { assert(!routing && !trel); ++stops; return 0; }
int esp_openthread_infra_if_init(void *n) {
    assert(n==selected); ++switches; routing=true; return 0;
}
int esp_openthread_multicast_router_init() { if(fault) return ESP_FAIL; ++mc; return 0; }
'''
code += fn(app / 'idf61_binding.h', 'static esp_err_t bind_infrastructure')
code += fn(app / 'donglem_backbone.c', 'static void reconcile_backbone')
code += '''
void move_to(int *n) {
    preferred=n;
    reconcile_backbone();
    assert(!inner && !outer && !s_binding_fault && s_active==n);
    assert(routing==!!n && trel==!!n && dns==!!n);
}
int main() {
    int loop=0;
    for(int i=0;i<100;i++){
        const char *name="dns_upstream_query";
        resolver=true;
        assert(!esp_openthread_platform_workflow_register(update,process,name));
        assert(!esp_openthread_platform_workflow_register(update,process,name));
        esp_openthread_platform_update(&loop);
        assert(!esp_openthread_platform_process(&instance,&loop));
        esp_openthread_platform_update(&loop);
        esp_openthread_platform_workflow_unregister(name);
        resolver=false;
        assert(!s_workflow_list && !esp_openthread_platform_process(&instance,&loop));
    }
    assert(updates==200 && visits==100);
    assert(esp_openthread_platform_workflow_register(update,process,"01234567890123456789012345678901")
           == ESP_ERR_INVALID_ARG);
    assert(!esp_openthread_platform_workflow_register(update,process,"trel"));
    assert(esp_openthread_platform_process(&instance,&loop)==ESP_FAIL);
    esp_openthread_platform_workflow_unregister("trel");
    assert(!esp_openthread_deinit() && closes==1);
    move_to(nullptr);
    for(int i=0;i<100;i++){
        move_to(&eth); move_to(&eth); move_to(nullptr); move_to(&eth);
        move_to(&sta); move_to(&eth);
    }
    assert(starts==1 && switches==200 && stops==200);
    fault=1; preferred=&sta; reconcile_backbone(); reconcile_backbone();
    assert(s_binding_fault && !s_active && !routing && !inner && !outer && switches==201);
    puts("PASS workflow removal, process error, finalization ownership, suspend, rebind, failure");
}
'''
with tempfile.TemporaryDirectory() as temp:
    exe = Path(temp) / 'lifecycle'
    subprocess.run(['c++', '-std=c++17', '-Wall', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-x', 'c++', '-', '-o', exe],
                   input=code, text=True, check=True)
    subprocess.run([exe], check=True)
