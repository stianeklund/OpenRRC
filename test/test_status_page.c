/* SPDX-License-Identifier: GPL-3.0-or-later */
/* /status.htm rows. */
#include "web/status_page.h"

#include <stdio.h>
#include <string.h>

#include "fw_webfile_vectors.h"
#include "test.h"

static char page[8192];

static struct status_page_input base(bool panel)
{
    struct status_page_input in;
    memset(&in, 0, sizeof in);
    in.is_panel = panel;
    in.program_mode = 1;
    in.dns_status = "OK, host = 1.2.3.4";
    in.profile_name = "Default";
    return in;
}

static bool has(const char *text)
{
    return strstr(page, text) != NULL;
}

/* Position of a row label, or -1. */
static long pos(const char *label)
{
    char key[96];
    snprintf(key, sizeof key, "<tr><td>%s</td>", label);
    const char *p = strstr(page, key);
    return p == NULL ? -1 : (long)(p - page);
}

/* OpenRRC wording, not v2.95: the row captions this page can produce. */
static const char *const CAPTIONS[] = {
    "P5.2", "P5.4", "Radio power", "Link", "SIP session", "Last link error", "Audio stream (RTP)",
    "Command channel (UDP)", "SIP send timeout", "Receive jitter buffer", "Receive jitter delay", "Dual receive",
    "Audio packet size in use", "Audio quality in use", "Public IP address", "NAT type", "SIP port, outgoing",
    "SIP port, incoming", "Audio port, outgoing", "Audio port, incoming", "Command port, outgoing",
    "Command port, incoming", "Public SIP port", "Public audio port", "Public command port", "Peer IP address",
    "Peer MAC address", "Input 0", "Input 1", "Input 2", "Output 0", "Output 1", "Output 2", "Watchdog ping",
    "DNS lookup", "Active profile", "PTT", "Antenna switch", "Common network settings",
};

static void test_captions(void)
{
    /* every row caption this page produces is in the list */
    struct status_page_input in = base(false);
    in.sip_state = STATUS_SIP_CONNECTED;
    in.rtp_counter = 100;
    in.udp_cmd_counter = 3;
    in.external_ip = "1.2.3.4";
    in.nat_known = true;
    in.nat_type_name = "Open";
    in.audio_quality = 100;
    in.audio_quality_name = "G.711";
    in.peer_agent = "RRC1258-001ec0a8bbcc Mode=1";
    in.ping_state = STATUS_PING_OK;
    in.antenna_connected = true;
    CHECK(status_page_build(page, sizeof page, &in) > 0);
    int checked = 0;
    for (const char *p = page; (p = strstr(p, "<tr><td>")) != NULL; p += 8) {
        if (strncmp(p + 8, "<b>", 3) == 0 || strncmp(p + 8, "Dynamic DNS", 11) == 0) {
            continue;
        }
        const char *end = strstr(p + 8, "</td>");
        char name[64];
        size_t n = (size_t)(end - (p + 8));
        memcpy(name, p + 8, n);
        name[n] = '\0';
        bool known = false;
        for (size_t i = 0; i < sizeof CAPTIONS / sizeof CAPTIONS[0]; ++i) {
            known |= strcmp(name, CAPTIONS[i]) == 0;
        }
        if (!known) {
            fprintf(stderr, "unknown caption: %s\n", name);
        }
        CHECK(known);
        ++checked;
    }
    CHECK(checked > 35);
    /* and every caption in the list appears on one of the two unit types */
    char both[16384];
    size_t n = status_page_build(page, sizeof page, &in);
    memcpy(both, page, n + 1);
    struct status_page_input pn = in;
    pn.is_panel = true;
    status_page_build(page, sizeof page, &pn);
    strcat(both, page);
    for (size_t i = 0; i < sizeof CAPTIONS / sizeof CAPTIONS[0]; ++i) {
        char key[96];
        snprintf(key, sizeof key, "<tr><td>%s</td>", CAPTIONS[i]);
        if (strstr(both, key) == NULL) {
            fprintf(stderr, "caption never produced: %s\n", CAPTIONS[i]);
        }
        CHECK(strstr(both, key) != NULL);
    }
}

