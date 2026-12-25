/*
 * SPDX-FileCopyrightText: 2026 ThreadHive contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * One border router: the real mDNS component plus a MODEL of its TREL user.
 *
 * Two discovery methods are modelled:
 *  - browse: the ESP-IDF 6.1.1 TREL port, which browses _trel._udp and ignores
 *    results that have no IPv6 address or TXT data;
 *  - DNS-SD: OpenThread managing discovery, with separate PTR, SRV, TXT and
 *    AAAA lookups, as on newer ESP-IDF branches.
 * As in OpenThread, stopping TREL clears the peer table.
 */
#include <stdio.h>
#include <string.h>
#include "mdns.h"
#include "mdns_browser.h"
#include "mdns_cache.h"
#include "mdns_pcb.h"
#include "mdns_private.h"
#include "mdns_querier.h"
#include "mdns_responder.h"
#include "mdns_send.h"
#include "mdns_test_clock.h"

extern void (*node_tx)(const uint8_t *, size_t);
void net_receive(uint32_t host, const uint8_t *data, size_t len);
void node_drain(void);
int64_t esp_timer_get_time(void);

static char s_self[16];
static bool s_dnssd;
static bool s_discoverer_running;
static bool s_has_peer;
static bool s_records_complete;

/* Browse method */

static void on_browse_result(mdns_result_t *result)
{
    for (; result; result = result->next) {
        const mdns_ip_addr_t *addr = result->addr;
        while (addr && addr->addr.type != ESP_IPADDR_TYPE_V6) {
            addr = addr->next;
        }
        const char *peer = NULL;
        for (size_t i = 0; i < result->txt_count; i++) {
            if (!strcmp(result->txt[i].key, "xa")) {
                peer = result->txt[i].value;
            }
        }
        if (peer && !strcmp(peer, s_self)) {
            continue;
        }
        s_records_complete = addr && peer && result->port;
        if (!addr || !peer || !s_discoverer_running || !result->ttl) {
            continue;
        }
        s_has_peer = true;
    }
}

/* DNS-SD method */

static char s_instance[64];
static char s_host[64];
static bool s_got_port, s_got_txt, s_got_addr;

static void update_peer(void)
{
    s_records_complete = s_got_port && s_got_txt && s_got_addr;
    s_has_peer = s_has_peer || s_records_complete;
}

static void on_aaaa(mdns_result_t *result, void *ctx)
{
    for (; result; result = result->next) {
        for (const mdns_ip_addr_t *addr = result->addr; addr; addr = addr->next) {
            s_got_addr = s_got_addr || addr->addr.type == ESP_IPADDR_TYPE_V6;
        }
    }
    update_peer();
}

static void on_txt(mdns_result_t *result, void *ctx)
{
    for (; result; result = result->next) {
        s_got_txt = s_got_txt || (result->txt_count && result->txt_ttl);
    }
    update_peer();
}

static void on_srv(mdns_result_t *result, void *ctx)
{
    for (; result; result = result->next) {
        if (!result->hostname || !result->port || !result->srv_ttl) {
            continue;
        }
        s_got_port = true;
        if (!s_host[0]) {
            snprintf(s_host, sizeof(s_host), "%s", result->hostname);
            mdns_browse_record_aaaa_new(s_host, on_aaaa, NULL);
        }
    }
    update_peer();
}

static void on_ptr(mdns_result_t *result, void *ctx)
{
    for (; result; result = result->next) {
        if (!result->instance_name || !strcmp(result->instance_name, s_self) || !result->ttl ||
                !s_discoverer_running || s_instance[0]) {
            continue;
        }
        snprintf(s_instance, sizeof(s_instance), "%s", result->instance_name);
        mdns_browse_record_srv_new(s_instance, "_trel", "_udp", on_srv, NULL);
        mdns_browse_record_txt_new(s_instance, "_trel", "_udp", on_txt, NULL);
    }
}

static void stop_dnssd(void)
{
    mdns_browse_record_ptr_delete("_trel", "_udp", NULL);
    if (s_instance[0]) {
        mdns_browse_record_srv_delete(s_instance, "_trel", "_udp");
        mdns_browse_record_txt_delete(s_instance, "_trel", "_udp");
    }
    if (s_host[0]) {
        mdns_browse_record_aaaa_delete(s_host);
    }
    node_drain();
    s_instance[0] = s_host[0] = 0;
    s_got_port = s_got_txt = s_got_addr = false;
}

/* Interface used by simulate.c */

void node_init(const char *name, bool dnssd, void (*tx)(const uint8_t *, size_t))
{
    snprintf(s_self, sizeof(s_self), "%s", name);
    s_dnssd = dnssd;
    node_tx = tx;
    mdns_priv_responder_init();
    mdns_hostname_set(name);
    node_drain();
}

void node_link(bool up)
{
    if (up) {
        mdns_priv_pcb_enable(0, MDNS_IP_PROTOCOL_V6);
        mdns_priv_browse_send_by_ip_protocol(0, MDNS_IP_PROTOCOL_V6);
    } else {
        mdns_priv_pcb_disable(0, MDNS_IP_PROTOCOL_V6);
    }
}

void node_trel(bool on)
{
    if (on) {
        /* Assume that OpenThread accepts peers before cached results arrive. */
        s_discoverer_running = true;
        if (s_dnssd) {
            mdns_browse_record_ptr_new("_trel", "_udp", NULL, on_ptr, NULL);
        } else {
            mdns_browse_new("_trel", "_udp", on_browse_result);
        }
        node_drain();
        mdns_service_add(NULL, "_trel", "_udp", 12390, NULL, 0);
        mdns_service_txt_item_set("_trel", "_udp", "xa", s_self);
        node_drain();
    } else {
        mdns_service_remove("_trel", "_udp");
        if (s_dnssd) {
            stop_dnssd();
        } else {
            mdns_browse_delete("_trel", "_udp");
            node_drain();
        }
        s_discoverer_running = false;
        s_has_peer = false;
    }
}

void node_receive(uint32_t host, const uint8_t *data, size_t len)
{
    net_receive(host, data, len);
    node_drain();
}

void node_step(int ms)
{
    mdns_test_clock_advance_us(ms * 1000LL);
    mdns_priv_send_packets();
    mdns_priv_query_start_stop();
    node_drain();
    int64_t now = esp_timer_get_time();
    mdns_priv_cache_remove_expired_records(now);
    mdns_priv_cache_refresh_records(now);
    mdns_priv_cache_process_sync();
    mdns_priv_browse_process_retry_due(now);
}

bool node_has_peer(void)
{
    return s_has_peer;
}

/* The records behind the peer are still being refreshed. OpenThread keeps a peer without them. */
bool node_records_complete(void)
{
    return s_records_complete;
}
