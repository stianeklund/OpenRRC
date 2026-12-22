/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SIP glue of the composition root: the datagram path of the SIP socket, the callbacks of the SIP session (transmit, DNS,
 * RTP on/off, the radio settle wait), the audio settings an INVITE carries, and the STUN service whose results the SIP and SDP
 * builders advertise.
 *
 * Two functions here re-enter the main loop from inside a SIP callback:
 *   sip_resolve      spins the network (net poll, the 100 ms DNS service, watchdog feed, idle) for up to 5 s while it waits for
 *                    a DNS answer, and
 *   sip_settle_wait  calls app_poll() until the 10 ms radio tick has counted the settle delay down.
 * A datagram that arrives during either wait is dropped (sip_receiving, see app_sip_receive); SIP over UDP retransmits. */
#include "app/app_internal.h"

#include <string.h>

#include "sip/sip_build.h"
#include "sip/sip_digest.h"
#include "sip/sip_transport.h"
#include "util/fmt.h"
#include "util/ipv4.h"

_Static_assert((int)STUN_HOST_MAX == (int)SETTINGS_HOST_MAX, "the STUN host buffers hold the stored host names");

/* sip_session */
static bool sip_resolve(void *c, const char *host, uint8_t ip[4]);

static void refresh_sip_local_ip(struct app *a)
{
    char extern_host[STUN_HOST_MAX + 1];
    uint8_t ip[4];

    (void)a->hw->net.local_address(a->hw->net.ctx, a->local_ip);
    memcpy(ip, a->local_ip, 4);
    settings_get_extern_host(&a->settings, extern_host);
    if (extern_host[0] != '\0') {
        uint8_t resolved[4];
        if (sip_resolve(a, extern_host, resolved))
            memcpy(ip, resolved, 4);
    }
    memcpy(a->sip.cfg.id.ip, ip, 4);
}

static void sip_fill_local(struct app *a, struct sip_local *l, char realm[17], char nonce[MD5_HEX_LEN + 1])
{
    uint8_t secret[4];
    uint32_t t = a->timers.sip_nonce_secret;

    refresh_sip_local_ip(a);
    memset(l, 0, sizeof *l);
    memcpy(l->mac, settings_mac(&a->settings), 6);
    l->mode = num8(a, SETTING_MODE);
    memcpy(l->ip, a->sip.cfg.id.ip, 4);
    l->audio_port = a->rtp_audio_port;
    l->data_port = a->radio_data_port;
    l->audio_quality = a->audio_quality;
    (void)fmt_snprintf(a->sip_user, sizeof a->sip_user, "%s", settings_sip_user(&a->settings));
    l->digest_username = a->sip_user;
    l->digest_password = settings_sip_digest_secret(&a->settings);
    (void)fmt_snprintf(realm, 17, "%u.%u.%u.%u", l->ip[0], l->ip[1], l->ip[2], l->ip[3]);
    secret[0] = (uint8_t)t;
    secret[1] = (uint8_t)(t >> 8);
    secret[2] = (uint8_t)(t >> 16);
    secret[3] = (uint8_t)(t >> 24);
    sip_digest_server_nonce(nonce, l->mac, l->ip, secret);
    l->server_realm = settings_sip_realm(&a->settings);
    if (l->server_realm[0] == '\0')
        l->server_realm = realm;
    l->server_nonce = nonce;
}

static void sip_tx(void *c, const struct sip_peer *to, const struct sip_msg *msg)
{
    struct app *a = c;
    struct sip_local local;
    char realm[17];
    char nonce[MD5_HEX_LEN + 1];
    size_t n;

    sip_fill_local(a, &local, realm, nonce);
    n = sip_build(a->sip_text, sizeof a->sip_text, msg, &local);
    if (n != 0)
        (void)a->hw->net.udp_send(a->hw->net.ctx, PLATFORM_SOCKET_SIP, to->ip, to->port,
                                  (const uint8_t *)a->sip_text, n);
}

