/* SPDX-License-Identifier: GPL-3.0-or-later */
/* twin_sim: the program mode 18 twin link (TS-590 twin) or the mode 20 Kenwood CAT controller link on a PC, between two
 * TCP serial endpoints.
 *
 *   twin_sim [--mode 18|20] [--radio HOST:PORT] [--controller HOST:PORT] [--pass XX] [--server-pass XX] [--client-pass XX]
 *            [--com1 HOST:PORT] [--hide SM,PS] [--quiet] [-v] [--seconds N]
 *
 * --radio is the server's COM0 device (a TS-590 or ts590emu, default 127.0.0.1:7374), --controller the client's
 * (ARCI, a second TS-590 or ts590emu, default 127.0.0.1:7373). Both are TCP connections the tool opens; a serial
 * device goes through a TCP bridge (VSPE, ser2net, socat). --com1 sends the server's raw COM1 copy (server COM1
 * mode 7, the path ARCI reads today) to a third endpoint. Type "?" while it runs for the commands.
 *
 * POSIX only (sockets, poll on stdin); on Windows run it in WSL. Host tool, not part of the firmware. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "twin_link.h"

enum { MAX_HIDE = 32 };

struct endpoint {
    const char *name;
    char host[128];
    char port[16];
    int fd;
    uint64_t next_try_ms;
    bool used;
};

struct sim {
    struct twin_link link;
    struct endpoint ep[3];   /* radio, controller, com1 */
    bool trace;
    int verbose;
    unsigned hide[MAX_HIDE];
    unsigned hide_count;
    uint64_t start_ms;
    char line[256];
    size_t line_len;
    bool quit;
    bool stdin_eof;
    bool injecting;          /* the DEV_IN frames being reported came from an r/c command, not the device */
};

enum { EP_RADIO, EP_CONTROLLER, EP_COM1 };

static volatile sig_atomic_t g_stop;   /* signal handler flag (host tool) */

static void on_signal(int sig) { (void)sig; g_stop = 1; }

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void stamp(const struct sim *s)
{
    const uint32_t t = s->link.uptime_ms;
    printf("%6u.%03u  ", t / 1000u, t % 1000u);
}

static const char *const k_group[6] = {"s-meter", "rf gain", "status", "read-only", "queries", "errors"};

static void print_pass(const struct sim *s)
{
    for (unsigned side = 0; side < TWIN_SIDES; ++side) {
        const uint8_t v = twin_link_pass(&s->link, (enum twin_side)side);
        printf("%s pass-through %02X%s:", side == TWIN_SERVER ? "server" : "client", v, v ? "" : " (v2.95 filter)");
        for (unsigned g = 0; g < 6; ++g)
            if (v & (1u << g))
                printf(" %s", k_group[g]);
        printf("\n");
    }
}

/* ---- display ---- */

static const char *tap_label(enum twin_side side, enum twin_tap tap)
{
    if (side == TWIN_SERVER) {
        switch (tap) {
        case TWIN_TAP_DEV_IN: return "radio  > server";
        case TWIN_TAP_NET_OUT: return "server > net   ";
        case TWIN_TAP_DEV_OUT: return "server > radio ";
        default: return "server com1    ";
        }
    }
    switch (tap) {
    case TWIN_TAP_DEV_IN: return "ctrl   > client";
    case TWIN_TAP_NET_OUT: return "client > net   ";
    case TWIN_TAP_DEV_OUT: return "client > ctrl  ";
    default: return "com1   > client";
    }
}

static bool hidden(const struct sim *s, const uint8_t *frame, size_t len)
{
    const unsigned p = twin_stats_prefix(frame, len);
    for (unsigned i = 0; i < s->hide_count; ++i)
        if (s->hide[i] == p)
            return true;
    return false;
}

static void print_frame(const uint8_t *f, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (f[i] >= 0x20 && f[i] < 0x7f)
            putchar(f[i]);
        else
            printf("<%02X>", f[i]);
    }
}

static void on_event(void *ctx, enum twin_side side, enum twin_tap tap, const uint8_t *data, size_t len)
{
    struct sim *s = ctx;
    if (!s->trace)
        return;
    size_t start = 0;
    for (size_t i = 0; i <= len; ++i) {
        if (i < len && data[i] != ';')
            continue;
        const size_t end = i < len ? i + 1 : len;
        if (end > start && !hidden(s, data + start, end - start)) {
            stamp(s);
            if (s->injecting && tap == TWIN_TAP_DEV_IN)
                printf("%s  ", side == TWIN_SERVER ? "inject > server" : "inject > client");
            else
                printf("%s  ", tap_label(side, tap));
            print_frame(data + start, end - start);
            printf("\n");
        }
        start = end;
    }
}

