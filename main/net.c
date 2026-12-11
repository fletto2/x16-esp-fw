// SPDX-License-Identifier: GPL-3.0-only
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <driver/spi_slave_hd.h>
#include <driver/uart.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

#include <lwip/dns.h>
#include <lwip/icmp.h>
#include <lwip/inet_chksum.h>
#include <lwip/ip_addr.h>
#include <lwip/raw.h>
#include <lwip/tcp.h>
#include <lwip/tcpip.h>
#include <lwip/udp.h>
#include <sys/param.h>

#include "defs.h"
#include "config.h"
#include "device.h"
#include "net.h"
// shared with X16 programs
#include "../x16/net/net_caps.h"
#include "serial.h"

static struct net_socket *s_sockets;

void net_iface_start(struct device_iface *i);
void net_iface_cmd(struct device_iface *i, uint8_t cmd, uint8_t *data);
void net_iface_stop(struct device_iface *i);

ip_addr_t     *net_ip2lwip(struct net_ip *ip);
struct net_ip *net_lwip2ip(ip_addr_t *ip);

uint8_t net_open(struct net_iface *net, struct net_ip *ip, uint8_t socket, uint8_t type, uint8_t arg0, uint8_t arg1);
uint8_t net_close(struct net_iface *net, uint8_t socket);
uint8_t net_send(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out);
uint8_t net_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out);
uint8_t net_gethostbyname(struct net_iface *net, uint8_t *data, struct net_ip *ip_out);

uint8_t net_sock_dbg_send(uint8_t *data, uint16_t size);
uint8_t net_sock_serial_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t len, uint16_t *size_out);

void net_sock_add_pbuf(struct net_socket *s, struct pbuf *pb);
void net_sock_update_status(struct net_socket *s);
void net_serial_did_receive();

err_t net_tcp_recv_fn(void *arg, struct tcp_pcb *pcb, struct pbuf *pb, err_t err);
void  net_tcp_err_fn(void *arg, err_t err);
void  net_tcp_free_pcb(struct net_socket *s);
err_t net_tcp_sent_fn(void *arg, struct tcp_pcb *pcb, uint16_t len);

void    net_udp_recv_fn(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, uint16_t port);
uint8_t net_sock_udp_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t len, uint16_t *size_out);

void net_dns_found_cb(const char *name, const ip_addr_t *ip, void *arg);

void net_sock_add_pbuf(struct net_socket *s, struct pbuf *pb)
{
    struct net_buf *buf = malloc(sizeof(struct net_buf));
    if (buf == NULL) {
        LOG(net, "failed to allocate net_buf");
        return;
    }

    buf->data = malloc(pb->tot_len);
    buf->len = pb->tot_len;
    buf->pos = 0;
    buf->next = NULL;
    if (buf->data == NULL) {
        LOG(net, "failed to allocate net_buf->data");
        free(buf);
        return;
    }

    // pb can be a chain
    pbuf_copy_partial(pb, buf->data, pb->tot_len, 0);

    xSemaphoreTake(s->socklock, portMAX_DELAY);
    if (s->btail != NULL)
        s->btail->next = buf;
    s->btail = buf;

    if (s->bhead == NULL)
        s->bhead = buf;

    s->status |= SOCK_STAT_HAS_DATA;
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);
}

void net_sock_update_status(struct net_socket *s)
{
    spi_slave_hd_write_buffer(SPI2_HOST, 10 + s->id, &s->status, 1);
}

uint8_t net_raw_recv_fn(void *arg, struct raw_pcb *pcb, struct pbuf *pb, const ip_addr_t *addr)
{
    struct net_socket *s = (struct net_socket *)arg;

    net_sock_add_pbuf(s, pb);
    pbuf_free(pb);

    return 1;
}

err_t net_tcp_connected_fn(void *arg, struct tcp_pcb *pcb, err_t err)
{
    struct net_socket *s = (struct net_socket *)arg;

    // closed meanwhile, see net_tcp_free_pcb()
    if (s == NULL)
        return ERR_OK;

    xSemaphoreTake(s->socklock, portMAX_DELAY);
    s->status |= SOCK_STAT_CONNECTED;
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);

    return ERR_OK;
}

