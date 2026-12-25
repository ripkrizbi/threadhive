"""Compile actual adapter/manager with an adversarial pinned-port model.

This verifies ordering/context contracts, not execution of the binary archive.
Each mutation must compile and fail an assertion, not merely fail compilation.
"""
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import resource

# Negative controls intentionally abort. Do not leave core files in the tree.
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

root = Path(__file__).resolve().parents[2]
app = root / 'examples/basic_thread_border_router/components/donglem_backbone'
sdk = Path(sys.argv[1])

def fn(path, signature):
    s = path.read_text()
    start = s.index(signature)
    return s[start:s.index('\n}', start)+2] + '\n'

preamble = r'''
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <deque>
using otInstance = int;
using esp_netif_t = int;
using esp_err_t = int;
using otError = int;
using TickType_t = int;
using BaseType_t = int;
using otChangedFlags = unsigned;
using otStateChangedCallback = void (*)(unsigned, void*);
struct otIp6Prefix {};
enum {ESP_OK, ESP_FAIL, ESP_ERR_INVALID_STATE, OT_ERROR_INVALID_STATE};
#define OT_BORDER_ROUTING_STATE_UNINITIALIZED 0
#define OT_ERROR_NONE 0
#define portMAX_DELAY 99
#define pdTRUE 1
#define ESP_RETURN_ON_FALSE(x, err, ...) do { if (!(x)) return err; } while(0)
#define ESP_LOGE(...)
#define ESP_LOGI(...)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) ((void)(x))
// Owner IDs, not booleans. A queued packet in lwIP must be able to acquire
// the inner lock while the manager owns the outer lock. OT work cannot run.
int current=1, outer, inner, instance;
int *s_openthread_mutex=&outer, *s_openthread_task_mutex=&inner;
int xSemaphoreTakeRecursive(int *m,int) { assert(!*m); *m=current; return pdTRUE; }
void xSemaphoreGiveRecursive(int *m) { assert(*m==current); *m=0; }
#define xSemaphoreGetMutexHolder(m) (*(m))
#define xTaskGetCurrentTaskHandle() current
'''
for sig in ('bool esp_openthread_lock_acquire', 'void esp_openthread_lock_release',
            'bool esp_openthread_task_switching_lock_acquire',
            'void esp_openthread_task_switching_lock_release'):
    preamble += fn(sdk/'components/openthread/src/esp_openthread_lock.c', sig)
