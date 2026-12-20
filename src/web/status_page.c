/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/status_page.h"

#include <string.h>

#include "web/html_sink.h"
#include "sip/call_history.h"
#include "util/fmt.h"

enum { RTP_EXCELLENT_ABOVE = 58, MODE_ANY_NETWORK = 11 };

static const char *on_off(bool on)
{
    return on ? "On" : "Off";
}

static bool panel_mode_has_button(uint8_t mode)
{
    return mode == 0 || mode == 1 || mode == 3 || mode == 4 || mode == MODE_ANY_NETWORK;
}

bool status_page_has_button(const struct status_page_input *in)
{
    if (in->is_panel) {
        return panel_mode_has_button(in->program_mode);
    }
    return in->program_mode != MODE_ANY_NETWORK && in->sip_state == STATUS_SIP_CONNECTED;
}

static void row_int(struct html_sink *s, const char *label, int value)
{
    char text[16];
    (void)fmt_snprintf(text, sizeof text, "%d", value);
    html_sink_row(s, label, text);
}

static void row_ip(struct html_sink *s, const char *label, const uint8_t ip[4])
{
    char text[20];
    (void)fmt_snprintf(text, sizeof text, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    html_sink_row(s, label, text);
}

static void sip_state_row(struct html_sink *s, const struct status_page_input *in)
{
    char text[32];

    switch (in->sip_state) {
    case STATUS_SIP_IDLE:
        html_sink_row(s, "SIP session", "Idle");
        break;
    case STATUS_SIP_CONNECTED:
        html_sink_row(s, "SIP session", "Connected");
        break;
    case STATUS_SIP_CONNECT_REQUEST:
        html_sink_row(s, "SIP session", "Connecting");
        break;
    case STATUS_SIP_ERROR:
        html_sink_row(s, "SIP session", "Error");
        break;
    default:
        (void)fmt_snprintf(text, sizeof text, "Unknown state (%d)", in->sip_state);
        html_sink_row(s, "SIP session", text);
        break;
    }
}

static void link_error_row(struct html_sink *s, const struct status_page_input *in)
{
    char text[32];

    /* utils.js colours a value by its first word ("OK", "Connected", "Error", ...): keep the error texts starting with "Error". */
    switch (in->sip_error) {
    case 0:
        html_sink_row(s, "Last link error", "None");
        break;
    case 1:
        html_sink_row(s, "Last link error", "Error: link timeout");
        break;
    case 2:
        html_sink_row(s, "Last link error", "Error in the SIP session");
        break;
    default:
        (void)fmt_snprintf(text, sizeof text, "Unknown code (%d)", in->sip_error);
        html_sink_row(s, "Last link error", text);
        break;
    }
}

static void signal_rows(struct html_sink *s, const struct status_page_input *in)
{
    sip_state_row(s, in);
    link_error_row(s, in);
}

static void traffic_rows(struct html_sink *s, const struct status_page_input *in)
{
    const bool connected = in->sip_state == STATUS_SIP_CONNECTED;
    char text[32];

    /* v2.95 captions the "excellent" row differently from the other three; here all four share one caption. */
    if (!connected) {
        html_sink_row(s, "Audio stream (RTP)", "Disconnected");
    } else if (in->rtp_counter > RTP_EXCELLENT_ABOVE) {
        (void)fmt_snprintf(text, sizeof text, "Excellent (%u)", in->rtp_counter);
        html_sink_row(s, "Audio stream (RTP)", text);
    } else if (in->rtp_counter == 0) {
        html_sink_row(s, "Audio stream (RTP)", "Error (0)");
    } else {
        (void)fmt_snprintf(text, sizeof text, "Stalled (%u)", in->rtp_counter);
        html_sink_row(s, "Audio stream (RTP)", text);
    }

    if (!connected) {
        html_sink_row(s, "Command channel (UDP)", "Disconnected");
    } else if (in->udp_cmd_counter != 0) {
        (void)fmt_snprintf(text, sizeof text, "OK (%u)", in->udp_cmd_counter);
        html_sink_row(s, "Command channel (UDP)", text);
    } else {
        html_sink_row(s, "Command channel (UDP)", "Error (0)");
    }
}

static void audio_rows(struct html_sink *s, const struct status_page_input *in, bool legacy)
{
    row_int(s, "SIP send timeout", in->sip_command_timeout);
    row_int(s, "Receive jitter buffer", in->jitter_buffer_size);
    row_int(s, "Receive jitter delay", in->jitter_delay);
    if (legacy) {
        row_int(s, "Dual receive", in->dual_rx);   /* the overview shows it under Radio state */
    }
    if (in->sip_state == STATUS_SIP_CONNECTED) {
        row_int(s, "Audio packet size in use", in->audio_packet_size);
        if (in->audio_quality >= 100) {
            html_sink_row(s, "Audio quality in use", in->audio_quality_name != NULL ? in->audio_quality_name : "");
        } else {
            row_int(s, "Audio quality in use", in->audio_quality);
        }
    }
}

static void network_rows(struct html_sink *s, const struct status_page_input *in, bool legacy)
{
    if (in->external_ip != NULL && in->external_ip[0] != '\0') {
        html_sink_row(s, "Public IP address", in->external_ip);
    }
    if (in->nat_known) {
        html_sink_row(s, "NAT type", in->nat_type_name != NULL ? in->nat_type_name : "");
    }
    if (legacy) {
        row_int(s, "SIP port, outgoing", in->sip_out_port);
        row_int(s, "SIP port, incoming", in->sip_in_port);
        row_int(s, "Audio port, outgoing", in->audio_out_port);
        row_int(s, "Audio port, incoming", in->audio_in_port);
        row_int(s, "Command port, outgoing", in->cmd_out_port);
        row_int(s, "Command port, incoming", in->cmd_in_port);
        row_int(s, "Public SIP port", in->external_sip_port);
        row_int(s, "Public audio port", in->external_audio_port);
        row_int(s, "Public command port", in->external_cmd_port);
        row_ip(s, "Peer IP address", in->other_party_ip);
    }

    /* "RRC1258-" + a digit + at least 11 more characters: the next 12 characters are shown as a MAC.
     * Only the first one is checked for being a digit (as in v2.95); the text is escaped. */
    const char *agent = in->peer_agent;
    if (agent != NULL && strncmp(agent, "RRC1258-", 8) == 0 && agent[8] >= '0' && agent[8] <= '9' &&
        strlen(agent + 8) > 11) {
        char mac[18];
        size_t n = 0;
        for (size_t i = 0; i < 12; ++i) {
            if (i > 0 && i % 2 == 0) {
                mac[n++] = ':';
            }
            mac[n++] = agent[8 + i];
        }
        mac[n] = '\0';
        html_sink_row(s, "Peer MAC address", mac);
    }
}

static void io_rows(struct html_sink *s, const struct status_page_input *in)
{
    static const char *const input_names[3] = {"Input 0", "Input 1", "Input 2"};
    static const char *const output_names[3] = {"Output 0", "Output 1", "Output 2"};
    for (int i = in->is_panel ? 0 : 1; i < 3; ++i) {
        html_sink_row(s, input_names[i], in->input_high[i] ? "High" : "Low");
    }
    for (int i = 0; i < 3; ++i) {
        html_sink_row(s, output_names[i], in->output_high[i] ? "High" : "Low");
    }
}

static void radio_only_rows(struct html_sink *s, const struct status_page_input *in, bool legacy)
{
    char text[32];
    /* This row is written without the row helper: it holds a link. */
    html_sink_put(s, "<tr><td>Dynamic DNS <a href=\"/latestDynDNSMsg\" target=\"main\">status</a></td><td>");
    if (in->ddns_code == 0) {
        html_sink_put(s, "Unknown");
    } else if (in->ddns_code == 1) {
        html_sink_put(s, "OK");
    } else {
        (void)fmt_snprintf(text, sizeof text, "Error (code %u)", in->ddns_code);
        html_sink_put(s, text);
    }
    html_sink_put(s, "</td></tr>\n");

    if (!legacy && (in->ping_state == STATUS_PING_OK || in->ping_state == STATUS_PING_ERROR)) {
        return;   /* shown in the link panel */
    }
    switch (in->ping_state) {
    case STATUS_PING_OFF:
        html_sink_row(s, "Watchdog ping", "Off");
        break;
    case STATUS_PING_UNKNOWN:
        html_sink_row(s, "Watchdog ping", "No result yet");
        break;
    case STATUS_PING_OK:
        (void)fmt_snprintf(text, sizeof text, "OK, %u ms", in->ping_ms);
        html_sink_row(s, "Watchdog ping", text);
        break;
    case STATUS_PING_ERROR:
        html_sink_row(s, "Watchdog ping", "Error");
        break;
    default:
        break;
    }
}

bool status_page_link_healthy(const struct status_page_input *in)
{
    return in->sip_state == STATUS_SIP_CONNECTED && in->rtp_counter > RTP_EXCELLENT_ABOVE && in->udp_cmd_counter != 0;
}

static void connect_button(struct html_sink *s, const struct status_page_input *in)
{
    if (status_page_has_button(in)) {
        if (in->sip_state == STATUS_SIP_CONNECTED) {
            html_sink_put(s, "<br><form method=\"GET\" action=\"status.htm\"><input type=\"submit\" name=\"P\" "
                              "value=\"Disconnect\"></form>");
        } else {
            html_sink_put(s, "<br><form method=\"GET\" action=\"status.htm\"><input type=\"submit\" name=\"P\" "
                              "value=\"Connect\"></form>");
        }
    }
}

static void antenna_row(struct html_sink *s, const struct status_page_input *in)
{
    if (!in->is_panel) {
        char text[40];
        if (in->antenna_connected) {
            (void)fmt_snprintf(text, sizeof text, "%u.%u.%u.%u:%u", in->antenna_ip[0], in->antenna_ip[1],
                           in->antenna_ip[2], in->antenna_ip[3], in->antenna_port);
        } else {
            (void)fmt_snprintf(text, sizeof text, "Not connected");
        }
        html_sink_row(s, "Antenna switch", text);
    }
}

void status_page_write(struct html_sink *s, const struct status_page_input *in)
{
    html_sink_put(s, "<H3>Status</H3>\n");
    connect_button(s, in);
    html_sink_put(s, "<table>\n<tr><td><b>Name</b></td><td><b>Value</b></td></tr>\n");
    bool connected = in->sip_state == STATUS_SIP_CONNECTED;

    html_sink_row(s, in->is_panel ? "P5.4" : "P5.2", on_off(in->pin_p5));
    html_sink_row(s, "Radio power", on_off(in->radio_on));
    html_sink_row(s, "Link", connected ? (status_page_link_healthy(in) ? "OK" : "Problem, see the rows below")
                                       : "Disconnected");
    signal_rows(s, in);
    traffic_rows(s, in);
    audio_rows(s, in, true);
    network_rows(s, in, true);
    io_rows(s, in);
    if (!in->is_panel) {
        radio_only_rows(s, in, true);
    }
    html_sink_row(s, "DNS lookup", in->dns_status != NULL ? in->dns_status : "");
    html_sink_row(s, "Active profile", in->profile_name != NULL ? in->profile_name : "Unknown");
    html_sink_row(s, "PTT", on_off(in->ptt_on));
    antenna_row(s, in);
    html_sink_row(s, "Common network settings", in->common_network ? "Yes" : "No");
    html_sink_put(s, "</table><br>\n");
}

/* One summary card: caption, state word coloured by tone ("ok", "bad" or "" for neutral), and a detail line. */
static void summary_card(struct html_sink *s, const char *caption, const char *tone, const char *state, const char *detail)
{
    html_sink_printf(s, "<section><div class=\"k\">%s</div><b class=\"dot %s\">%s</b><span>", caption, tone, state);
    html_sink_put_escaped(s, detail);
    html_sink_put(s, "</span></section>");
}

/* A duration in the two largest units: "45s", "12m 05s", "3h 07m", "2d 04h". */
static void format_age(char *out, size_t cap, uint32_t s)
{
    if (s < 60u)
        (void)fmt_snprintf(out, cap, "%lus", (unsigned long)s);
    else if (s < 3600u)
        (void)fmt_snprintf(out, cap, "%lum %02lus", (unsigned long)(s / 60u), (unsigned long)(s % 60u));
    else if (s < 86400u)
        (void)fmt_snprintf(out, cap, "%luh %02lum", (unsigned long)(s / 3600u), (unsigned long)(s / 60u % 60u));
    else
        (void)fmt_snprintf(out, cap, "%lud %02luh", (unsigned long)(s / 86400u), (unsigned long)(s / 3600u % 24u));
}

/* utils.js colours a value red when it starts with "Error": the two timeouts are failures, the other ends are not. */
static const char *call_end_text(uint8_t end)
{
    switch (end) {
    case SIP_END_LOCAL: return "Hung up here";
    case SIP_END_REMOTE: return "Hung up by the peer";
    case SIP_END_PEER_RESTART: return "Peer called again";
    case SIP_END_SIP_TIMEOUT: return "Error: SIP timeout";
    case SIP_END_AUDIO_TIMEOUT: return "Error: audio timeout";
    default: return "Ended";
    }
}

/* Connected for / Disconnected for. Before the first call the unit has been disconnected since the restart. */
static void call_age_row(struct html_sink *s, const struct call_history *h, uint32_t now_s)
{
    char text[24];
    const bool up = h->phase == CALL_PHASE_UP;
    const uint32_t since = up ? h->up_s : h->phase == CALL_PHASE_DOWN ? h->down_s : 0u;
    format_age(text, sizeof text, call_history_age(since, now_s));
    html_sink_row(s, up ? "Connected for" : "Disconnected for", text);
}

/* Calls since the restart, and how the last one ended. A call has ended once the history is down, or is up with an earlier
 * call before it. */
static void call_history_rows(struct html_sink *s, const struct call_history *h, uint32_t now_s)
{
    char text[48], age[24];
    (void)fmt_snprintf(text, sizeof text, h->calls == UINT16_MAX ? "%u or more" : "%u", (unsigned)h->calls);
    html_sink_row(s, "Calls since restart", text);
    if (h->phase == CALL_PHASE_DOWN || (h->phase == CALL_PHASE_UP && h->calls > 1u)) {
        format_age(age, sizeof age, call_history_age(h->down_s, now_s));
        (void)fmt_snprintf(text, sizeof text, "%s, %s ago", call_end_text(h->last_end), age);
        html_sink_row(s, "Last call ended", text);
    } else {
        html_sink_row(s, "Last call ended", "None");
    }
}

static void port_row(struct html_sink *s, const char *label, int local, int peer, int external)
{
    html_sink_printf(s, "<tr><td>%s</td><td class=\"m\">%d</td><td class=\"m\">%d</td><td class=\"m\">%d</td></tr>\n",
                     label, local, peer, external);
}

/* Browser layout of the status page: a summary of the three links, the connection and its call history, and the remaining
 * rows grouped as diagnostics. Each value appears once; uptime and versions are on the Device info page. Every value comes from status_page_input; nothing here is measured or scored anew. */
void status_page_write_overview(struct html_sink *s, const struct status_page_input *in, uint32_t uptime_s)
{
    const bool connected = in->sip_state == STATUS_SIP_CONNECTED;
    const bool audio_ok = connected && in->rtp_counter > RTP_EXCELLENT_ABOVE;
    const bool control_ok = connected && in->udp_cmd_counter != 0;
    char peer[16], rtp[12], udp[12];
    (void)fmt_snprintf(peer, sizeof peer, "%u.%u.%u.%u", in->other_party_ip[0], in->other_party_ip[1],
                       in->other_party_ip[2], in->other_party_ip[3]);
    (void)fmt_snprintf(rtp, sizeof rtp, "RTP \xb7 %u", in->rtp_counter);
    (void)fmt_snprintf(udp, sizeof udp, "UDP \xb7 %u", in->udp_cmd_counter);

    const char *link = "Disconnected", *link_tone = "";
    switch (in->sip_state) {
    case STATUS_SIP_CONNECTED: link = "Connected"; link_tone = "ok"; break;
    case STATUS_SIP_CONNECT_REQUEST: link = "Connecting"; break;
    case STATUS_SIP_ERROR: link = "Error"; link_tone = "bad"; break;
    case STATUS_SIP_IDLE: break;
    default: link = "Unknown"; break;
    }

    html_sink_put(s, "<div class=\"sum\">");
    summary_card(s, "Radio connection", link_tone, link, connected ? peer : "No peer");
    summary_card(s, "Audio link", connected ? audio_ok ? "ok" : "bad" : "",
                 !connected ? "Disconnected" : audio_ok ? "Excellent" : in->rtp_counter == 0 ? "Error" : "Stalled",
                 connected ? rtp : "No audio stream");
    summary_card(s, "Control link", connected ? control_ok ? "ok" : "bad" : "",
                 !connected ? "Disconnected" : control_ok ? "Operational" : "Error",
                 connected ? udp : "No command channel");
    html_sink_put(s, "</div>\n<h2 class=\"lbl\">Connection &amp; calls</h2><div class=\"panels\">"
                     "<section><h2>Connection</h2><table>\n");
    html_sink_row(s, "Active profile", in->profile_name != NULL ? in->profile_name : "Unknown");
    call_age_row(s, &in->calls, uptime_s);
    if (!in->is_panel && in->ping_state == STATUS_PING_OK) {
        char text[16];
        (void)fmt_snprintf(text, sizeof text, "%u ms", in->ping_ms);
        html_sink_row(s, "Watchdog ping", text);
    } else if (!in->is_panel && in->ping_state == STATUS_PING_ERROR) {
        html_sink_row(s, "Watchdog ping", "Error");
    }
    html_sink_put(s, "</table>");
    if (status_page_has_button(in)) {
        /* Same query as the legacy button; outlined, because it is not the page's primary action. */
        html_sink_printf(s, "<form method=\"GET\" action=\"status.htm\"><input type=\"submit\" name=\"P\" value=\"%s\" "
                            "class=\"b2\"></form>", connected ? "Disconnect" : "Connect");
    }
    html_sink_put(s, "</section><section><h2>Call history</h2><table>\n");
    call_history_rows(s, &in->calls, uptime_s);
    link_error_row(s, in);
    /* Two independent columns (main.css .col), so a short box does not leave a gap under itself as a grid row would. */
    html_sink_put(s, "</table></section></div>\n<h2 class=\"lbl\">Diagnostics</h2><div class=\"acc pair\"><div class=\"col\">"
                     "<details open><summary>Signalling &amp; audio</summary><table>\n");
    sip_state_row(s, in);   /* the summary cards already show the RTP and UDP counters */
    audio_rows(s, in, false);
    html_sink_put(s, "</table></details>\n<details open><summary>Network</summary><table>\n");
    network_rows(s, in, false);
    if (!in->is_panel) {
        radio_only_rows(s, in, false);
    }
    html_sink_row(s, "DNS lookup", in->dns_status != NULL ? in->dns_status : "");
    html_sink_row(s, "Common network settings", in->common_network ? "Yes" : "No");
    html_sink_put(s, "</table></details></div>\n<div class=\"col\"><details open><summary>Network ports</summary>"
                     "<table class=\"ports\"><tr><th scope=\"col\">Protocol</th><th scope=\"col\">Local</th>"
                     "<th scope=\"col\">Peer</th><th scope=\"col\">External</th></tr>\n");
    port_row(s, "SIP", in->sip_in_port, in->sip_out_port, in->external_sip_port);
    port_row(s, "Audio", in->audio_in_port, in->audio_out_port, in->external_audio_port);
    port_row(s, "Command", in->cmd_in_port, in->cmd_out_port, in->external_cmd_port);
    html_sink_put(s, "</table></details>\n<details open><summary>Physical I/O</summary><table>\n");
    html_sink_row(s, in->is_panel ? "P5.4" : "P5.2", on_off(in->pin_p5));
    io_rows(s, in);
    antenna_row(s, in);
    html_sink_put(s, "</table></details></div></div>\n");
}

size_t status_page_build(char *out, size_t cap, const struct status_page_input *in)
{
    struct html_sink s;
    html_sink_init(&s, out, cap);
    status_page_write(&s, in);
    return html_sink_finish(&s);
}