err_t net_tcp_recv_fn(void *arg, struct tcp_pcb *pcb, struct pbuf *pb, err_t err)
{
    static uint16_t    num_bytes = 0;
    struct net_socket *s = (struct net_socket *)arg;

    // the socket was closed while the connection was still shutting down
    if (s == NULL) {
        if (pb != NULL) {
            tcp_recved(pcb, pb->tot_len);
            pbuf_free(pb);
        }
        return ERR_OK;
    }

    if (pb == NULL) {
        // The peer closed its side (FIN). We can still send until
        // the socket is closed, so the pcb stays.
        xSemaphoreTake(s->socklock, portMAX_DELAY);
        s->status &= ~SOCK_STAT_CONNECTED;
        s->status |= SOCK_STAT_PEER_CLOSED;
        net_sock_update_status(s);
        xSemaphoreGive(s->socklock);
        return ERR_OK;
    }

    net_sock_add_pbuf(s, pb);
    tcp_recved(pcb, pb->tot_len);
    num_bytes += pb->tot_len;

    LOG_IF(net, "tcp_recv %u bytes", (unsigned)num_bytes);
    pbuf_free(pb);

    return ERR_OK;
}

void net_tcp_err_fn(void *arg, err_t err)
{
    struct net_socket *s = (struct net_socket *)arg;

    if (s == NULL)
        return;

    // If this function is called, the socket was automatically
    // disconnected, and lwIP has already freed the pcb
    xSemaphoreTake(s->socklock, portMAX_DELAY);
    s->tcp_pcb = NULL;
    s->status &= ~SOCK_STAT_CONNECTED;
    // the code in bits 5-7 is only valid with this bit: ABRT is code 0
    s->status |= SOCK_STAT_ERROR;
    switch (err) {
    case ERR_ABRT:
        s->status |= SOCK_ERR_ABRT;
        break;
    case ERR_RST:
        s->status |= SOCK_ERR_RST;
        break;
    case ERR_CLSD:
        s->status |= SOCK_ERR_CLSD;
        break;
    default:
        s->status |= SOCK_ERR_OTHER;
        break;
    }
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);
    LOG(net, "tcp_err %d", (int)err);
}

err_t net_tcp_sent_fn(void *arg, struct tcp_pcb *pcb, uint16_t len)
{
    LOG_IF(net, "tcp_sent %u", (unsigned)len);
    return ERR_OK;
}

uint16_t net_caps(void)
{
    uint16_t caps = NET_CAP_SET1 | NET_CAP_SET2;
#ifdef CONFIG_X_VERA_SD
    caps |= NET_CAP_VERA_SD;
#endif
    return caps;
}

extern const uint8_t net_bin_start[] asm("_binary_net_bin_start");
extern const uint8_t net_bin_end[] asm("_binary_net_bin_end");

const uint8_t *net_bin_image(size_t *len)
{
    // a copy with this firmware's capability word, made once and kept
    static uint8_t *s_img;
    size_t          n = net_bin_end - net_bin_start;
    uint16_t        off = NET_CAPS_ADDR - 0xA000;

    *len = n;
    if (s_img == NULL && n >= off + 2u) {
        uint8_t *img = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
        if (img == NULL)
            return net_bin_start;
        memcpy(img, net_bin_start, n);
        img[off] = net_caps() & 0xFF;
        img[off + 1] = net_caps() >> 8;
        s_img = img;
    }
    return s_img != NULL ? s_img : net_bin_start;
}