preamble += r'''
int eth=1, sta=2, starts, switches, stops, mc_starts, mc_stops, clears, routes;
int *preferred, *s_active, *s_bound, *selected, *tcp_bound, *icmp_bound;
bool s_binding_fault, s_trel_restore_pending, trel=true, dns, routing;
bool forwarding, listener, pcb_live, nat64_up, nat64_initialized, infra_initialized;
int sessions, fault, state_calls, replays;
otStateChangedCallback installed;
void *installed_context;
std::deque<void(*)()> queued;
void ot_owned() { assert(current==1 && outer==1 && inner==1); }
void packet() {
    assert(current==2);
    if (forwarding) assert(pcb_live);
    // Thread transmit can take the task lock, but never the outer lock.
    assert(esp_openthread_task_switching_lock_acquire(99));
    esp_openthread_task_switching_lock_release();
}
void probe() { assert(current==2 && pcb_live); }
int esp_netif_tcpip_exec(int (*f)(void*), void *ctx) {
    assert(outer==1 && !inner && current==1);
    current=2;
    while(!queued.empty()) { auto q=queued.front(); queued.pop_front(); q(); }
    packet(); // Pre-existing lwIP traffic can run before the requested RPC.
    int result=f(ctx);
    packet(); // And traffic can run after it, before the manager resumes.
    current=1;
    return result;
}
int rpc(int (*f)(void*)) {
    ot_owned(); esp_openthread_task_switching_lock_release();
    int err=esp_netif_tcpip_exec(f,nullptr);
    assert(esp_openthread_task_switching_lock_acquire(99)); return err;
}
int *esp_openthread_get_instance() { return &instance; }
int *preferred_backbone() { return preferred; }
bool otTrelIsEnabled(int*) { return trel; }
void otTrelSetEnabled(int*,bool x) { ot_owned(); trel=x; }
void otDnssdUpstreamQuerySetEnabled(int*,bool x) { ot_owned(); dns=x; }
int otBorderRoutingGetState(int*) { ot_owned(); return infra_initialized ? 1 : OT_BORDER_ROUTING_STATE_UNINITIALIZED; }
int otBorderRoutingSetEnabled(int*,bool x) { ot_owned(); if(!infra_initialized) return OT_ERROR_INVALID_STATE; routing=x; return 0; }
int nat64_remove_all_sessions() {
    assert(current==2 && !inner && outer==1 && !routing && !dns && !trel && !nat64_up);
    sessions=0; ++clears; return 0;
}
int esp_border_router_turn_off_nat64_netif() {
    return rpc(+[](void*) -> int { nat64_up=false; return 0; });
}
void esp_openthread_route_table_clear() { rpc(+[](void*) -> int { routes=0; return 0; }); }
void *esp_netif_get_netif_impl(int *n) { return fault==1 ? nullptr : n; }
void esp_openthread_set_backbone_netif(int *n) { ot_owned(); assert(!routing && !forwarding); selected=n; }
int __real_otSetStateChangedCallback(int*,otStateChangedCallback cb,void *ctx) {
    ot_owned(); assert(cb && !installed); installed=cb; installed_context=ctx; return 0;
}
void otRemoveStateChangeCallback(int*,otStateChangedCallback cb,void *ctx) {
    ot_owned(); assert(cb==installed && ctx==installed_context); installed=nullptr;
}
void otBackboneRouterSetMulticastListenerCallback(int*,void*,void*) { ot_owned(); listener=false; }
void esp_openthread_multicast_forwarding_set_enabled(bool x) { ot_owned(); forwarding=x; }
int __wrap_nat64_init();
int __real_nat64_init() {
    // The pinned implementation does not support repeated initialization while up.
    ot_owned(); assert(!nat64_up);
    return rpc(+[](void*) -> int {
        nat64_up=true;
        if(fault==6) return ESP_FAIL; // partial init: netif up before raw allocation failure
        tcp_bound=icmp_bound=selected; return ESP_OK;
    });
}
bool *nat64_netif_get() { return &nat64_up; }
bool netif_is_up(bool *p) { return *p; }
int otBorderRoutingGetNat64Prefix(int*,otIp6Prefix*) { return infra_initialized ? 0 : ESP_FAIL; }
void archive_state(unsigned,void*) {
    ot_owned(); ++state_calls;
    if (infra_initialized && (!nat64_initialized || !nat64_up)) {
        if (!__wrap_nat64_init()) nat64_initialized=true;
    }
    // Model later BBR state changes: can enable forwarding and queue a probe.
    forwarding=true;
    queued.push_back(probe);
}
int __wrap_otSetStateChangedCallback(int*,otStateChangedCallback,void*);
int esp_openthread_multicast_router_init() {
    ot_owned(); ++mc_starts;
    int err=rpc(+[](void*) -> int {
        pcb_live=true;
        if(fault==4) { pcb_live=false; return ESP_FAIL; } // archive freed, pointers dangling
        return ESP_OK;
    });
    if(err) return err;
    listener=true; ++replays; forwarding=true; return 0;
}
void esp_openthread_multicast_router_deinit() {
    ot_owned(); assert(!listener && !installed && !forwarding);
    rpc(+[](void*) -> int { assert(pcb_live); pcb_live=false; ++mc_stops; return 0; });
}
int esp_openthread_infra_if_deinit() { ot_owned(); assert(!routing && !trel); ++stops; return fault==5 ? ESP_FAIL : ESP_OK; }
int esp_openthread_infra_if_init(void *n) {
    ot_owned(); assert(n==selected && !routes); ++switches;
    infra_initialized=true; routing=true; return fault==3 ? ESP_FAIL : ESP_OK;
}
int esp_openthread_border_router_init() {
    ot_owned(); ++starts;
    if(fault==2) return ESP_FAIL; // resolver failed before registration
    assert(!__wrap_otSetStateChangedCallback(&instance,archive_state,nullptr));
    int err=esp_openthread_infra_if_init(selected);
    if(!err) err=esp_openthread_multicast_router_init();
    if(!err) dns=true;
    return err;
}
'''
header=(app/'idf61_binding.h').read_text()
adapter=header[header.index('// One registration'):]
manager=fn(app/'donglem_backbone.c','static void reconcile_backbone')
tests=r'''
void poll_state() {
    assert(esp_openthread_lock_acquire(99));
    if(installed) installed(0,installed_context);
    esp_openthread_lock_release();
}
void move_to(int *n) {
    int old_clears=clears;
    int *old=s_active;
    preferred=n; reconcile_backbone();
    assert(!outer && !inner && !s_binding_fault && s_active==n);
    assert(routing==!!n && trel==!!n && dns==!!n);
    assert(nat64_up==!!n && pcb_live==!!n && listener==!!n);
    assert(!!installed==!!n);
    if(n) { assert(tcp_bound==n && icmp_bound==n); }
    if(n!=old) { assert(!sessions && !routes && clears>old_clears); }
    if(!n) { poll_state(); assert(!forwarding && queued.empty()); }
    if(n) { sessions=3; routes=2; poll_state(); }
}
int main(int argc,char **argv) {
    int fail=argc>1 ? std::atoi(argv[1]) : 0;
    bool first=argc>2;
    move_to(nullptr);
    if(!fail) {
        for(int i=0;i<100;i++) {
            move_to(&eth); move_to(&eth); move_to(nullptr); move_to(&eth);
            move_to(&sta); move_to(&eth);
        }
        assert(starts==1 && replays==mc_starts && mc_starts>300 && mc_stops>=300);
        move_to(nullptr);
        puts("PASS 100 cycles: lwIP context, lock ownership, sessions, raw bindings, routes, multicast lifetime/replay");
    } else {
        if(!first) move_to(&eth);
        fault=fail; preferred=&sta; reconcile_backbone();
        assert(s_binding_fault && !s_active && !routing && !dns && !trel);
        assert(!nat64_up && !sessions && !routes && !listener && !forwarding && !installed);
        int before=starts+switches;
        for(int i=0;i<10;i++) { poll_state(); reconcile_backbone(); }
        assert(!outer && !inner && !forwarding && starts+switches==before && queued.empty());
    }
}
'''
mutations={
    'cold boot treated as fault': ('if (otBorderRoutingGetState(instance) != OT_BORDER_ROUTING_STATE_UNINITIALIZED)', 'if (true)'),
    'missing session cleanup': ('return nat64_remove_all_sessions();','return ESP_OK;'),
    'wrong session context': ('esp_netif_tcpip_exec(clear_nat64_sessions, NULL)','clear_nat64_sessions(NULL)'),
    'task lock held across RPC': ('    esp_openthread_task_switching_lock_release();\n    esp_err_t err = esp_netif_tcpip_exec', '    esp_err_t err = esp_netif_tcpip_exec'),
    'outer lock released': ('    esp_err_t err = esp_netif_tcpip_exec', '    outer = 0;\n    esp_err_t err = esp_netif_tcpip_exec'),
    'NAT64 stays up': ('    esp_border_router_turn_off_nat64_netif();',''),
    'stale routes': ('    esp_openthread_route_table_clear();',''),
    'forwarding left enabled': ('    esp_openthread_multicast_forwarding_set_enabled(false);',''),
    'listener remains attached': ('    otBackboneRouterSetMulticastListenerCallback(instance, NULL, NULL);',''),
    'state callback remains attached': ('        otRemoveStateChangeCallback(instance, s_br_callback, s_br_callback_context);',''),
    'initial failure not contained': ('    ESP_ERROR_CHECK_WITHOUT_ABORT(suspend_infrastructure(instance));',''),
    'NAT64 init error ignored': ('    if (s_nat64_bind_error != ESP_OK) {\n        return s_nat64_bind_error;\n    }',''),
}
with tempfile.TemporaryDirectory() as temp:
    exe=Path(temp)/'binding'
    def build(src):
        sp.run(['c++','-std=c++17','-Wall','-Werror','-fsanitize=undefined',
                '-fno-sanitize-recover=all','-x','c++','-','-o',str(exe)],input=src,text=True,check=True)
    actual=adapter+manager
    build(preamble+actual+tests)
    sp.run([exe],check=True)
    cases=[(str(f),first) for f in (1,2,3,4,5,6) for first in ('','initial')
           if not (f==2 and not first) and not(f==5 and first)]
    for f,first in cases:
        sp.run([exe,f,*([first] if first else [])],check=True)
    print('PASS initial and subsequent binding faults, no restart/retry, later state notifications')
    for name,(old,new) in mutations.items():
        assert old in actual,name
        build(preamble+actual.replace(old,new)+tests)
        failed=False
        for args in ([],['3','initial'],['4'],['6','initial']):
            result=sp.run([exe,*args],stdout=sp.DEVNULL,stderr=sp.PIPE,text=True)
            if result.returncode:
                assert 'Assertion' in result.stderr or 'runtime error:' in result.stderr,result.stderr
                failed=True; break
        assert failed, f'Mutation survived: {name}'
        print('PASS rejected mutation:',name)
