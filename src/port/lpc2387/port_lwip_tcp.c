/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_lwip_tcp.h"

#include <string.h>

#include "lwip/pbuf.h"
#include "lwip/tcp.h"

/* The application sees TCP as small int handles; each handle indexes `slot`. A slot holds a pcb from tcp_new / accept until the
 * application closes or aborts it, or lwIP reports tcp_err (the pcb is already freed then). Capacity: telnet (listener + 1) and the web
 * server (listener + 8) and the DynDNS client (1), plus two spare. */
enum {
    SLOT_COUNT = 14,
    POLL_INTERVAL = 1,       /* lwIP 1.2 slow-timer units; the telnet inactivity count is written for this */
    ACCEPTED_PRIO = 1        /* lowest: a newer connection may evict it */
};

/* CLOSING: closed for the application, but lwIP had no memory for the FIN; the poll callback tries again. */
enum slot_state { SLOT_FREE, SLOT_OPEN, SLOT_DEAD, SLOT_CLOSING };

struct slot {
    struct tcp_pcb *pcb;
    enum slot_state state;
    bool listener;
};

struct callback_frame;

struct tcp_adapter {
    struct slot slot[SLOT_COUNT];
    struct platform_tcp_events events;
    struct callback_frame *callback;      /* innermost running lwIP callback; a consumer may run the network inside one */
};

static struct tcp_adapter g_tcp __attribute__((section(".usbram"), aligned(4)));   /* USB RAM, see rrc_lpc2387.ld */

static int handle_of(const struct slot *s) { return (int)(s - g_tcp.slot); }

static struct slot *live_slot(int handle)
{
    struct slot *s;

    if (handle < 0 || handle >= SLOT_COUNT)
        return NULL;
    s = &g_tcp.slot[handle];
    return s->state == SLOT_OPEN ? s : NULL;
}

static struct slot *alloc_slot(void)
{
    for (struct slot *s = g_tcp.slot; s < &g_tcp.slot[SLOT_COUNT]; ++s) {
        if (s->state == SLOT_FREE)
            return s;
    }
    return NULL;
}

static void release(struct slot *s) { memset(s, 0, sizeof *s); }

/* ---- lwIP callbacks ---- */

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err);
static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len);
static err_t on_poll(void *arg, struct tcp_pcb *pcb);
static void on_err(void *arg, err_t err);

static void attach(struct tcp_pcb *pcb, struct slot *s)
{
    tcp_arg(pcb, s);
    tcp_recv(pcb, on_recv);
    tcp_sent(pcb, on_sent);
    tcp_err(pcb, on_err);
    tcp_poll(pcb, on_poll, POLL_INTERVAL);
}

/* After tcp_close lwIP keeps the pcb until the FIN handshake and queued data are done, and tells nobody. It must not call back into a
 * released slot, so the callbacks are replaced by a sink that only reopens the window and frees what arrives. */
static err_t discard_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg;
    (void)err;
    if (p != NULL) {
        tcp_recved(pcb, p->tot_len);
        (void)pbuf_free(p);
    }
    return ERR_OK;
}

static void detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, discard_recv);
    tcp_sent(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
}

static err_t closing_poll(void *arg, struct tcp_pcb *pcb);
static void closing_err(void *arg, err_t err);

static void attach_closing(struct tcp_pcb *pcb, struct slot *s)
{
    s->state = SLOT_CLOSING;
    tcp_arg(pcb, s);                              /* detach() ran: data that still arrives is thrown away */
    tcp_err(pcb, closing_err);
    tcp_poll(pcb, closing_poll, POLL_INTERVAL);
}

/* Never an abort here: lwIP 1.2 goes on using the pcb after a poll callback. */
static err_t closing_poll(void *arg, struct tcp_pcb *pcb)
{
    struct slot *s = arg;

    detach(pcb);
    if (tcp_close(pcb) == ERR_OK)
        release(s);
    else
        attach_closing(pcb, s);
    return ERR_OK;
}

static void closing_err(void *arg, err_t err)
{
    (void)err;
    release(arg);
}

/* One per running lwIP callback, on the C stack. net_glue does not run the network while one is active (op_busy); should a
 * consumer reach lwIP again all the same, an abort marks every running callback of that pcb, not only the innermost. */
struct callback_frame {
    const struct tcp_pcb *pcb;
    bool aborted;
    struct callback_frame *outer;
};

static void callback_begin(struct callback_frame *f, struct tcp_pcb *pcb)
{
    f->pcb = pcb;
    f->aborted = false;
    f->outer = g_tcp.callback;
    g_tcp.callback = f;
}