struct device_iface *net_init()
{
    ip_addr_t         dns_ip;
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
    memset(net_iface->s, 0, sizeof(struct net_socket) * 4);
    net_iface->s[0].id = 0;
    net_iface->s[0].type = NET_SOCK_INVALID;
    net_iface->s[0].socklock = xSemaphoreCreateMutex();
    net_iface->s[1].id = 1;
    net_iface->s[1].type = NET_SOCK_INVALID;
    net_iface->s[1].socklock = xSemaphoreCreateMutex();
    net_iface->s[2].id = 2;
    net_iface->s[2].type = NET_SOCK_INVALID;
    net_iface->s[2].socklock = xSemaphoreCreateMutex();
    net_iface->s[3].id = 3;
    net_iface->s[3].type = NET_SOCK_INVALID;
    net_iface->s[3].socklock = xSemaphoreCreateMutex();

    s_sockets = net_iface->s;

    LOCK_TCPIP_CORE();
    dns_init();
    ipaddr_aton("1.1.1.1", &dns_ip);
    dns_setserver(0, &dns_ip);
    UNLOCK_TCPIP_CORE();

    return (struct device_iface *)net_iface;
}

void net_iface_start(struct device_iface *i)
{
}

#define NSOCKETS (sizeof(((struct net_iface *)0)->s) / sizeof(struct net_socket))

void net_iface_cmd(struct device_iface *di, uint8_t cmd, uint8_t *data)
{
    struct net_iface *net = (struct net_iface *)di;

    // all of these index net->s with the socket arg
    if (cmd == NET_CMD_OPEN || cmd == NET_CMD_CLOSE || cmd == NET_CMD_SEND || cmd == NET_CMD_RECV) {
        size_t off;
        switch (cmd) {
        case NET_CMD_OPEN:
            off = offsetof(struct net_open_args, socket);
            break;
        case NET_CMD_CLOSE:
            off = offsetof(struct net_close_args, socket);
            break;
        case NET_CMD_SEND:
            off = offsetof(struct net_send_args, socket);
            break;
        default:
            off = offsetof(struct net_recv_args, socket);
            break;
        }
        uint8_t socket = data[4 + off];
        if (socket >= NSOCKETS) {
            // reply length, result 1, and for send/recv a size of 0
            data[0] = (cmd == NET_CMD_SEND || cmd == NET_CMD_RECV) ? 3 : 1;
            data[1] = 1;
            data[2] = 0;
            data[3] = 0;
            return;
        }
    }

    switch (cmd) {
    case NET_CMD_OPEN: {
        struct net_open_args args;
        memcpy(&args, data + 4, sizeof(struct net_open_args));

        data[0] = 1;
        data[1] = net_open(net, &args.addr, args.socket, args.type, args.arg0, args.arg1);
    } break;
    case NET_CMD_CLOSE: {
        struct net_close_args args;
        memcpy(&args, data + 4, sizeof(struct net_close_args));

        data[0] = 1;
        data[1] = net_close(net, args.socket);
    } break;
    case NET_CMD_SEND: {
        struct net_send_args args;
        memcpy(&args, data + 4, sizeof(struct net_send_args));

        if (args.size > NET_MAX_BUF_SIZE)
            args.size = NET_MAX_BUF_SIZE;

        data[0] = 3;
        data[1] = net_send(net, args.socket, data + 4 + sizeof(struct net_send_args) + 1, args.size, (uint16_t *)(data + 2));
    } break;
    case NET_CMD_RECV: {
        struct net_recv_args args;
        memcpy(&args, data + 4, sizeof(struct net_recv_args));

        if (args.size > NET_MAX_BUF_SIZE)
            args.size = NET_MAX_BUF_SIZE;

        data[0] = 3;
        data[1] = net_recv(net, args.socket, data + 4, args.size, (uint16_t *)(data + 2));
    } break;
    case NET_CMD_CAPS:
        data[0] = 2;
        data[1] = net_caps() & 0xFF;
        data[2] = net_caps() >> 8;
        break;
    case NET_CMD_GETHOSTBYNAME:
        // 18 bytes: the address (17) and the result code
        data[0] = 18;
        data[18] = net_gethostbyname(net, data + 4, (struct net_ip *)(data + 1));
        break;
    default:
        data[0] = 0;
        break;
    }
}

