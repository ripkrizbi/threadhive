"""Exercise actual startup/containment code with failures at each boundary."""
from pathlib import Path
import subprocess as sp
import tempfile
import resource

# Negative controls intentionally abort. Do not leave core files in the tree.
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

root=Path(__file__).resolve().parents[2]
base=root/'examples/basic_thread_border_router/components'
s=(base/'donglem_backbone/donglem_backbone.c').read_text()
def extract(signature):
    start=s.index(signature)
    return s[start:s.index('\n}',start)+2]+'\n'
code=r'''
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstdint>
using esp_err_t=int;
using esp_netif_t=int;
using esp_event_base_t=int;
struct esp_eth_mac_t { int (*stop)(esp_eth_mac_t*); };
using esp_eth_handle_t=int*;
using esp_eth_netif_glue_handle_t=int*;
enum {ESP_OK,ESP_FAIL,ESP_ERR_INVALID_STATE,ESP_ERR_NO_MEM,ETH_EVENT,ETHERNET_EVENT_STOP,ETHERNET_EVENT_CONNECTED,ETHERNET_EVENT_START,ESP_EVENT_ANY_ID};
#define ESP_RETURN_ON_ERROR(x,...) do { int e=(x); if(e) return e; } while(0)
#define ESP_RETURN_ON_FALSE(x,e,...) do { if(!(x)) return e; } while(0)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) ((void)(x))
#define ESP_LOGE(...)
#define EXAMPLE_NETIF_DESC_ETH "eth"
#define ESP_NETIF_NETSTACK_DEFAULT_ETH nullptr
struct esp_netif_inherent_config_t {const char *if_desc; int route_prio; int flags;};
struct esp_netif_config_t { esp_netif_inherent_config_t *base; void *stack; };
#define ESP_NETIF_INHERENT_DEFAULT_ETH() {nullptr,0,1}
int step, fail, handle, physical, br, glue, stop_calls, drop_calls, event_stops, bridge_stops, notifications;
int s_task=1;
void xTaskNotifyGive(int) { ++notifications; }
bool bridge, prepared, mac_running, timer, start_event, rx_dropped;
void (*last_handler)(void*,int,int,void*);
int boundary() { return ++step==fail ? ESP_FAIL : ESP_OK; }
int ethernet_init_all(int ***h,uint8_t *count) {
    int err=boundary(); if(err) return err;
    *count=1; *h=(int**)malloc(sizeof(int*)); **h=&handle; return 0;
}
int ethernet_deinit_all(int **h) { free(h); return 0; }
bool donglem_bridge_should_start() { return bridge; }
esp_netif_t *esp_netif_new(void*) { return boundary() ? nullptr : &physical; }
int *esp_eth_new_netif_glue(int*) { return boundary() ? nullptr : &glue; }
int esp_netif_attach(int*,int*) { return boundary(); }
int donglem_bridge_prepare(int*,int*) { prepared=true; return boundary(); }
int *donglem_bridge_get_netif() { return &br; }
int esp_netif_create_ip6_linklocal(void*) { return 0; }
int esp_event_handler_register(int,int event,void (*f)(void*,int,int,void*),void*) {
    int err=boundary(); if(!err && event==ESP_EVENT_ANY_ID) last_handler=f; return err;
}
int configure_ethernet_ipv4(int*) { return boundary(); }
int esp_eth_start(int*) {
    // Pin sets the FSM before negotiation and may queue START before failure.
    start_event=true; mac_running=true;
    int err=boundary(); timer=!err; return err;
}
int esp_eth_stop(int*) { ++stop_calls; if(!timer) return ESP_FAIL; timer=false; mac_running=false; return 0; }
int stop_mac(esp_eth_mac_t*) { mac_running=false; return 0; }
esp_eth_mac_t mac={stop_mac};
int esp_eth_get_mac_instance(int*,esp_eth_mac_t **m) { *m=&mac; return 0; }
int esp_eth_update_input_path(int*,int (*f)(int*,uint8_t*,uint32_t,void*),void*) {
    ++drop_calls; rx_dropped=true;
    return f(&handle,(uint8_t*)malloc(16),16,nullptr);
}
void esp_netif_action_disconnected(int*,int,int,void*) { ++event_stops; }
void donglem_bridge_quiesce() { ++bridge_stops; prepared=false; }
static bool s_eth_start_attempted, s_eth_start_fault;
static esp_eth_handle_t s_eth_handle;
static esp_netif_t *s_eth_netif;
'''
for name in ['static esp_err_t discard_ethernet_rx','static void contain_ethernet_event','static void link_local',
             'static esp_err_t ethernet_start_once','esp_err_t donglem_ethernet_start']:
    code+=extract(name)
