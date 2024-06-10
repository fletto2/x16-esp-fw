// SPDX-License-Identifier: GPL-3.0-only

#include <lwip/ip_addr.h>
#include <lwip/raw.h>

#include "device.h"

#define IP_V4 4
#define IP_V6 6

#define SOCK_RAW     0
#define SOCK_INVALID 0xFF

struct net_ip {
    uint8_t data[16];
    uint8_t type;
};

struct net_socket {
    union {
        struct raw_pcb *raw_pcb;
    };
    uint8_t       type;
    struct net_ip ip;
    struct pbuf *pb;
};

struct net_iface {
    struct device_iface d;
    struct net_socket   s[4];
};

struct net_open_args {
    struct net_ip addr;
    uint8_t       socket;
    uint8_t       type;
};

struct net_send_args {
    uint8_t  socket;
    uint16_t size;
} __attribute__((packed));

struct net_recv_args {
    uint8_t  socket;
    uint16_t size;
} __attribute__((packed));