void net_iface_stop(struct device_iface *i)
{
    struct net_iface *net = (struct net_iface *)i;

    for (uint8_t i = 0; i < 4; i++) {
        net_close(net, i);
    }
}

ip_addr_t *net_ip2lwip(struct net_ip *ip)
{
    static ip_addr_t lwip_ip;
    memcpy(&lwip_ip.u_addr, ip->data, 16);
    lwip_ip.type = (ip->type == IP_V4) ? 0 : 6;
    return &lwip_ip;
}

struct net_ip *net_lwip2ip(ip_addr_t *ip)
{
    static struct net_ip net_ip;
    memcpy(net_ip.data, &ip->u_addr, 16);
    net_ip.type = (ip->type == 0) ? IP_V4 : IP_V6;
    return &net_ip;
}

// Marks a socket that could not be opened: the error shows in its
// status at once, so nobody waits for it to connect.
static uint8_t net_open_failed(struct net_socket *s)
{
    xSemaphoreTake(s->socklock, portMAX_DELAY);
    s->type = NET_SOCK_INVALID;
    s->status = SOCK_STAT_ERROR | SOCK_ERR_OTHER;
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);

    return 1;
}

uint8_t net_open(struct net_iface *net, struct net_ip *ip, uint8_t socket, uint8_t type, uint8_t arg0, uint8_t arg1)
{
    struct net_socket *s;
    LOG(net, "net_open(%s, %u, %u, %u, %u)", ipaddr_ntoa(net_ip2lwip(ip)), (unsigned)socket, (unsigned)type, (unsigned)arg0, (unsigned)arg1);

    s = &net->s[socket];
    // Still open: close it first, or its connection would leak
    if (s->type != NET_SOCK_INVALID)
        net_close(net, socket);

    xSemaphoreTake(s->socklock, portMAX_DELAY);
    s->type = type;
    s->ip = *ip;
    s->status = 0;
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);

    switch (type) {
    case NET_SOCK_RAW: {
        LOCK_TCPIP_CORE();
        s->raw_pcb = raw_new(arg0);
        if (s->raw_pcb == NULL) {
            UNLOCK_TCPIP_CORE();
            return net_open_failed(s);
        }
        raw_recv(s->raw_pcb, net_raw_recv_fn, s);
        UNLOCK_TCPIP_CORE();
    } break;
    case NET_SOCK_TCP: {
        struct tcp_pcb *pcb;
        err_t           err;

        LOCK_TCPIP_CORE();
        // No address: a name that did not resolve
        if (ip_addr_isany(net_ip2lwip(&s->ip))) {
            UNLOCK_TCPIP_CORE();
            LOG_IF(net, "net_open: no address");
            return net_open_failed(s);
        }
        // NULL when all pcbs are in use
        pcb = tcp_new();
        if (pcb == NULL) {
            UNLOCK_TCPIP_CORE();
            return net_open_failed(s);
        }
        s->tcp_pcb = pcb;
        // the callbacks before the connect: an error can come at once
        tcp_arg(pcb, s);
        tcp_recv(pcb, net_tcp_recv_fn);
        tcp_err(pcb, net_tcp_err_fn);
        tcp_sent(pcb, net_tcp_sent_fn);
        tcp_nagle_disable(pcb);
        err = tcp_connect(pcb, net_ip2lwip(&s->ip), (uint16_t)arg0 | ((uint16_t)arg1 << 8), net_tcp_connected_fn);
        if (err != ERR_OK) {
            LOG(net, "tcp_connect error: %d", (int)err);
            net_tcp_free_pcb(s);
            UNLOCK_TCPIP_CORE();
            return net_open_failed(s);
        }
        UNLOCK_TCPIP_CORE();
    } break;
    case NET_SOCK_DBG:
        break;
    case NET_SOCK_SERIAL:
        return serial_set_params(arg0, arg1);
    case NET_SOCK_UDP:
        LOCK_TCPIP_CORE();
        // any type: datagrams can go to IPv4 and IPv6 addresses
        s->udp_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
        // NULL when all pcbs are in use; bind fails if the port is taken
        if (s->udp_pcb == NULL || udp_bind(s->udp_pcb, IP_ANY_TYPE, (uint16_t)arg0 | ((uint16_t)arg1 << 8)) != ERR_OK) {
            if (s->udp_pcb != NULL)
                udp_remove(s->udp_pcb);
            s->udp_pcb = NULL;
            UNLOCK_TCPIP_CORE();
            return net_open_failed(s);
        }
        udp_recv(s->udp_pcb, net_udp_recv_fn, s);
        UNLOCK_TCPIP_CORE();
        break;
    default:
        return 1;
    }

    return 0;
}

