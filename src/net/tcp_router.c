/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/tcp_router.h"

#include <stddef.h>
#include <string.h>

static struct tcp_router *self(void *ctx) { return ctx; }

/* ---- events ---- */

static struct http_conn *web_conn(struct tcp_router *r, int conn)
{
    return r->web.http != NULL ? http_server_find_conn(r->web.http, conn) : NULL;
}

static bool is_telnet(const struct tcp_router *r, int conn) { return r->telnet != NULL && r->telnet->pcb == conn; }
static bool is_client(const struct tcp_router *r, int conn) { return r->client != NULL && r->client->pcb == conn; }

/* telnet_on_accept leaves an already-connected second pcb untouched; either way a connection it did not keep is a refusal. */
static int ev_accept(void *ctx, int listener, int conn)
{
    struct tcp_router *r = self(ctx);

    if (r->telnet != NULL && listener == r->telnet_listener) {
        telnet_on_accept(r->telnet, conn);
        return r->telnet->pcb == conn ? 0 : 1;
    }
    if (r->web.http != NULL && listener == r->web_listener)
        return r->web.accept(r->web.ctx, conn) != NULL ? 0 : 1;
    return 1;
}

/* len == 0: the peer closed its side. */
static void ev_recv(void *ctx, int conn, const uint8_t *data, size_t len)
{
    struct tcp_router *r = self(ctx);
    struct http_conn *c;

    if (is_telnet(r, conn)) {
        telnet_on_recv(r->telnet, len != 0 ? data : NULL, len);
    } else if ((c = web_conn(r, conn)) != NULL) {
        if (len != 0)
            http_server_on_recv(r->web.http, c, data, len);
        else
            http_server_on_close(r->web.http, c);
    } else if (is_client(r, conn)) {
        tcp_client_on_recv(r->client, len != 0 ? data : NULL, len, 0);
    }
}

static void ev_sent(void *ctx, int conn, size_t acked)
{
    struct tcp_router *r = self(ctx);
    struct http_conn *c;

    if (is_telnet(r, conn))
        telnet_on_sent(r->telnet, acked);
    else if ((c = web_conn(r, conn)) != NULL)
        http_server_on_sent(r->web.http, c);
    else if (is_client(r, conn))
        tcp_client_on_sent(r->client, acked);
}

/* The connection is gone already: the users forget their handle (http_server_on_close's close of it is a no-op then). */
static void ev_err(void *ctx, int conn, int err)
{
    struct tcp_router *r = self(ctx);
    struct http_conn *c;

    if (is_telnet(r, conn)) {
        telnet_on_err(r->telnet, err);
    } else if ((c = web_conn(r, conn)) != NULL) {
        http_server_on_close(r->web.http, c);
    } else if (is_client(r, conn)) {
        tcp_client_on_err(r->client, err);
    }
}

static void ev_connected(void *ctx, int conn, int err)
{
    struct tcp_router *r = self(ctx);

    if (is_client(r, conn))
        tcp_client_on_connected(r->client, err);
}

static void ev_poll(void *ctx, int conn)
{
    struct tcp_router *r = self(ctx);

    if (is_telnet(r, conn))
        telnet_poll(r->telnet);
}

void tcp_router_attach_web(struct tcp_router *r, const struct tcp_router_web *web)
{
    r->web = *web;
}

void tcp_router_attach_client(struct tcp_router *r, struct tcp_client *client)
{
    r->client = client;
}

void tcp_router_init(struct tcp_router *r, const struct platform_net_hal *net, struct telnet_session *telnet,
                     const struct tcp_router_web *web, struct tcp_client *client)
{
    const struct platform_tcp_events events = { r, ev_accept, ev_recv, ev_sent, ev_err, ev_connected, ev_poll };

    r->net = net;
    r->telnet = telnet;
    memset(&r->web, 0, sizeof r->web);
    if (web != NULL)
        tcp_router_attach_web(r, web);
    r->client = client;
    r->telnet_pending = -1;
    r->telnet_listener = -1;
    r->web_listener = -1;
    net->tcp_set_events(net->ctx, &events);
}

/* ---- transports ---- */

static int tp_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    const struct tcp_router *r = self(ctx);

    return r->net->tcp_write(r->net->ctx, pcb, data, len);
}

static void tp_output(void *ctx, int pcb)
{
    const struct tcp_router *r = self(ctx);

    r->net->tcp_output(r->net->ctx, pcb);
}

static int tp_close(void *ctx, int pcb)
{
    const struct tcp_router *r = self(ctx);

    return r->net->tcp_close(r->net->ctx, pcb);
}

static void tp_abort(void *ctx, int pcb)
{
    const struct tcp_router *r = self(ctx);

    r->net->tcp_abort(r->net->ctx, pcb);
}

static size_t tp_sndbuf(void *ctx, int pcb)
{
    const struct tcp_router *r = self(ctx);

    return r->net->tcp_send_space(r->net->ctx, pcb);
}

static int telnet_new(void *ctx)
{
    struct tcp_router *r = self(ctx);

    r->telnet_pending = r->net->tcp_new(r->net->ctx);
    return r->telnet_pending;
}

/* The telnet module hands over no handle: it is the one it just got from telnet_new. */
static int telnet_bind_listen(void *ctx, uint16_t port)
{
    struct tcp_router *r = self(ctx);
    const int rc = r->net->tcp_bind_listen(r->net->ctx, r->telnet_pending, port);

    if (rc == 0)
        r->telnet_listener = r->telnet_pending;
    return rc;
}

static int client_new(void *ctx)
{
    const struct tcp_router *r = self(ctx);

    return r->net->tcp_new(r->net->ctx);
}

static int client_connect(void *ctx, int pcb, const uint8_t ip[4], uint16_t port)
{
    const struct tcp_router *r = self(ctx);

    return r->net->tcp_connect(r->net->ctx, pcb, ip, port);
}

void tcp_router_fill_telnet_hal(struct tcp_router *r, struct telnet_hal *hal)
{
    hal->ctx = r;
    hal->tcp_new = telnet_new;
    hal->tcp_bind_listen = telnet_bind_listen;
    hal->tcp_write = tp_write;
    hal->tcp_output = tp_output;
    hal->tcp_close = tp_close;
    hal->tcp_abort = tp_abort;
    hal->tcp_sndbuf = tp_sndbuf;
}

void tcp_router_fill_http_hal(struct tcp_router *r, struct http_hal *hal)
{
    hal->ctx = r;
    hal->tcp_write = tp_write;
    hal->tcp_output = tp_output;
    hal->tcp_close = tp_close;
    hal->tcp_sndbuf = tp_sndbuf;
}

void tcp_router_fill_client_hal(struct tcp_router *r, struct tcp_client_hal *hal)
{
    hal->ctx = r;
    hal->tcp_new = client_new;
    hal->tcp_connect = client_connect;
    hal->tcp_write = tp_write;
    hal->tcp_close = tp_close;
    hal->tcp_abort = tp_abort;
}

bool tcp_router_listen_web(struct tcp_router *r, uint16_t port)
{
    const int pcb = r->net->tcp_new(r->net->ctx);

    if (pcb < 0)
        return false;
    if (r->net->tcp_bind_listen(r->net->ctx, pcb, port) != 0) {
        r->net->tcp_abort(r->net->ctx, pcb);
        return false;
    }
    r->web_listener = pcb;
    return true;
}

void tcp_router_tick_100ms(struct tcp_router *r)
{
    if (r->web.http != NULL)
        http_server_periodic_100ms(r->web.http);
}