static void test_radio_order(void)
{
    struct status_page_input in = base(false);
    in.sip_state = STATUS_SIP_CONNECTED;
    in.rtp_counter = 20;
    in.udp_cmd_counter = 0;
    in.pin_p5 = true;
    in.radio_on = false;
    in.ping_state = STATUS_PING_OFF;
    in.ddns_code = 1;
    size_t n = status_page_build(page, sizeof page, &in);
    CHECK(n > 0);
    CHECK(strncmp(page, "<H3>Status</H3>\n", 16) == 0);
    CHECK(has("<input type=\"submit\" name=\"P\" value=\"Disconnect\">"));
    CHECK(has("<table>\n<tr><td><b>Name</b></td><td><b>Value</b></td></tr>\n<tr><td>P5.2</td><td>On</td></tr>\n"
              "<tr><td>Radio power</td><td>Off</td></tr>\n"
              "<tr><td>Link</td><td>Problem, see the rows below</td></tr>\n"
              "<tr><td>SIP session</td><td>Connected</td></tr>\n"
              "<tr><td>Last link error</td><td>None</td></tr>\n"
              "<tr><td>Audio stream (RTP)</td><td>Stalled (20)</td></tr>\n"
              "<tr><td>Command channel (UDP)</td><td>Error (0)</td></tr>\n"));
    const char *order[] = {"SIP send timeout", "Receive jitter buffer", "Receive jitter delay", "Dual receive",
                           "Audio packet size in use", "Audio quality in use", "SIP port, outgoing", "SIP port, incoming",
                           "Audio port, outgoing", "Audio port, incoming", "Command port, outgoing",
                           "Command port, incoming", "Public SIP port", "Public audio port", "Public command port",
                           "Peer IP address", "Input 1", "Input 2", "Output 0", "Output 1", "Output 2"};
    long last = -1;
    for (size_t i = 0; i < sizeof order / sizeof order[0]; ++i) {
        long p = pos(order[i]);
        CHECK(p > last);
        last = p;
    }
    CHECK(pos("Input 0") < 0);   /* panels only */
    CHECK(pos("Dynamic DNS") < 0 && has("Dynamic DNS <a href=\"/latestDynDNSMsg\" target=\"main\">status</a></td><td>OK</td></tr>\n"));
    CHECK(pos("Watchdog ping") > last);
    CHECK(pos("DNS lookup") > pos("Watchdog ping"));
    CHECK(pos("Active profile") > pos("DNS lookup"));
    CHECK(pos("PTT") > pos("Active profile"));
    CHECK(pos("Antenna switch") > pos("PTT"));
    CHECK(pos("Common network settings") > pos("Antenna switch"));
    CHECK(strcmp(page + strlen(page) - 13, "</table><br>\n") == 0);
    CHECK(has("<tr><td>Antenna switch</td><td>Not connected</td></tr>\n"));
}

static void test_panel_rows_and_button(void)
{
    struct status_page_input in = base(true);
    in.sip_state = STATUS_SIP_IDLE;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<input type=\"submit\" name=\"P\" value=\"Connect\">"));
    CHECK(has("<tr><td>P5.4</td><td>Off</td></tr>\n"));
    CHECK(pos("P5.2") < 0);
    CHECK(has("<tr><td>Link</td><td>Disconnected</td></tr>\n"));
    CHECK(has("<tr><td>Audio stream (RTP)</td><td>Disconnected</td></tr>\n"));
    CHECK(has("<tr><td>Command channel (UDP)</td><td>Disconnected</td></tr>\n"));
    CHECK(pos("Input 0") > 0);
    CHECK(pos("Antenna switch") < 0);
    CHECK(pos("Watchdog ping") < 0);
    CHECK(pos("Audio packet size in use") < 0);

    /* the button depends on the program mode on a panel */
    for (uint8_t mode = 0; mode < 20; ++mode) {
        in.program_mode = mode;
        bool want = mode == 0 || mode == 1 || mode == 3 || mode == 4 || mode == 11;
        CHECK_EQ_INT(want, status_page_has_button(&in));
    }
    /* a radio only gets "Disconnect", and not in mode 11 */
    struct status_page_input radio = base(false);
    CHECK(!status_page_has_button(&radio));
    radio.sip_state = STATUS_SIP_CONNECTED;
    CHECK(status_page_has_button(&radio));
    radio.program_mode = 11;
    CHECK(!status_page_has_button(&radio));
}