uint8_t net_close(struct net_iface *net, uint8_t socket)
{
    struct net_socket *s = &net->s[socket];
    LOG(net, "net_close(%u)", socket);

    switch (s->type) {
    case NET_SOCK_RAW:
        LOCK_TCPIP_CORE();
        raw_remove(s->raw_pcb);
        UNLOCK_TCPIP_CORE();
        break;
    case NET_SOCK_TCP:
        LOCK_TCPIP_CORE();
        net_tcp_free_pcb(s);
        UNLOCK_TCPIP_CORE();
        break;
    case NET_SOCK_UDP:
        LOCK_TCPIP_CORE();
        udp_remove(s->udp_pcb);
        UNLOCK_TCPIP_CORE();
        break;
    case NET_SOCK_INVALID:
        return 1;
    default:
        break;
    }
    s->type = NET_SOCK_INVALID;

    xSemaphoreTake(s->socklock, portMAX_DELAY);
    for (struct net_buf *buf = s->bhead; buf != NULL;) {
        struct net_buf *next = buf->next;
        free(buf->data);
        free(buf);
        buf = next;
    }

    s->bhead = NULL;
    s->btail = NULL;
    s->status &= ~(SOCK_STAT_CONNECTED | SOCK_STAT_PEER_CLOSED | SOCK_STAT_HAS_DATA);
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);

    return 0;
}

// Detaches the socket from its TCP connection and closes the connection.
// Must be called with the TCPIP core locked.
void net_tcp_free_pcb(struct net_socket *s)
{
    struct tcp_pcb *pcb = s->tcp_pcb;

    // NULL after an error: lwIP has freed the pcb already
    if (pcb == NULL)
        return;

    // The connection can outlive the socket (until the peer has
    // acknowledged our FIN), and the socket can be opened again
    // meanwhile: its events must not reach the socket anymore.
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_sent(pcb, NULL);

    // Also when not connected: a pcb still connecting, or closed by the
    // peer, would leak otherwise (lwIP has 16)
    if (tcp_close(pcb) != ERR_OK)
        tcp_abort(pcb);
    s->tcp_pcb = NULL;
}

