/*
 * SPDX-FileCopyrightText: 2026 ThreadHive contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/* mDNS networking layer that hands each sent packet to a callback. IPv6, one interface. */
#include <string.h>
#include "mdns_mem_caps.h"
#include "mdns_netif.h"
#include "mdns_networking.h"
#include "mdns_service.h"

struct pbuf {
    void *payload;
    size_t len;
};

static bool s_ready[MDNS_MAX_INTERFACES][MDNS_IP_PROTOCOL_MAX];
void (*node_tx)(const uint8_t *, size_t);

bool mdns_priv_if_ready(mdns_if_t netif, mdns_ip_protocol_t protocol)
{
    return s_ready[netif][protocol];
}

esp_err_t mdns_priv_if_init(mdns_if_t netif, mdns_ip_protocol_t protocol)
{
    s_ready[netif][protocol] = true;
    return ESP_OK;
}

esp_err_t mdns_priv_if_deinit(mdns_if_t netif, mdns_ip_protocol_t protocol)
{
    s_ready[netif][protocol] = false;
    return ESP_OK;
}

size_t mdns_priv_if_write(mdns_if_t netif, mdns_ip_protocol_t protocol, const esp_ip_addr_t *ip, uint16_t port,
                          uint8_t *data, size_t len)
{
    if (s_ready[netif][protocol] && node_tx) {
        node_tx(data, len);
    }
    return len;
}

void *mdns_priv_get_packet_data(mdns_rx_packet_t *packet)
{
    return packet->pb->payload;
}

size_t mdns_priv_get_packet_len(mdns_rx_packet_t *packet)
{
    return packet->pb->len;
}

void mdns_priv_packet_free(mdns_rx_packet_t *packet)
{
    mdns_mem_free(packet->pb->payload);
    mdns_mem_free(packet->pb);
    mdns_mem_free(packet);
}

/* Queue a multicast packet from the link-local address fe80::<host>. */
void net_receive(uint32_t host, const uint8_t *data, size_t len)
{
    mdns_rx_packet_t *packet = mdns_mem_calloc(1, sizeof(*packet));
    struct pbuf *pb = mdns_mem_calloc(1, sizeof(*pb));
    uint8_t *copy = mdns_mem_malloc(len);
    memcpy(copy, data, len);
    pb->payload = copy;
    pb->len = len;
    packet->pb = pb;
    packet->src_port = 5353;
    packet->src.type = ESP_IPADDR_TYPE_V6;
    packet->src.u_addr.ip6.addr[0] = 0x80fe;
    packet->src.u_addr.ip6.addr[3] = host;
    packet->dest.type = ESP_IPADDR_TYPE_V6;
    packet->multicast = 1;
    packet->ip_protocol = MDNS_IP_PROTOCOL_V6;

    mdns_action_t *action = mdns_mem_malloc(sizeof(*action));
    action->type = ACTION_RX_HANDLE;
    action->data.rx_handle.packet = packet;
    mdns_priv_queue_action(action);
}