static void on_log(void *ctx, enum twin_side side, uint8_t tag, const char *text)
{
    struct sim *s = ctx;
    if (!log_line_wanted((uint8_t)s->verbose, LOG_TAG_LEVEL(tag)))
        return;
    stamp(s);
    printf("%s  # %s\n", side == TWIN_SERVER ? "server         " : "client         ", text);
}

/* ---- sockets ---- */

static bool parse_endpoint(struct endpoint *e, const char *spec)
{
    const char *colon = strrchr(spec, ':');
    if (!colon || colon == spec || strlen(colon + 1) == 0 || strlen(colon + 1) >= sizeof e->port ||
        (size_t)(colon - spec) >= sizeof e->host)
        return false;
    memcpy(e->host, spec, (size_t)(colon - spec));
    e->host[colon - spec] = 0;
    strcpy(e->port, colon + 1);
    e->used = true;
    return true;
}

static void ep_close(struct sim *s, struct endpoint *e, const char *why)
{
    if (e->fd >= 0) {
        close(e->fd);
        e->fd = -1;
        stamp(s);
        printf("# %s %s:%s %s\n", e->name, e->host, e->port, why);
    }
    e->next_try_ms = now_ms() + 2000;
}

static void ep_connect(struct sim *s, struct endpoint *e)
{
    if (!e->used || e->fd >= 0 || now_ms() < e->next_try_ms)
        return;
    e->next_try_ms = now_ms() + 2000;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(e->host, e->port, &hints, &res) != 0 || !res)
        return;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd >= 0) {
        struct timeval tv = {0, 500000};
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        int one = 1;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0)
        return;
    e->fd = fd;
    stamp(s);
    printf("# %s %s:%s connected\n", e->name, e->host, e->port);
}

static void ep_send(struct sim *s, struct endpoint *e, const uint8_t *data, size_t len)
{
    if (e->fd < 0)
        return;
    while (len) {
        const ssize_t n = send(e->fd, data, len, MSG_NOSIGNAL);
        if (n <= 0) {
            ep_close(s, e, "write failed");
            return;
        }
        data += n;
        len -= (size_t)n;
    }
}

static void on_dev_write(void *ctx, enum twin_side side, const uint8_t *data, size_t len)
{
    struct sim *s = ctx;
    ep_send(s, &s->ep[side == TWIN_SERVER ? EP_RADIO : EP_CONTROLLER], data, len);
}

static void on_com1_write(void *ctx, const uint8_t *data, size_t len)
{
    struct sim *s = ctx;
    ep_send(s, &s->ep[EP_COM1], data, len);
}

/* ---- statistics table ---- */

