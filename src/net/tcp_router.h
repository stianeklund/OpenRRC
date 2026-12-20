/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Routes the platform's TCP events to the application's TCP users and hands each of them its transport.
 * The users are the Telnet session, the web server and the single TCP client shared by DynDNS; every one is optional (NULL = absent: its connections are refused or never exist).
 * Connections are identified by the platform's int handles; no state is kept per connection here, the owner of a handle
 * is found by asking the users (telnet pcb, http connection table, client pcb). No globals, no allocation. */
#ifndef RRC_NET_TCP_ROUTER_H
#define RRC_NET_TCP_ROUTER_H

#include <stdbool.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "web/http_server.h"
#include "net/tcp_client.h"
#include "net/telnet.h"

/* The web server's side: its http_server and the function that takes a new connection (web_server_accept, which also refreshes the
 * accounts). Kept as two pointers so the router does not pull in the page layer. */
struct tcp_router_web {
    struct http_server *http;
    struct http_conn *(*accept)(void *ctx, int pcb);
    void *ctx;
};

struct tcp_router {
    const struct platform_net_hal *net;
    struct telnet_session *telnet;
    struct tcp_router_web web;      /* http NULL: no web server */
    struct tcp_client *client;
    int telnet_pending;        /* handle telnet got from tcp_new and is about to turn into its listener */
    int telnet_listener;       /* -1 until listening */
    int web_listener;
};

/* Registers the router as the platform's TCP event sink. `net` must outlive the router. */
void tcp_router_init(struct tcp_router *r, const struct platform_net_hal *net, struct telnet_session *telnet,
                     const struct tcp_router_web *web, struct tcp_client *client);

/* Installs the web server after tcp_router_init (the port builds it at link-up, once the hardware revision is known). Until then
 * nothing of the router touches the web table. */
void tcp_router_attach_web(struct tcp_router *r, const struct tcp_router_web *web);
/* Installs the single TCP client (DynDNS) after tcp_router_init. Until then client handles are unused. */
void tcp_router_attach_client(struct tcp_router *r, struct tcp_client *client);

/* Transport members of the users' HALs (ctx = the router); the caller sets their other members (log, console, ...). */
void tcp_router_fill_telnet_hal(struct tcp_router *r, struct telnet_hal *hal);
void tcp_router_fill_http_hal(struct tcp_router *r, struct http_hal *hal);
void tcp_router_fill_client_hal(struct tcp_router *r, struct tcp_client_hal *hal);

/* Starts the web listener on `port` (any address). false: no pcb, or the port is taken. The Telnet listener is telnet_listen(). */
bool tcp_router_listen_web(struct tcp_router *r, uint16_t port);

/* 100 ms: the web server's timeouts. */
void tcp_router_tick_100ms(struct tcp_router *r);

#endif
