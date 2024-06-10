// SPDX-License-Identifier: GPL-3.0-only
#include <stddef.h>
#include <stdlib.h>

#include <esp_log.h>

#include <lwip/icmp.h>
#include <lwip/inet_chksum.h>
#include <lwip/ip_addr.h>
#include <lwip/raw.h>

#include "defs.h"
#include "device.h"
#include "net.h"

void net_iface_start(struct device_iface *i);
void net_iface_cmd(struct device_iface *i, uint8_t cmd, uint8_t *data);
void net_iface_stop(struct device_iface *i);

ip_addr_t *net_ip2lwip(struct net_ip *ip);

uint8_t net_open(struct net_iface *net, struct net_ip *ip, uint8_t socket, uint8_t type);
uint8_t net_send(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out);
uint8_t net_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out);
void    net_poll(struct net_iface *net, uint8_t *sockets_out);

uint8_t net_raw_recv_fn(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *addr)
{
    struct net_socket   *s = (struct net_socket *)arg;
    struct icmp_echo_hdr iecho;

    memcpy(&iecho, p->payload + 20, sizeof(struct icmp_echo_hdr));
    //LOG(net, "type %u, code %u, chksum %u, id %u, seqno %u", (unsigned)iecho.type, (unsigned)iecho.code, (unsigned)iecho.chksum, (unsigned)iecho.id, (unsigned)iecho.seqno);

    s->pb = p;
    return 1;
}

struct device_iface *net_init()
{
    struct net_iface *net_iface = malloc(sizeof(struct net_iface));
    if (net_iface == NULL)
        return NULL;

    *net_iface = (struct net_iface) {
        .d = (struct device_iface) {
            .start = net_iface_start,
            .cmd = net_iface_cmd,
            .stop = net_iface_stop,
            .cmd_start = NET_CMD_START,
            .cmd_end = NET_CMD_END }
    };
    net_iface->s[0].type = SOCK_INVALID;
    net_iface->s[0].pb = NULL;
    net_iface->s[1].type = SOCK_INVALID;
    net_iface->s[1].pb = NULL;
    net_iface->s[2].type = SOCK_INVALID;
    net_iface->s[2].pb = NULL;
    net_iface->s[3].type = SOCK_INVALID;
    net_iface->s[3].pb = NULL;

    return (struct device_iface *)net_iface;
}

void net_iface_start(struct device_iface *i)
{
}

void net_iface_cmd(struct device_iface *di, uint8_t cmd, uint8_t *data)
{
    struct net_iface *net = (struct net_iface *)di;
    switch (cmd) {
    case NET_CMD_OPEN: {
        struct net_open_args args;
        memcpy(&args, data + 4, sizeof(struct net_open_args));

        data[0] = 1;
        data[1] = net_open(net, &args.addr, args.socket, args.type);
    } break;
    case NET_CMD_SEND: {
        struct net_send_args args;
        memcpy(&args, data + 4, sizeof(struct net_send_args));

        data[0] = 3;
        data[1] = net_send(net, args.socket, data + 4 + sizeof(struct net_send_args) + 1, args.size, (uint16_t *)(data + 2));
    } break;
    case NET_CMD_RECV: {
        struct net_recv_args args;
        memcpy(&args, data + 4, sizeof(struct net_recv_args));

        data[0] = 3;
        data[1] = net_recv(net, args.socket, data + 4, args.size, (uint16_t *)(data + 2));
    } break;
    case NET_CMD_POLL:
        data[0] = 4;
        net_poll(net, data + 1);
        break;
    default:
        data[0] = 0;
        break;
    }
}

void net_iface_stop(struct device_iface *i)
{
    struct net_iface *net = (struct net_iface *)i;

    for (int i = 0; i < 4; i++) {
        struct net_socket *s = &net->s[i];
        switch (s->type) {
        case SOCK_RAW:
            raw_remove(s->raw_pcb);
            break;
        default:
            break;
        }
    }
}

ip_addr_t *net_ip2lwip(struct net_ip *ip)
{
    static ip_addr_t lwip_ip;
    memcpy(&lwip_ip.u_addr, ip->data, 16);
    lwip_ip.type = (ip->type == IP_V4) ? 0 : 6;
    return &lwip_ip;
}

uint8_t net_open(struct net_iface *net, struct net_ip *ip, uint8_t socket, uint8_t type)
{
    struct net_socket *s;
    //LOG(net, "net_open(%s, %u, %u)", ipaddr_ntoa(net_ip2lwip(ip)), (unsigned)socket, (unsigned)type);
    switch (type) {
    case SOCK_RAW:
        s = &net->s[socket];
        s->type = type;
        s->ip = *ip;
        s->raw_pcb = raw_new(IP_PROTO_ICMP);
        if (s->raw_pcb == NULL)
            return 1;

        raw_recv(s->raw_pcb, net_raw_recv_fn, s);
        break;
    default:
        return 1;
    }

    return 0;
}

uint8_t net_send(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out)
{
    struct net_socket *s = &net->s[socket];
    struct pbuf       *pb;

    //LOG(net, "net_send(%u, %u)", (unsigned)socket, (unsigned)size);
    //ESP_DRAM_LOGE("net", "%u", (unsigned)data[6]);
    //ESP_LOG_BUFFER_HEXDUMP("net", data, size, ESP_LOG_ERROR);

    switch (s->type) {
    case SOCK_RAW:
        pb = pbuf_alloc(PBUF_IP, size, PBUF_RAM);
        memcpy(pb->payload, data, size);
        raw_sendto(s->raw_pcb, pb, net_ip2lwip(&s->ip));
        *size_out = size;
        return 0;
    default:
        break;
    }

    return 1;
}

uint8_t net_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out)
{
    struct net_socket *s = &net->s[socket];
    //LOG(net, "net_recv(%u, %u)", (unsigned)socket, (unsigned)size);

    switch (s->type) {
    case SOCK_RAW:
        if (s->pb == NULL) {
            return 1;
        }
        memcpy(data, s->pb->payload, size);
        pbuf_free(s->pb);
        s->pb = NULL;

        *size_out = size;
        return 0;
    default:
        break;
    }

    return 1;
}

void net_poll(struct net_iface *net, uint8_t *sockets_out)
{
    //LOG(net, "net_poll()");

    for (int i = 0; i < 4; i++) {
        struct net_socket *s = &net->s[i];
        switch (s->type) {
        case SOCK_RAW:
            if (s->pb == NULL) {
                sockets_out[i] = 0;
            } else {
                sockets_out[i] = 1;
            }
            break;
        default:
            break;
        }
    }
}