code+=r'''
int main(int argc,char **argv) {
    fail=std::atoi(argv[1]); bridge=argc>2;
    int err=donglem_ethernet_start();
    if(fail>0 && fail<=step) {
        assert(err && s_eth_start_fault && !mac_running && !prepared && notifications==1);
        if(s_eth_handle) assert(rx_dropped && stop_calls==1 && drop_calls==1);
        if(last_handler) {
            int before=event_stops;
            last_handler(nullptr,ETH_EVENT,ETHERNET_EVENT_CONNECTED,nullptr);
            assert(event_stops>before); // queued glue event cannot reactivate it
        }
    } else assert(!err && !s_eth_start_fault && mac_running);
    int before=step;
    assert(donglem_ethernet_start()==ESP_ERR_INVALID_STATE && step==before);
}
'''
with tempfile.TemporaryDirectory() as temp:
    exe=Path(temp)/'ethernet'
    def build(src):
        sp.run(['c++','-std=c++20','-Wall','-Werror','-fsanitize=address,undefined',
                '-x','c++','-','-o',exe],input=src,text=True,check=True)
    build(code)
    for mode in ([],['bridge']):
        for fail in range(9): sp.run([exe,str(fail),*mode],check=True)
    print('PASS Ethernet/bridge failures at every startup boundary, queued events, partial-start MAC stop, RX discard, no retry')
    for name,old,new in [
        ('missing worker notification','xTaskNotifyGive(s_task);',''),
        ('missing MAC stop','ESP_ERROR_CHECK_WITHOUT_ABORT(mac->stop(mac));',''),
        ('missing fault latch','s_eth_start_fault = true;',''),
        ('missing RX containment','ESP_ERROR_CHECK_WITHOUT_ABORT(esp_eth_update_input_path(s_eth_handle, discard_ethernet_rx, NULL));','(void)discard_ethernet_rx;'),
        ('repeat initialization','if (s_eth_start_attempted) {','if (false) {'),
    ]:
        assert old in code
        build(code.replace(old,new))
        result=sp.run([exe,'8'],stderr=sp.PIPE,stdout=sp.DEVNULL,text=True)
        assert result.returncode and ('Assertion' in result.stderr or 'AddressSanitizer' in result.stderr),name
        print('PASS rejected mutation:',name)
# Launcher must continue into the existing STA path; partial AP preparation owns
# Wi-Fi even when is_active() is false, so it must not be initialized twice.
launcher=(root/'examples/common/thread_border_router/src/border_router_launch.c').read_text()
assert 'ESP_ERROR_CHECK_WITHOUT_ABORT(donglem_ethernet_start());' in launcher
assert 'if (!donglem_bridge_should_start())' in launcher
assert 'WIFI_EVENT_STA_DISCONNECTED' in s and 'esp_wifi_sta_get_ap_info(&ap) == ESP_OK && netif_has_ipv4(wifi)' in s
print('PASS launcher continuation/AP ownership and immediate STA association guard')

# Exercise actual preference/event code with a stale IPv4 lease after STA loss.
network = r'''
#include <cassert>
#include <cstddef>
#define CONFIG_EXAMPLE_CONNECT_ETHERNET 1
#define CONFIG_EXAMPLE_CONNECT_WIFI 1
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define ESP_OK 0
#define EXAMPLE_NETIF_DESC_STA 1
using esp_netif_t=int;
using esp_event_base_t=int;
using int32_t=int;
struct wifi_ap_record_t {};
enum {ETH_EVENT, IP_EVENT, WIFI_EVENT, ETHERNET_EVENT_CONNECTED, ETHERNET_EVENT_STOP,
ETHERNET_EVENT_DISCONNECTED, IP_EVENT_ETH_GOT_IP, IP_EVENT_ETH_LOST_IP,
IP_EVENT_STA_GOT_IP, IP_EVENT_STA_LOST_IP, WIFI_EVENT_STA_DISCONNECTED, WIFI_EVENT_STA_STOP};
int eth, sta, worker, notifications;
int *s_task=&worker;
bool s_eth_link_up, s_eth_start_fault, associated=true, eth_ip=true, sta_ip=true;
int *ethernet_backbone_netif() { return &eth; }
int *get_example_netif_from_desc(int) { return &sta; }
bool netif_has_ipv4(int *n) { return n==&eth ? eth_ip : sta_ip; }
int esp_wifi_sta_get_ap_info(wifi_ap_record_t*) { return associated ? 0 : 1; }
void xTaskNotifyGive(int*) { ++notifications; }
'''
network += extract('static esp_netif_t *preferred_backbone')
network += extract('static void network_event_handler')
network += r'''
int main() {
    network_event_handler(nullptr,ETH_EVENT,ETHERNET_EVENT_CONNECTED,nullptr);
    assert(preferred_backbone()==&eth);
    s_eth_start_fault=true;
    assert(preferred_backbone()==&sta);
    s_eth_start_fault=false;
    network_event_handler(nullptr,ETH_EVENT,ETHERNET_EVENT_DISCONNECTED,nullptr);
    assert(preferred_backbone()==&sta);
    associated=false; // driver association gone, lease still cached for 120s
    int before=notifications;
    network_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,nullptr);
    assert(notifications==before+1 && !preferred_backbone() && sta_ip);
    before=notifications;
    network_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_STOP,nullptr);
    assert(notifications==before+1 && !preferred_backbone());
    associated=true;
    network_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,nullptr);
    assert(preferred_backbone()==&sta);
}
'''
with tempfile.TemporaryDirectory() as temp:
    exe=Path(temp)/'network'
    def build(src):
        sp.run(['c++','-std=c++17','-Wall','-Werror','-x','c++','-','-o',exe],input=src,text=True,check=True)
    build(network)
    sp.run([exe],check=True)
    print('PASS STA disconnect/stop notification, stale lease rejection, recovery, failed Ethernet excluded')
    for name,old,new in [
        ('stale STA lease selected','esp_wifi_sta_get_ap_info(&ap) == ESP_OK && netif_has_ipv4(wifi)', '(void)ap, netif_has_ipv4(wifi)'),
        ('STA disconnect ignored','event_base == WIFI_EVENT &&', 'false &&'),
        ('failed Ethernet selected','!s_eth_start_fault && s_eth_link_up', 's_eth_link_up'),
    ]:
        build(network.replace(old,new))
        result=sp.run([exe],stderr=sp.PIPE,text=True)
        assert result.returncode and 'Assertion' in result.stderr,name
        print('PASS rejected mutation:',name)