static void sip_tx_raw(void *c, const struct sip_peer *to, const char *text)
{
    const struct app *a = c;

    (void)a->hw->net.udp_send(a->hw->net.ctx, PLATFORM_SOCKET_SIP, to->ip, to->port,
                              (const uint8_t *)text, strlen(text));
}

static uint8_t sip_debug_level(void *c) { return ((const struct app *)c)->debug_level; }

static bool sip_resolve(void *c, const char *host, uint8_t ip[4])
{
    struct app *a = c;
    const struct platform_net_hal *net = &a->hw->net;

    if (host != NULL && ipv4_parse(host, ip))
        return true;
    if (net->dns_lookup == NULL || net->dns_idle == NULL) {
        net->dns_request(net->ctx, host);
        return net->dns_result(net->ctx, ip);
    }
    if (!net->link_up(net->ctx))
        return false;
    if (net->dns_lookup(net->ctx, host, ip))
        return true;
    if (a->resolving_dns)
        return false;
    a->resolving_dns = true;
    net->dns_request(net->ctx, host);
    const uint32_t start = a->timers.sip_nonce_secret;
    uint32_t last_dns_ms = start;
    for (unsigned spins = 0; !net->dns_idle(net->ctx) && spins < 50000u && (uint32_t)(a->timers.sip_nonce_secret - start) < 5000u; ++spins) {
        net->poll(net->ctx);
        if ((uint32_t)(a->timers.sip_nonce_secret - last_dns_ms) >= 100u) {
            last_dns_ms += 100u;
            a->hw->services.run(a->hw->services.ctx, APP_SERVICE_DNS);
        } else if (a->timers.sip_nonce_secret == start && spins > 0 && (spins % 1000u) == 0) {
            a->hw->services.run(a->hw->services.ctx, APP_SERVICE_DNS);
        }
        a->hw->system.watchdog_feed(a->hw->system.ctx);
        a->hw->system.idle(a->hw->system.ctx);
    }
    a->resolving_dns = false;
    return net->dns_lookup(net->ctx, host, ip);
}

static void sip_rtp_on(void *c, const uint8_t peer[4], uint16_t peer_port, uint16_t local_port)
{
    struct app *a = c;

    /* The mode 20 "RRM" mute belongs to the call it was sent in: a new call starts with the saved option only. */
    a->rtp_mute_override = false;
    a->rtp_env.audio_off = a->options.audio_off;
    (void)rtp_enable(&a->rtp, peer, peer_port, peer, local_port);
}

static void sip_rtp_off(void *c) { rtp_disable(&((struct app *)c)->rtp); }
static void sip_rtp_watch(void *c, uint8_t seconds) { rtp_set_rx_timeout(&((struct app *)c)->rtp, seconds); }

/* Arm the radio settle counter (50, or 200 in modes 15 and 16, 10 ms ticks) and run the main loop until the 10 ms
 * radio tick has counted it down. */
static void sip_settle_wait(void *c)
{
    struct app *a = c;

    radioctrl_start_settle_wait(&a->radio.rc);
    while (!radioctrl_settle_done(&a->radio.rc))
        app_poll(a);
}

static void sip_peer_ip(void *c, const uint8_t ip[4])
{
    radioctrl_set_peer(&((struct app *)c)->radio.rc, ip);
}

static void sip_extern_host(void *c, const char *host)
{
    struct app *a = c;
    (void)settings_set_extern_host(&a->settings, host);
}

static void sip_radio_data(void *c, const struct sip_msg *m)
{
    struct app *a = c;

    if (a->radio.rc.mode.sip_data != NULL)
        a->radio.rc.mode.sip_data(&a->radio.rc, m->body);
}

static uint8_t rc_call_state(void *c) { return (uint8_t)((const struct app *)c)->sip.state; }
static void rc_info(void *c, const char *t) { sip_session_command(&((struct app *)c)->sip, SIP_CMD_INFO, t); }
static void rc_disconnect(void *c) { sip_session_command(&((struct app *)c)->sip, SIP_CMD_HANGUP, NULL); }