static void mark_gone(const struct tcp_pcb *pcb)
{
    for (struct callback_frame *f = g_tcp.callback; f != NULL; f = f->outer) {
        if (f->pcb == pcb)
            f->aborted = true;
    }
}

bool port_lwip_tcp_busy(void) { return g_tcp.callback != NULL; }

/* ERR_ABRT tells lwIP that the pcb no longer exists, so it must not touch it again. */
static err_t callback_end(struct callback_frame *f)
{
    g_tcp.callback = f->outer;
    return f->aborted ? ERR_ABRT : ERR_OK;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    struct slot *s = arg;
    struct callback_frame f;

    if (p == NULL) {
        if (err == ERR_OK && g_tcp.events.recv != NULL) {
            callback_begin(&f, pcb);
            g_tcp.events.recv(g_tcp.events.ctx, handle_of(s), NULL, 0);
            return callback_end(&f);
        }
        return ERR_OK;
    }
    if (err != ERR_OK || s->pcb != pcb || g_tcp.events.recv == NULL) {
        tcp_recved(pcb, p->tot_len);
        (void)pbuf_free(p);
        return ERR_OK;
    }
    /* The window is reopened first: the consumer may close or abort the connection from inside the callback. */
    tcp_recved(pcb, p->tot_len);
    callback_begin(&f, pcb);
    for (const struct pbuf *q = p; q != NULL && s->pcb == pcb; q = q->next)
        g_tcp.events.recv(g_tcp.events.ctx, handle_of(s), q->payload, q->len);
    (void)pbuf_free(p);
    return callback_end(&f);
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    struct slot *s = arg;
    struct callback_frame f;

    if (s->pcb != pcb || g_tcp.events.sent == NULL)
        return ERR_OK;
    callback_begin(&f, pcb);
    g_tcp.events.sent(g_tcp.events.ctx, handle_of(s), len);
    return callback_end(&f);
}

static err_t on_poll(void *arg, struct tcp_pcb *pcb)
{
    struct slot *s = arg;
    struct callback_frame f;

    if (s->pcb != pcb || g_tcp.events.poll == NULL)
        return ERR_OK;
    callback_begin(&f, pcb);
    g_tcp.events.poll(g_tcp.events.ctx, handle_of(s));
    return callback_end(&f);
}

/* The pcb is already gone. The slot stays unusable (DEAD) while the consumer is told, so a close it issues from inside the event
 * finds nothing to act on and the handle cannot be reissued to a new connection yet. */
#ifdef PORT_LWIP_MEMSTATS
/* Measurement builds only: open connections lwIP aborted itself (ERR_ABRT through on_err: a full pcb pool killed the oldest active
 * connection, or a retransmit timeout). Closed connections are detached first, so TIME-WAIT reuse never counts here. */
static uint32_t g_tcp_aborts;

uint32_t port_lwip_tcp_aborts(void)
{
    return g_tcp_aborts;
}
#endif

static void on_err(void *arg, err_t err)
{
    struct slot *s = arg;
    const int handle = handle_of(s);
    struct callback_frame f;

    if (s->state != SLOT_OPEN)
        return;
    mark_gone(s->pcb);
#ifdef PORT_LWIP_MEMSTATS
    if (err == ERR_ABRT)
        ++g_tcp_aborts;
#endif
    s->pcb = NULL;
    s->state = SLOT_DEAD;
    callback_begin(&f, NULL);
    if (g_tcp.events.err != NULL)
        g_tcp.events.err(g_tcp.events.ctx, handle, err);
    (void)callback_end(&f);
    release(s);
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    struct slot *s = arg;
    struct callback_frame f;

    if (s->pcb != pcb || g_tcp.events.connected == NULL)
        return ERR_OK;
    callback_begin(&f, pcb);
    g_tcp.events.connected(g_tcp.events.ctx, handle_of(s), err);
    return callback_end(&f);
}

/* lwIP 1.2 aborts a connection whose accept callback fails (a later lwIP also accepts ERR_ABRT from a callback that aborted it itself,
 * which this code never does), so a refused connection is only released here. Its error callback is detached first because the abort
 * calls it. */
static err_t on_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    struct slot *listener = arg;
    struct slot *s;
    int refused;
    struct callback_frame f;

    if (err != ERR_OK || newpcb == NULL)
        return err != ERR_OK ? err : ERR_VAL;
    s = alloc_slot();
    if (s == NULL || g_tcp.events.accept == NULL) {
        detach(newpcb);
        return ERR_MEM;
    }
    s->pcb = newpcb;
    s->state = SLOT_OPEN;
    attach(newpcb, s);
    tcp_setprio(newpcb, ACCEPTED_PRIO);
    callback_begin(&f, newpcb);
    refused = g_tcp.events.accept(g_tcp.events.ctx, handle_of(listener), handle_of(s));
    (void)callback_end(&f);
    if (refused == 0)
        return ERR_OK;
    if (s->pcb == newpcb) {
        detach(newpcb);
        release(s);
    }
    return ERR_USE;
}

