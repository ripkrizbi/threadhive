from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser(description="Host sanitizer regression for the local lwIP netif ABI lifecycle patch")
parser.add_argument("idf_path", type=Path, help="Patched ESP-IDF checkout")
args = parser.parse_args()
s = (args.idf_path / "components/lwip/lwip/src/core/netif.c").read_text()
def function(start):
 a=s.index(start); b=s.index('{',a); depth=1; end=b+1
 while depth:
  depth+=(s[end]=='{')-(s[end]=='}');end+=1
 return s[a:end]
a=s.index('struct netif_esp_br_clients {');b=s.index('#endif /* LWIP_ESP_BR_NETIF_ABI_COMPAT */',a)
code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t u8_t;
typedef int err_t;
#define ERR_MEM -1
#define ERR_OK 0
#define LWIP_NETIF_CLIENT_DATA_INDEX_MAX 4
#define LWIP_NUM_NETIF_CLIENT_DATA 2
#define LWIP_ESP_BR_NETIF_ABI_COMPAT 1
#define SYS_ARCH_DECL_PROTECT(x) int x
#define SYS_ARCH_PROTECT(x) ((x)=1)
#define SYS_ARCH_UNPROTECT(x) assert(x)
#define LWIP_ASSERT(msg,x) assert(x)
#define LWIP_ASSERT_CORE_LOCKED() ((void)0)
#define LWIP_ERROR(msg,x,action) do { if(!(x)) { action; } } while(0)
#define LWIP_DEBUGF(a,b) ((void)0)
#define NETIF_SET_CHECKSUM_CTRL(a,b) ((void)0)
#define NETIF_RESET_HINTS(a) ((void)0)
#define netif_get_client_data(n,id) (*netif_esp_br_client_data(n,id))
#define netif_set_client_data(n,id,d) (netif_get_client_data(n,id)=(d))
struct netif;
typedef err_t (*netif_init_fn)(struct netif *);
typedef err_t (*netif_input_fn)(void *,struct netif *);
struct netif { struct netif *next; void *client_data[4]; unsigned char sentinel[64]; void *state; netif_input_fn input; unsigned mtu,flags; u8_t num; char name[2]; };
static struct netif *netif_list, *netif_default;
static u8_t netif_num;
#define NETIF_FOREACH(n) for(n=netif_list;n!=NULL;n=n->next)
#define netif_is_up(n) ((n)->flags & 1)
#define netif_set_down(n) ((n)->flags &= ~1U)
#define netif_set_default(n) (netif_default=(n))
#define mib2_remove_ip4(n) ((void)0)
#define mib2_netif_removed(n) ((void)0)
#define mib2_netif_added(n) ((void)0)
#define LWIP_NSC_NETIF_ADDED 1
#define LWIP_NSC_NETIF_REMOVED 2
static void event(struct netif *,int);
#define netif_invoke_ext_callback(n,r,a) event(n,r)
static int allocations, fail_alloc, init_calls, fail_init, removed;
static void *mem_calloc(size_t n,size_t z) { if(fail_alloc) return NULL; void *p=calloc(n,z); if(p) allocations++; return p; }
static void mem_free(void *p) { assert(p); allocations--; free(p); }
'''+s[a:b]+'\n'+function('struct netif *\nnetif_add(struct netif *netif,')+'\n'+function('struct netif *\nnetif_add_noaddr(')+'\n'+function('void\nnetif_remove(struct netif *netif)')+r'''
static int listed(struct netif *n) { struct netif *p; NETIF_FOREACH(p) if(p==n) return 1; return 0; }
static void event(struct netif *n,int reason) {
 /* Removal callbacks must still have access before unlink/release. */
 if(reason==LWIP_NSC_NETIF_REMOVED && listed(n)) { assert(netif_get_client_data(n,5)==n); removed++; }
}
static err_t init(struct netif *n) {
 assert(!listed(n)); init_calls++;
 for(int i=0;i<6;i++) { assert(netif_get_client_data(n,i)==NULL); netif_set_client_data(n,i,n); }
 for(int i=0;i<6;i++) assert(netif_get_client_data(n,i)==n);
 return fail_init ? ERR_MEM : ERR_OK;
}
int main(void) {
 struct { unsigned char pre[32]; struct netif n; unsigned char post[32]; } guard;
 memset(&guard,0xa5,sizeof guard); memset(&guard.n,0,sizeof guard.n); memset(guard.n.sentinel,0xa5,sizeof guard.n.sentinel);
 struct netif *a=&guard.n,b={0},c={0};
 /* Exact boot failure: explicit construction and ID4 write before add. */
 assert(netif_esp_br_clients_prepare(a)==ERR_OK);
 netif_set_client_data(a,4,&guard);
 assert(netif_esp_br_clients_prepare(a)==ERR_OK && allocations==1);
 assert(netif_get_client_data(a,4)==&guard);
 assert(netif_add_noaddr(a,NULL,init,NULL)==a); assert(allocations==1);
 assert(netif_add_noaddr(&b,NULL,init,NULL)==&b); assert(allocations==2);
 for(int i=0;i<6;i++) { assert(netif_get_client_data(a,i)==a); assert(netif_get_client_data(&b,i)==&b); }
 for(unsigned i=0;i<sizeof guard.pre;i++) assert(guard.pre[i]==0xa5 && guard.post[i]==0xa5);
 for(unsigned i=0;i<sizeof a->sentinel;i++) assert(a->sentinel[i]==0xa5);
 for(int i=0;i<4;i++) assert(&netif_get_client_data(a,i)==&a->client_data[i]);
 netif_remove(a); assert(allocations==1 && !listed(a) && removed==1);
 netif_esp_br_clients_release(a); assert(allocations==1); /* destroy: no double free */
 assert(netif_add_noaddr(a,NULL,init,NULL)==a); /* all six zero inside callback */
 int calls=init_calls;
 fail_alloc=1; assert(netif_add_noaddr(&c,NULL,init,NULL)==NULL); assert(init_calls==calls && allocations==2 && !listed(&c));
 assert(netif_esp_br_clients_prepare(&c)==ERR_MEM); assert(allocations==2);
 fail_alloc=0; fail_init=1;
 assert(netif_add_noaddr(&c,NULL,init,NULL)==NULL); assert(allocations==2 && !listed(&c));
 assert(netif_esp_br_clients_prepare(&c)==ERR_OK); netif_set_client_data(&c,4,&guard);
 assert(netif_add_noaddr(&c,NULL,init,NULL)==NULL); assert(allocations==2 && !listed(&c));
 fail_init=0;
 assert(netif_esp_br_clients_prepare(&c)==ERR_OK); netif_set_client_data(&c,4,&guard);
 netif_remove(&c); /* ESP-NETIF destruction before addition: not on list */
 netif_esp_br_clients_release(&c); assert(allocations==2);
 netif_remove(a); netif_remove(&b);
 netif_esp_br_clients_release(a); netif_esp_br_clients_release(&b);
 assert(allocations==0 && netif_esp_br_clients_head==NULL && netif_list==NULL);
 puts("PASS: actual netif_add/noaddr/remove, construction-before-add, init callback IDs 0..5, isolation, allocation failure, init failure both lifecycles, remove callbacks, destroy-before-add, re-add zeroing, no double release, canaries");
}
'''
# Compile the actual lifecycle functions; unrelated IP/driver machinery is
# disabled/stubbed above. This does not validate target threading or traffic.
with tempfile.TemporaryDirectory(prefix="donglem-netif-test-") as directory:
    source = Path(directory) / "test.c"
    executable = Path(directory) / "test"
    source.write_text(code)
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-g", str(source),
                    "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