uint8_t net_send(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t size, uint16_t *size_out)
{
    struct net_socket *s = &net->s[socket];

    LOG_IF(net, "net_send(%u, %u)", (unsigned)socket, (unsigned)size);

    switch (s->type) {
    case NET_SOCK_RAW: {
        struct pbuf *pb;

        LOCK_TCPIP_CORE();
        pb = pbuf_alloc(PBUF_IP, size, PBUF_RAM);
        if (pb == NULL) {
            UNLOCK_TCPIP_CORE();
            *size_out = 0;
            return 1;
        }
        memcpy(pb->payload, data, size);
        raw_sendto(s->raw_pcb, pb, net_ip2lwip(&s->ip));
        // raw_sendto doesn't take the pbuf
        pbuf_free(pb);
        UNLOCK_TCPIP_CORE();

        *size_out = size;
    }
        return 0;
    case NET_SOCK_TCP: {
        err_t    err = ERR_CONN;
        uint16_t took;

        // Only report what lwIP took, so the caller sends the rest later.
        // With a full send buffer tcp_write takes nothing (ERR_MEM): take
        // what fits instead, 0 while it is full, which is not an error.
        // Sending is possible once connected, and still after the peer
        // has closed its side (CLOSE_WAIT).
        *size_out = 0;
        LOCK_TCPIP_CORE();
        if (s->tcp_pcb != NULL && (s->tcp_pcb->state == ESTABLISHED || s->tcp_pcb->state == CLOSE_WAIT)) {
            took = MIN(size, tcp_sndbuf(s->tcp_pcb));
            err = took > 0 ? tcp_write(s->tcp_pcb, data, took, TCP_WRITE_FLAG_COPY) : ERR_OK;
            if (err == ERR_MEM) {
                // out of segments (TCP_SND_QUEUELEN): also "later"
                err = ERR_OK;
            } else if (err != ERR_OK) {
                LOG(net, "tcp_write error: %d", (int)err);
            } else if (took > 0) {
                *size_out = took;
                // queued either way, a failed output is retried by lwIP
                if (tcp_output(s->tcp_pcb) != ERR_OK)
                    LOG(net, "tcp_output error");
            }
        }
        UNLOCK_TCPIP_CORE();

        return err == ERR_OK ? 0 : 1;
    }
    case NET_SOCK_UDP: {
        // A datagram starts with its destination, in the format
        // net_recv gives the sender in: address (struct net_ip),
        // then the port (2 bytes, low byte first)
        const uint16_t hdr = sizeof(struct net_ip) + 2;
        struct net_ip  ip;
        uint16_t       port;
        struct pbuf   *pb;
        err_t          err;

        *size_out = 0;
        if (size < hdr || s->udp_pcb == NULL)
            return 1;

        memcpy(&ip, data, sizeof(struct net_ip));
        port = (uint16_t)data[sizeof(struct net_ip)] | ((uint16_t)data[sizeof(struct net_ip) + 1] << 8);

        LOCK_TCPIP_CORE();
        pb = pbuf_alloc(PBUF_TRANSPORT, size - hdr, PBUF_RAM);
        if (pb == NULL) {
            UNLOCK_TCPIP_CORE();
            return 1;
        }
        memcpy(pb->payload, data + hdr, size - hdr);
        err = udp_sendto(s->udp_pcb, pb, net_ip2lwip(&ip), port);
        // udp_sendto doesn't take the pbuf
        pbuf_free(pb);
        UNLOCK_TCPIP_CORE();

        if (err != ERR_OK) {
            LOG_IF(net, "udp_sendto error: %d", (int)err);
            return 1;
        }

        *size_out = size;
        return 0;
    }
    case NET_SOCK_DBG:
        *size_out = size;
        return net_sock_dbg_send(data, size);
    case NET_SOCK_SERIAL:
        *size_out = size;
        uart_write_bytes(UART_NUM, data, size);
        return 0;
    default:
        break;
    }

    return 1;
}

uint8_t net_sock_dbg_send(uint8_t *data, uint16_t size)
{
    uint8_t *dat = data;
    uint16_t left = size;
    uint16_t pos = 0;
    unsigned uval = 0;
    int      ival = 0;

    while (left > 1) {
        dat = data + pos;
        uval = 0;
        ival = 0;
        switch (dat[0]) {
        case DBG_TAG_STR: {
            size_t len = strnlen((const char *)(dat + 1), left - 1);
            if (len == 0) {
                LOG(net, "DBG_TAG_STR len = 0");
                return 0;
            } else if (len >= left - 1) {
                LOG(net, "DBG_TAG_STR data too long by %u bytes", len - left - 1);
                return 0;
            }

            printf("%s", (const char *)(dat + 1));
            left -= len + 2;
            pos += len + 2;
        } break;
        case DBG_TAG_UINT32:
            if (left < 6)
                return 0;
            uval |= ((uint32_t)dat[5]) << 24;
            uval |= ((uint32_t)dat[4]) << 16;
            left -= 2;
            pos += 2;
            // fall through
        case DBG_TAG_UINT16:
            if (left < 4)
                return 0;
            uval |= ((uint32_t)dat[3]) << 8;
            left -= 1;
            pos += 1;
            // fall through
        case DBG_TAG_UINT8:
            if (left < 3)
                return 0;
            uval |= ((uint32_t)dat[2]);
            left -= 3;
            pos += 3;
            if (dat[1] == DBG_BASE_HEX) {
                printf("%x", uval);
            } else if (dat[1] == DBG_BASE_DEC) {
                printf("%u", uval);
            }
            break;
        case DBG_TAG_INT32:
            if (left < 5)
                return 0;
            ival |= ((uint32_t)dat[4]) << 24;
            ival |= ((uint32_t)dat[3]) << 16;
            left -= 2;
            pos += 2;
            // fall through
        case DBG_TAG_INT16:
            if (left < 4)
                return 0;
            ival |= ((uint32_t)dat[2]) << 8;
            left -= 1;
            pos += 1;
            // fall through
        case DBG_TAG_INT8:
            if (left < 2)
                return 0;
            ival |= ((uint32_t)dat[1]);
            left -= 2;
            pos += 2;
            printf("%d", ival);
            break;
        }
    }
    return 1;
}

