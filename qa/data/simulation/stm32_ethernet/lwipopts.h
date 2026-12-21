/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_IPV6 0
#define LWIP_DHCP 0
#define LWIP_DNS 0
#define LWIP_STATS 0
#define LWIP_TCP 1
#define LWIP_UDP 1
#define LWIP_ICMP 1
#define MEM_ALIGNMENT 4
#define MEM_SIZE 24000
#define MEMP_NUM_TCP_PCB 4
#define TCP_MSS 1460
#define TCP_SND_BUF 2920
#define TCP_WND 2920
#define PBUF_POOL_SIZE 12
#define PBUF_POOL_BUFSIZE 1536
#define LWIP_NETIF_HOSTNAME 0
#define LWIP_NETIF_STATUS_CALLBACK 0
#define LWIP_NETIF_LINK_CALLBACK 0