/* ---- net_stack_ops: TCP ---- */

static void op_set_events(void *ctx, const struct platform_tcp_events *events)
{
    (void)ctx;
    if (events != NULL)
        g_tcp.events = *events;
    else
        memset(&g_tcp.events, 0, sizeof g_tcp.events);
}

static int op_new(void *ctx)
{
    struct slot *s = alloc_slot();
    struct tcp_pcb *pcb;

    (void)ctx;
    if (s == NULL)
        return -1;
    pcb = tcp_new();
    if (pcb == NULL)
        return -1;
    s->pcb = pcb;
    s->state = SLOT_OPEN;
    s->listener = false;
    attach(pcb, s);
    return handle_of(s);
}

static int op_bind_listen(void *ctx, int handle, uint16_t port)
{
    struct slot *s = live_slot(handle);
    struct ip_addr any = { 0 };
    struct tcp_pcb *listen_pcb;
    err_t err;

    (void)ctx;
    if (s == NULL || s->listener)
        return -1;
    err = tcp_bind(s->pcb, &any, port);
    if (err != ERR_OK)
        return err;
    listen_pcb = tcp_listen(s->pcb);              /* 1.2: the bound pcb is replaced by the listening one; NULL leaves it intact */
    if (listen_pcb == NULL)
        return ERR_MEM;
    s->pcb = listen_pcb;
    s->listener = true;
    tcp_arg(listen_pcb, s);
    tcp_accept(listen_pcb, on_accept);
    return 0;
}

static int op_connect(void *ctx, int handle, const uint8_t ip[4], uint16_t port)
{
    struct slot *s = live_slot(handle);
    struct ip_addr dst;

    (void)ctx;
    if (s == NULL || s->listener)
        return -1;
    memcpy(&dst.addr, ip, 4);                     /* wire order == lwIP's network-order word */
    return tcp_connect(s->pcb, &dst, port, on_connected);
}

static int op_write(void *ctx, int handle, const uint8_t *data, size_t len)
{
    struct slot *s = live_slot(handle);

    (void)ctx;
    if (s == NULL || s->listener || len > 0xffffu)
        return -1;
    return tcp_write(s->pcb, data, (u16_t)len, 1);   /* copy = 1: lwIP keeps its own copy of the data */
}

static void op_output(void *ctx, int handle)
{
    struct slot *s = live_slot(handle);

    (void)ctx;
    if (s != NULL && !s->listener)
        (void)tcp_output(s->pcb);
}

/* A handle that is already gone counts as closed: the consumer has nothing left to retry. */
static int op_close(void *ctx, int handle)
{
    struct slot *s = live_slot(handle);
    struct tcp_pcb *pcb;
    err_t err;

    (void)ctx;
    if (s == NULL)
        return 0;
    pcb = s->pcb;
    if (!s->listener)
        detach(pcb);                              /* before the close: lwIP may free the pcb inside it */
    err = tcp_close(pcb);
    if (err != ERR_OK) {
        if (s->listener)
            return err;
        attach_closing(pcb, s);                   /* out of memory: closed for the caller, tried again until lwIP takes it */
        return 0;
    }
    release(s);
    return 0;
}

static void op_abort(void *ctx, int handle)
{
    struct slot *s = live_slot(handle);
    struct tcp_pcb *pcb;

    (void)ctx;
    if (s == NULL)
        return;
    pcb = s->pcb;
    mark_gone(pcb);
    if (!s->listener)
        tcp_err(pcb, NULL);                       /* tcp_abort reports ERR_ABRT through it */
    release(s);
    tcp_abort(pcb);
}

static size_t op_sndbuf(void *ctx, int handle)
{
    const struct slot *s = live_slot(handle);

    (void)ctx;
    return s != NULL && !s->listener ? tcp_sndbuf(s->pcb) : 0;
}

static bool op_busy(void *ctx)
{
    (void)ctx;
    return port_lwip_tcp_busy();
}

void port_lwip_tcp_fill(struct net_stack_ops *ops)
{
    memset(&g_tcp, 0, sizeof g_tcp);
    ops->tcp_set_events = op_set_events;
    ops->tcp_new = op_new;
    ops->tcp_bind_listen = op_bind_listen;
    ops->tcp_connect = op_connect;
    ops->tcp_write = op_write;
    ops->tcp_output = op_output;
    ops->tcp_close = op_close;
    ops->tcp_abort = op_abort;
    ops->tcp_send_space = op_sndbuf;
    ops->busy = op_busy;
}