static int rm_sip_command(void *c, int cmd, const char *arg)
{
    struct app *a = c;

    refresh_sip_local_ip(a);
    sip_session_command(&a->sip, (enum sip_command)cmd, arg);
    return (int)a->sip.state;
}

static void rm_set_call_state(void *c, int s) { ((struct app *)c)->sip.state = (enum sip_state)s; }

/* ---- SIP datagram hooks: the audio settings an INVITE carries ---- */

/* The negotiated audio quality and the coding in force: what the radio modes re-apply when the call connects. */
static void set_negotiated_quality(struct app *a, uint8_t quality)
{
    a->radio.env.negotiated_quality = quality;
    app_apply_audio_quality(a, quality);
}

static void load_configured_audio(struct app *a)
{
    audio_coding_set_packet_ms(&a->coding, num8(a, SETTING_AUDIO_PACKET_SIZE));
    set_negotiated_quality(a, num8(a, SETTING_AUDIO_Q));
    (void)rtp_set_jitter_depth(&a->rtp, num8(a, SETTING_JITTER_BUF_SIZE));
    (void)rtp_set_jitter_start(&a->rtp, num8(a, SETTING_JITTER_DELAY));
    a->mixer.sw.stereo = num8(a, SETTING_AUDIO_DUAL_RX) != 0;
}

/* A peer that cannot do the RRC codecs (RRC-Nano, "Microbit 1274", PC clients with a long ptime): 40 ms packets, coding 0, mono. */
enum { NANO_PACKET_MS = 0x28, PC_CLIENT_PTIME_MIN = 20 };

static void load_nano_audio(struct app *a)
{
    audio_coding_set_packet_ms(&a->coding, NANO_PACKET_MS);
    set_negotiated_quality(a, 0);
    a->mixer.sw.stereo = false;
}

static void sip_event(void *ctx, enum sip_parse_event event, int value, int extra)
{
    struct app *a = ctx;

    switch (event) {
    case SIP_EVENT_INVITE:
        load_configured_audio(a);
        radio_modes_peer_announce(&a->radio, false, PEER_MODE_UNKNOWN);
        break;
    case SIP_EVENT_PTIME:
        if ((value & 0xffff) >= PC_CLIENT_PTIME_MIN) {
            audio_coding_set_packet_ms(&a->coding, (uint8_t)value);
            set_negotiated_quality(a, 0);
        }
        break;
    case SIP_EVENT_JITTER_SIZE:
        (void)rtp_set_jitter_depth(&a->rtp, (uint8_t)value);
        break;
    case SIP_EVENT_JITTER_DELAY:
        (void)rtp_set_jitter_start(&a->rtp, (uint8_t)value);
        break;
    case SIP_EVENT_DUAL_RX:
        a->mixer.sw.stereo = value != 0;
        break;
    case SIP_EVENT_USER_AGENT:
        if (value != 0)
            load_nano_audio(a);
        else
            load_configured_audio(a);
        radio_modes_peer_announce(&a->radio, value != 0, (uint8_t)extra);
        break;
    case SIP_EVENT_NANO_DEVICE:
        load_nano_audio(a);
        radio_modes_peer_announce(&a->radio, true, PEER_MODE_UNKNOWN);
        break;
    case SIP_EVENT_DATA_PORT:
        radioctrl_set_tx_port(&a->radio.rc, (uint16_t)value);
        break;
    }
}

static bool hook_resolve(void *c, const char *name, uint8_t ip[4]) { return sip_resolve(c, name, ip); }

/* ---- STUN service ---- */

void app_sip_stun_start(struct app *a)
{
    char server[STUN_HOST_MAX + 1];

    settings_get_stun_server(&a->settings, server);
    app_stun_start(&a->stun, server, num16(a, SETTING_SIP_PORT), num16(a, SETTING_AUDIO_PORT),
                   num16(a, SETTING_CMD_PORT));
}

