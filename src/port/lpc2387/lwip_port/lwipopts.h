/* SPDX-License-Identifier: GPL-3.0-or-later */
/* lwIP 1.2.x configuration of the LPC2387 port. NO_SYS: polled from the main loop, raw API only. */
#ifndef RRC_PORT_LWIPOPTS_H
#define RRC_PORT_LWIPOPTS_H

#define NO_SYS 1
#define LWIP_RAW 1                        /* the ping watchdog: a raw protocol 1 (ICMP) endpoint */
#define LWIP_UDP 1
#define LWIP_TCP 1
#define LWIP_DHCP 1
#define LWIP_DNS 0
#define LWIP_IGMP 0
#define LWIP_ICMP 1
#ifdef PORT_LWIP_MEMSTATS
/* Measurement build only (build.sh LWIP_MEMSTATS=1): the heap, pool and memp high-water marks, shown after the sys menu key 0 map.
 * The protocol counters stay off. The normal images keep LWIP_STATS 0. */
#define LWIP_STATS 1
#define MEM_STATS 1
#define MEMP_STATS 1
#define PBUF_STATS 1
#define LINK_STATS 0
#define IP_STATS 0
#define IPFRAG_STATS 0
#define ICMP_STATS 0
#define UDP_STATS 0
#define TCP_STATS 0
#define SYS_STATS 0
#define RAW_STATS 0
#else
#define LWIP_STATS 0
#endif
#define IP_REASSEMBLY 0
#define IP_FRAG 0

#define MEM_ALIGNMENT 4
/* Room for the 14-byte Ethernet header plus 2 bytes so that the IP header of an outgoing packet is 4-byte aligned. */
#define PBUF_LINK_HLEN 16

/* MEM_SIZE 18432 (main RAM heap) and PBUF_POOL_SIZE 25 (USB RAM pool), sized to fit the linker-asserted RAM budget. */
#define MEM_SIZE 18432
#define PBUF_POOL_SIZE 25
#define PBUF_POOL_BUFSIZE 400
/* Deviation: v2.95 has 20 ARP entries. Off-subnet destinations share the gateway's entry. If a full table
 * evicts an entry, the next send to that neighbor may need another ARP exchange. 8 entries save 240 B of main RAM. */
#define ARP_TABLE_SIZE 8

/* Pool counts: SIP/RTP/radio/antenna/discovery/STUN sockets + DNS + DHCP + the SNTP socket while it waits = 9 UDP pcbs, one more for a console UDP test
 * socket; one raw pcb (ping); the application has few TCP connections. */
#define MEMP_NUM_PBUF 8
#define MEMP_NUM_UDP_PCB 10
#define MEMP_NUM_RAW_PCB 1
/* Deviation: v2.95 has 25 TCP pcbs. Each served HTTP/1.0 request leaves a TIME-WAIT pcb,
 * and one frameset load opens several connections, so 5 ran out on a test unit (memstats build: tcp 5/5, 13 and 46 failed
 * allocations; lwIP then recycles TIME-WAIT pcbs and, when none is left, aborts the oldest active connection). 15 costs 1600 B of
 * main RAM; 25 would leave less than 50 B above the linker's heap minimum. */
#define MEMP_NUM_TCP_PCB 15
#define MEMP_NUM_TCP_PCB_LISTEN 4
#define MEMP_NUM_TCP_SEG 12
/* lwIP 1.2 reserves these pools whatever NO_SYS says (memp.c), and only the netconn/socket API (api/, not built) and sys.c
 * (not built) take from them. 0 leaves their lists empty: -544 B of main RAM. lwIP 1.2 has no LWIP_NETCONN / LWIP_SOCKET
 * switch; the raw API is all the port uses. */
#define MEMP_NUM_NETBUF 0
#define MEMP_NUM_NETCONN 0
#define MEMP_NUM_API_MSG 0
#define MEMP_NUM_TCPIP_MSG 0
#define MEMP_NUM_SYS_TIMEOUT 0

#define TCP_MSS 400
#define TCP_WND 1024
#define TCP_SND_BUF 1024
#define TCP_KEEPDEFAULT 7200000
#define UDP_TTL 255
#define TCP_TTL 255

#endif