uint8_t net_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t len, uint16_t *size_out)
{
    uint16_t           left = len, taken = 0;
    struct net_socket *s = &net->s[socket];
    LOG_IF(net, "net_recv(%u, %u)", (unsigned)socket, (unsigned)len);

    if (s->type == NET_SOCK_SERIAL)
        return net_sock_serial_recv(net, socket, data, len, size_out);
    if (s->type == NET_SOCK_UDP)
        return net_sock_udp_recv(net, socket, data, len, size_out);

    *size_out = 0;
    while (left > 0) {
        struct net_buf *buf = s->bhead;
        if (buf == NULL)
            break;

        taken = MIN(buf->len, left);
        memcpy(data, buf->data + buf->pos, taken);
        buf->pos += taken;
        buf->len -= taken;
        left -= taken;
        *size_out += taken;
        data += taken;

        if (buf->len == 0) {
            xSemaphoreTake(s->socklock, portMAX_DELAY);
            s->bhead = buf->next;

            if (s->bhead == NULL) {
                s->btail = NULL;
                s->status &= ~SOCK_STAT_HAS_DATA;
                net_sock_update_status(s);
            }
            xSemaphoreGive(s->socklock);

            free(buf->data);
            free(buf);
        }
    }

    return 0;
}

uint8_t net_sock_serial_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t len, uint16_t *size_out)
{
    size_t             left = 0;
    struct net_socket *s = &net->s[socket];

    // SER: channel has the port
    if (serial_kernal_claimed()) {
        *size_out = 0;
        return 0;
    }
    xSemaphoreTake(s->socklock, portMAX_DELAY);
    *size_out = uart_read_bytes(UART_NUM, data, len, 4);
    uart_get_buffered_data_len(UART_NUM, &left);

    if (left == 0) {
        s->status &= ~SOCK_STAT_HAS_DATA;
        net_sock_update_status(s);
    }
    xSemaphoreGive(s->socklock);

    return 0;
}

uint8_t net_gethostbyname(struct net_iface *net, uint8_t *data, struct net_ip *ip_out)
{
    struct net_dns_found_cb_args args;
    ip_addr_t                    ip;
    err_t                        res;
    data[data[0] + 1] = 0;

    LOG_IF(net, "net_gethostbyname(%s)", data + 1);

    args.task = xTaskGetCurrentTaskHandle();
    args.ip = &ip;
    args.found = false;
    ip_addr_set_zero(&ip);

    // own notification index, index 0 is the DOS mailbox
    xTaskNotifyStateClearIndexed(NULL, NET_DNS_MAILBOX);
    LOCK_TCPIP_CORE();
    res = dns_gethostbyname((const char *)(data + 1), &ip, net_dns_found_cb, &args);
    UNLOCK_TCPIP_CORE();

    // lwIP always calls back, also on timeout, so args stays valid
    if (res == ERR_INPROGRESS)
        ulTaskNotifyTakeIndexed(NET_DNS_MAILBOX, pdTRUE, portMAX_DELAY);
    else
        args.found = (res == ERR_OK);

    if (!args.found) {
        LOG_IF(net, "-> not found");
        ip_addr_set_zero(&ip);
        memcpy(ip_out, net_lwip2ip(&ip), sizeof(struct net_ip));
        return 1;
    }

    LOG_IF(net, "-> %s", ipaddr_ntoa(&ip));
    memcpy(ip_out, net_lwip2ip(&ip), sizeof(struct net_ip));

    return 0;
}