/* STUN tick plus the writer of "Extern IP/Host". */
void app_sip_stun_tick(struct app *a)
{
    const char *extern_ip = a->stun.endpoints.extern_ip;

    app_stun_tick(&a->stun);
    if (extern_ip[0] != '\0')
        (void)settings_set_extern_host(&a->settings, extern_ip);
    if (a->stun.endpoints.sip_port != 0) {
        a->sip_local_port = a->stun.endpoints.sip_port;
        a->sip.cfg.id.sip_port = a->sip_local_port;
    }
    if (a->stun.endpoints.audio_port != 0)
        a->rtp_audio_port = a->stun.endpoints.audio_port;
    if (a->stun.endpoints.cmd_port != 0)
        a->radio_data_port = a->stun.endpoints.cmd_port;
}

/* ---- boot and datagram path ---- */

void app_sip_boot(struct app *a)
{
    struct sip_session_hal hal = {a, sip_tx, sip_tx_raw, sip_resolve, sip_rtp_on, sip_rtp_off, sip_radio_data, sip_debug_level, app_log_hook, sip_peer_ip, sip_extern_host,
                                  sip_rtp_watch, sip_settle_wait};
    struct sip_session_config cfg;

    memset(&cfg, 0, sizeof cfg);
    memcpy(a->local_ip, a->net_params.ip, 4);
    (void)fmt_snprintf(a->sip_user, sizeof a->sip_user, "%s", settings_sip_user(&a->settings));
    cfg.id.user = settings_sip_caller_user(&a->settings);
    cfg.id.own_host = a->sip_own_host;
    memcpy(cfg.id.ip, a->local_ip, 4);
    cfg.id.sip_port = a->sip_local_port;
    cfg.id.peer_sip_port = num16(a, SETTING_SIP_PORT);
    cfg.id.control_panel = control_panel(a);
    cfg.digest_password = settings_sip_digest_secret(&a->settings);
    cfg.local_audio_port = num16(a, SETTING_AUDIO_PORT);
    cfg.lock_peer_host = num16(a, SETTING_CHECK_INTERVAL) != 0;
    sip_session_init(&a->sip, &hal, &cfg);
    (void)a->hw->net.udp_open(a->hw->net.ctx, PLATFORM_SOCKET_SIP, cfg.id.sip_port, 0);
}

/* The SIP socket: one datagram. */
void app_sip_receive(struct app *a, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len)
{
    struct sip_peer peer;
    struct sip_parse_hooks hooks;

    if (len > APP_SIP_RX_MAX || len > SIP_MSG_TEXT_MAX)
        return;
    /* Deviation: handling a datagram can run the main loop (DNS wait, settle wait); a second datagram arriving then is
     * dropped. Here the receive text and parsed message are single buffers the outer call is still using, so
     * re-entrant calls drop the second datagram. SIP over UDP retransmits. */
    if (a->sip_receiving)
        return;
    a->sip_receiving = true;
    /* Copy first: `data` is the port's shared UDP buffer, and the refresh
     * below can wait for DNS with the network polled, which may deliver the next datagram into it. */
    memcpy(a->sip_rx, data, len);
    a->sip_rx[len] = '\0';
    refresh_sip_local_ip(a);
    memcpy(peer.ip, src_ip, 4);
    peer.port = src_port;
    memset(&hooks, 0, sizeof hooks);
    hooks.resolver.resolve = hook_resolve;
    hooks.resolver.ctx = a;
    hooks.on_event = sip_event;
    hooks.event_ctx = a;
    (void)sip_transport_receive(&a->sip, a->sip_rx, len, &peer, &hooks);
    a->sip_receiving = false;
}

/* The SIP entries of the radio control and radio mode HAL tables; boot_radio fills the rest. */
void app_sip_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm)
{
    rc->call_state = rc_call_state;
    rc->sip_send_info = rc_info;
    rc->sip_disconnect = rc_disconnect;
    rm->sip_command = rm_sip_command;
    rm->set_call_state = rm_set_call_state;
}