static void print_stats(const struct sim *s)
{
    const struct twin_stats *st = &s->link.stats;
    printf("frames per command since start or 'z'\n");
    printf("        toward the controller          | toward the radio               | ctrl\n");
    printf("cmd     radio>srv  srv>net  cli>ctrl   | ctrl>cli  cli>net  srv>radio   | com1\n");
    for (unsigned p = 0; p < TWIN_PREFIXES; ++p) {
        const uint32_t v[7] = {
            st->count[TWIN_SERVER][TWIN_TAP_DEV_IN][p],  st->count[TWIN_SERVER][TWIN_TAP_NET_OUT][p],
            st->count[TWIN_CLIENT][TWIN_TAP_DEV_OUT][p], st->count[TWIN_CLIENT][TWIN_TAP_DEV_IN][p],
            st->count[TWIN_CLIENT][TWIN_TAP_NET_OUT][p], st->count[TWIN_SERVER][TWIN_TAP_DEV_OUT][p],
            st->count[TWIN_CLIENT][TWIN_TAP_COM1_OUT][p],
        };
        bool any = false;
        for (unsigned i = 0; i < 7; ++i)
            any = any || v[i];
        if (!any)
            continue;
        char name[6];
        twin_stats_name(p, name);
        printf("%-6s %9u %8u %9u   | %8u %8u %10u   | %4u\n", name, v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
    }
    printf("call %s, calls %u, hangups %u\n", s->link.call_state == 2 ? "up" : "down", s->link.calls,
           s->link.hangups);
}

/* ---- commands ---- */

static void help(void)
{
    printf("commands:\n"
           "  p XX     pass-through XX on both ends    ps XX / pc XX   server / client only\n"
           "  r TEXT   inject TEXT as if the radio sent it (e.g. r SM00020;)\n"
           "  c TEXT   inject TEXT as if the controller sent it (e.g. c IF;)\n"
           "  s        statistics    z  zero statistics    t  trace on/off\n"
           "  h        hang up (the client calls again)     w  connection request (connect button)\n"
           "  q        quit\n"
           "groups: 01 s-meter  02 rf gain  04 status  08 read-only  10 queries  20 errors  3F all\n");
}

static bool parse_hex(const char *t, uint8_t *out)
{
    char *end = NULL;
    const unsigned long v = strtoul(t, &end, 16);
    if (end == t || v > 0xff)
        return false;
    *out = (uint8_t)v;
    return true;
}

static void command(struct sim *s, char *cmd)
{
    while (*cmd == ' ')
        ++cmd;
    char *arg = strchr(cmd, ' ');
    if (arg) {
        *arg++ = 0;
        while (*arg == ' ')
            ++arg;
    }
    uint8_t v;
    if (!strcmp(cmd, "p") || !strcmp(cmd, "ps") || !strcmp(cmd, "pc")) {
        if (!arg || !parse_hex(arg, &v)) {
            printf("usage: %s XX (hex)\n", cmd);
            return;
        }
        if (cmd[1] != 'c')
            twin_link_set_pass(&s->link, TWIN_SERVER, v);
        if (cmd[1] != 's')
            twin_link_set_pass(&s->link, TWIN_CLIENT, v);
        print_pass(s);
    } else if ((!strcmp(cmd, "r") || !strcmp(cmd, "c")) && arg && *arg) {
        s->injecting = true;
        (void)twin_link_dev_input(&s->link, cmd[0] == 'r' ? TWIN_SERVER : TWIN_CLIENT, (const uint8_t *)arg,
                                  strlen(arg));
        s->injecting = false;
    } else if (!strcmp(cmd, "s")) {
        print_stats(s);
    } else if (!strcmp(cmd, "z")) {
        memset(&s->link.stats, 0, sizeof s->link.stats);
        printf("statistics cleared\n");
    } else if (!strcmp(cmd, "t")) {
        s->trace = !s->trace;
        printf("trace %s\n", s->trace ? "on" : "off");
    } else if (!strcmp(cmd, "h")) {
        twin_link_hangup(&s->link);
    } else if (!strcmp(cmd, "w")) {
        twin_link_wake(&s->link);
        printf("connection request\n");
    } else if (!strcmp(cmd, "q")) {
        s->quit = true;
    } else if (*cmd) {
        help();
    }
}

static void read_stdin(struct sim *s)
{
    char buf[256];
    const ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    if (n <= 0) {
        s->stdin_eof = true;   /* keep running (for example with </dev/null); stop polling stdin */
        return;
    }
    for (ssize_t i = 0; i < n; ++i) {
        if (buf[i] == '\n' || buf[i] == '\r') {
            s->line[s->line_len] = 0;
            command(s, s->line);
            s->line_len = 0;
        } else if (s->line_len + 1 < sizeof s->line) {
            s->line[s->line_len++] = buf[i];
        }
    }
    fflush(stdout);
}

/* ---- main ---- */

static void usage(void)
{
    fprintf(stderr, "usage: twin_sim [--mode 18|20] [--radio HOST:PORT] [--controller HOST:PORT] [--pass XX] [--server-pass XX]\n"
                    "                [--client-pass XX] [--com1 HOST:PORT] [--hide SM,PS] [--quiet] [-v] [--seconds N]\n");
}

static bool parse_hide(struct sim *s, char *list)
{
    for (char *t = strtok(list, ","); t; t = strtok(NULL, ",")) {
        if (s->hide_count == MAX_HIDE)
            return false;
        s->hide[s->hide_count++] = twin_stats_prefix((const uint8_t *)t, strlen(t));
    }
    return true;
}

static struct sim g_sim;   /* large (two handlers and the statistics): not on the stack */

int main(int argc, char **argv)
{
    struct sim *s = &g_sim;
    struct twin_link_config cfg = {.com0_baud = 57600};
    long seconds = 0;
    s->trace = true;
    s->ep[EP_RADIO] = (struct endpoint){.name = "radio", .fd = -1};
    s->ep[EP_CONTROLLER] = (struct endpoint){.name = "controller", .fd = -1};
    s->ep[EP_COM1] = (struct endpoint){.name = "com1", .fd = -1};
    (void)parse_endpoint(&s->ep[EP_RADIO], "127.0.0.1:7374");
    (void)parse_endpoint(&s->ep[EP_CONTROLLER], "127.0.0.1:7373");

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        uint8_t hex;
        if (!strcmp(a, "--radio") && v && parse_endpoint(&s->ep[EP_RADIO], v)) {
            ++i;
        } else if (!strcmp(a, "--controller") && v && parse_endpoint(&s->ep[EP_CONTROLLER], v)) {
            ++i;
        } else if (!strcmp(a, "--com1") && v && parse_endpoint(&s->ep[EP_COM1], v)) {
            cfg.com1_mirror = true;
            ++i;
        } else if (!strcmp(a, "--mode") && v && (!strcmp(v, "18") || !strcmp(v, "20"))) {
            cfg.mode = (uint8_t)atoi(v);
            ++i;
        } else if (!strcmp(a, "--pass") && v && parse_hex(v, &hex)) {
            cfg.pass[TWIN_SERVER] = cfg.pass[TWIN_CLIENT] = hex;
            ++i;
        } else if (!strcmp(a, "--server-pass") && v && parse_hex(v, &hex)) {
            cfg.pass[TWIN_SERVER] = hex;
            ++i;
        } else if (!strcmp(a, "--client-pass") && v && parse_hex(v, &hex)) {
            cfg.pass[TWIN_CLIENT] = hex;
            ++i;
        } else if (!strcmp(a, "--hide") && v) {
            char list[256];
            snprintf(list, sizeof list, "%s", v);
            if (!parse_hide(s, list)) {
                usage();
                return 2;
            }
            ++i;
        } else if (!strcmp(a, "--seconds") && v) {
            seconds = strtol(v, NULL, 10);
            ++i;
        } else if (!strcmp(a, "--quiet")) {
            s->trace = false;
        } else if (!strcmp(a, "-v")) {
            ++s->verbose;
        } else {
            usage();
            return 2;
        }
    }

    const struct twin_link_hooks hooks = {
        .ctx = s, .dev_write = on_dev_write, .com1_write = on_com1_write, .event = on_event, .log = on_log,
    };
    twin_link_init(&s->link, &cfg, &hooks);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    printf("twin_sim: server radio %s:%s, client controller %s:%s", s->ep[EP_RADIO].host, s->ep[EP_RADIO].port,
           s->ep[EP_CONTROLLER].host, s->ep[EP_CONTROLLER].port);
    if (s->ep[EP_COM1].used)
        printf(", client com1 %s:%s", s->ep[EP_COM1].host, s->ep[EP_COM1].port);
    printf("\n");
    print_pass(s);
    help();
    fflush(stdout);

    s->start_ms = now_ms();
    uint64_t last = s->start_ms;
    while (!g_stop && !s->quit) {
        for (unsigned i = 0; i < 3; ++i)
            ep_connect(s, &s->ep[i]);

        struct pollfd pfd[4];
        int map[4];
        nfds_t n = 0;
        if (!s->stdin_eof) {
            pfd[n] = (struct pollfd){.fd = STDIN_FILENO, .events = POLLIN};
            map[n++] = -1;
        }
        for (int i = 0; i < 3; ++i) {
            if (s->ep[i].fd >= 0) {
                pfd[n] = (struct pollfd){.fd = s->ep[i].fd, .events = POLLIN};
                map[n++] = i;
            }
        }
        (void)poll(pfd, n, 1);
        for (nfds_t k = 0; k < n; ++k) {
            if (!(pfd[k].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            if (map[k] < 0) {
                read_stdin(s);
                continue;
            }
            struct endpoint *e = &s->ep[map[k]];
            uint8_t buf[512];
            const ssize_t got = recv(e->fd, buf, sizeof buf, 0);
            if (got <= 0) {
                ep_close(s, e, got == 0 ? "closed" : "read failed");
                continue;
            }
            if (map[k] == EP_RADIO)
                (void)twin_link_dev_input(&s->link, TWIN_SERVER, buf, (size_t)got);
            else if (map[k] == EP_CONTROLLER)
                (void)twin_link_dev_input(&s->link, TWIN_CLIENT, buf, (size_t)got);
            /* bytes from the com1 endpoint are ignored: COM1 mode 7 on the client only listens */
        }

        const uint64_t t = now_ms();
        uint64_t elapsed = t - last;
        last = t;
        if (elapsed > 1000)
            elapsed = 1000;
        twin_link_advance(&s->link, (unsigned)elapsed);
        fflush(stdout);
        if (seconds > 0 && t - s->start_ms >= (uint64_t)seconds * 1000u)
            break;
    }
    print_stats(s);
    for (unsigned i = 0; i < 3; ++i)
        if (s->ep[i].fd >= 0)
            close(s->ep[i].fd);
    return 0;
}