void net_dns_found_cb(const char *name, const ip_addr_t *ip, void *arg)
{
    struct net_dns_found_cb_args *args = (struct net_dns_found_cb_args *)arg;

    // ip is NULL when the name could not be resolved
    if (ip != NULL) {
        *args->ip = *ip;
        args->found = true;
    }
    xTaskNotifyIndexed(args->task, NET_DNS_MAILBOX, 1, eSetValueWithOverwrite);
}

void net_serial_did_receive()
{
    for (int i = 0; i < 4; i++) {
        struct net_socket *s = &s_sockets[i];
        xSemaphoreTake(s->socklock, portMAX_DELAY);

        if (s->type == NET_SOCK_SERIAL) {
            s->status |= SOCK_STAT_HAS_DATA;
            net_sock_update_status(s);
        }

        xSemaphoreGive(s->socklock);
    }
}

void net_udp_recv_fn(void *arg, struct udp_pcb *pcb, struct pbuf *pb, const ip_addr_t *addr, uint16_t port)
{
    struct net_socket *s = (struct net_socket *)arg;
    struct net_buf    *buf = malloc(sizeof(struct net_buf));
    size_t             buf_len = pb->tot_len + sizeof(struct net_ip) + 2;

    if (buf == NULL) {
        LOG(net, "failed to allocate udp net_buf");
        pbuf_free(pb);
        return;
    }

    buf->data = malloc(buf_len);
    if (buf->data == NULL) {
        LOG(net, "failed to allocate udp buffer data");
        free(buf);
        pbuf_free(pb);
        return;
    }

    buf->len = buf_len;
    buf->pos = 0;
    buf->next = NULL;

    // lwIP's ip_addr_t is not a struct net_ip: its type byte is 0 or 6
    struct net_ip from = { .type = (addr->type == IPADDR_TYPE_V4) ? IP_V4 : IP_V6 };
    memcpy(from.data, &addr->u_addr, sizeof(from.data));
    memcpy(buf->data, &from, sizeof(struct net_ip));
    memcpy(buf->data + sizeof(struct net_ip), &port, 2);
    pbuf_copy_partial(pb, buf->data + sizeof(struct net_ip) + 2, pb->tot_len, 0);

    xSemaphoreTake(s->socklock, portMAX_DELAY);
    if (s->btail != NULL)
        s->btail->next = buf;
    s->btail = buf;

    if (s->bhead == NULL)
        s->bhead = buf;

    s->status |= SOCK_STAT_HAS_DATA;
    net_sock_update_status(s);
    xSemaphoreGive(s->socklock);

    pbuf_free(pb);
}

uint8_t net_sock_udp_recv(struct net_iface *net, uint8_t socket, uint8_t *data, uint16_t len, uint16_t *size_out)
{
    struct net_socket *s = &net->s[socket];
    struct net_buf    *buf;
    uint16_t           received = 0;

    *size_out = 0;
    // the tcpip task appends to the list meanwhile
    xSemaphoreTake(s->socklock, portMAX_DELAY);
    buf = s->bhead;
    if (buf == NULL) {
        xSemaphoreGive(s->socklock);
        return 0;
    }

    received = MIN(buf->len, len);
    memcpy(data, buf->data, received);
    *size_out = received;

    s->bhead = buf->next;

    if (s->bhead == NULL) {
        s->btail = NULL;
        s->status &= ~SOCK_STAT_HAS_DATA;
        net_sock_update_status(s);
    }
    xSemaphoreGive(s->socklock);

    free(buf->data);
    free(buf);

    return 0;
}