static void test_conditional_rows(void)
{
    struct status_page_input in = base(false);
    in.sip_state = STATUS_SIP_CONNECTED;
    in.rtp_counter = 59;
    in.udp_cmd_counter = 5;
    in.audio_quality = 100;
    in.audio_quality_name = "name";
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Link</td><td>OK</td></tr>\n"));
    CHECK(has("<tr><td>Audio stream (RTP)</td><td>Excellent (59)</td></tr>\n"));
    CHECK(has("<tr><td>Command channel (UDP)</td><td>OK (5)</td></tr>\n"));
    CHECK(has("<tr><td>Audio quality in use</td><td>name</td></tr>\n"));
    in.rtp_counter = 58;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Link</td><td>Problem, see the rows below</td></tr>\n"));
    CHECK(has("<tr><td>Audio stream (RTP)</td><td>Stalled (58)</td></tr>\n"));
    in.rtp_counter = 0;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Audio stream (RTP)</td><td>Error (0)</td></tr>\n"));
    in.audio_quality = -3;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Audio quality in use</td><td>-3</td></tr>\n"));

    /* external IP and NAT only when configured */
    CHECK(pos("Public IP address") < 0 && pos("NAT type") < 0);
    in.external_ip = "9.9.9.9";
    in.nat_known = true;
    in.nat_type_name = "Symmetric";
    status_page_build(page, sizeof page, &in);
    CHECK(pos("Public IP address") > 0 && pos("NAT type") > pos("Public IP address") &&
          pos("SIP port, outgoing") > pos("NAT type"));

    /* SIP state and error codes outside the table */
    in.sip_state = 4;
    in.sip_error = 9;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>SIP session</td><td>Unknown state (4)</td></tr>\n"));
    CHECK(has("<tr><td>Last link error</td><td>Unknown code (9)</td></tr>\n"));
    in.sip_state = STATUS_SIP_CONNECT_REQUEST;
    in.sip_error = 1;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>SIP session</td><td>Connecting</td></tr>\n"));
    CHECK(has("<tr><td>Last link error</td><td>Error: link timeout</td></tr>\n"));
    in.sip_state = STATUS_SIP_ERROR;
    in.sip_error = 2;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>SIP session</td><td>Error</td></tr>\n"));
    CHECK(has("<tr><td>Last link error</td><td>Error in the SIP session</td></tr>\n"));
}

static void test_peer_mac_and_escaping(void)
{
    struct status_page_input in = base(false);
    in.other_party_ip[0] = 10;
    in.other_party_ip[3] = 7;
    in.peer_agent = "RRC1258-001ec0a8bbcc Mode=18";
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Peer IP address</td><td>10.0.0.7</td></tr>\n"));
    CHECK(has("<tr><td>Peer MAC address</td><td>00:1e:c0:a8:bb:cc</td></tr>\n"));
    in.peer_agent = "RRC1258-abc";   /* first character not a digit */
    status_page_build(page, sizeof page, &in);
    CHECK(pos("Peer MAC address") < 0);
    in.peer_agent = "RRC1258-0123";  /* shorter than 12 */
    status_page_build(page, sizeof page, &in);
    CHECK(pos("Peer MAC address") < 0);
    /* only the first character is checked, the rest is shown as it is, escaped */
    in.peer_agent = "RRC1258-0<script>xxy";
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Peer MAC address</td><td>0&#60;:sc:ri:pt:&#62;x:xy</td></tr>\n"));
    CHECK(!has("<script>"));
    in.dns_status = "Error, failed to resolve <x>!";
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>DNS lookup</td><td>Error, failed to resolve &#60;x&#62;!</td></tr>\n"));
}

static void test_radio_only_rows(void)
{
    struct status_page_input in = base(false);
    in.ddns_code = 0;
    in.ping_state = STATUS_PING_UNKNOWN;
    status_page_build(page, sizeof page, &in);
    CHECK(has("</a></td><td>Unknown</td></tr>\n"));
    CHECK(has("<tr><td>Watchdog ping</td><td>No result yet</td></tr>\n"));
    in.ddns_code = 7;
    in.ping_state = STATUS_PING_OK;
    in.ping_ms = 12;
    in.antenna_connected = true;
    in.antenna_ip[0] = 192;
    in.antenna_ip[1] = 168;
    in.antenna_ip[2] = 1;
    in.antenna_ip[3] = 9;
    in.antenna_port = 4000;
    in.common_network = true;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<td>Error (code 7)</td></tr>\n"));
    CHECK(has("<td>OK, 12 ms</td></tr>\n"));
    CHECK(has("<tr><td>Antenna switch</td><td>192.168.1.9:4000</td></tr>\n"));
    CHECK(has("<tr><td>Common network settings</td><td>Yes</td></tr>\n"));
    in.ping_state = STATUS_PING_ERROR;
    status_page_build(page, sizeof page, &in);
    CHECK(has("<tr><td>Watchdog ping</td><td>Error</td></tr>\n"));
    in.ping_state = 9;
    status_page_build(page, sizeof page, &in);
    CHECK(pos("Watchdog ping") < 0);
    CHECK_EQ_INT(0, status_page_build(page, 100, &in));
}

static void test_fixed_texts(void)
{
    CHECK_EQ_STR("<H3>Status</H3>\n", FW_WF_STATUS_OPEN);
    CHECK_EQ_STR("<tr><td><b>Name</b></td><td><b>Value</b></td></tr>\n", FW_WF_STATUS_TABLE_OPEN);
}

int main(void)
{
    RUN(test_captions);
    RUN(test_radio_order);
    RUN(test_panel_rows_and_button);
    RUN(test_conditional_rows);
    RUN(test_peer_mac_and_escaping);
    RUN(test_radio_only_rows);
    RUN(test_fixed_texts);
    return test_report("status_page");
}
