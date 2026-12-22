/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Glue tests: every program mode 0..19 is installed through radioctrl_select_mode and its entry points
 * run through the adapters. */
#include <stdbool.h>
#include <string.h>

#include "radio/modes_d.h"
#include "radio/radio_modes.h"
#include "test.h"

struct fake {
    uint8_t call;
    bool net_up;
    bool pin[RC_PIN_COUNT];
    bool in0_high;
    bool usb_ptt;
    char info[16];       /* argument of the last SIP command */
    int pin_writes[RC_PIN_COUNT];
    int configure_outputs;
    int com0_reads;
    uint8_t com0_in[64];
    size_t com0_in_len, com0_in_pos;
    int sends;
    uint8_t last[64];
    size_t last_len;
    int radio_tx_bytes;
    uint8_t com1[64];
    size_t com1_len;
    int com2_bytes;
    int cmds;
    int last_cmd;
    int audio_calls;
    int logs;
    char last_log[96];
    int leds;
    int pulse_capture_init;
    int mute_seq_to_pulse;
    int speaker_mutes;
    int sends_at_last_cmd;   /* UDP sends made before the last SIP command (event order) */
};

static bool f_net(void *c) { return ((struct fake *)c)->net_up; }
static uint8_t f_call(void *c) { return ((struct fake *)c)->call; }
static bool f_open(void *c, enum radioctrl_sock s, uint16_t p) { (void)c; (void)s; (void)p; return true; }
static bool f_send(void *c, enum radioctrl_sock s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    (void)s; (void)ip; (void)port;
    ++f->sends;
    f->last_len = n < sizeof f->last ? n : sizeof f->last;
    memcpy(f->last, d, f->last_len);
    return true;
}
static void f_gw(void *c, enum radioctrl_pin p, bool v)
{
    struct fake *f = c;
    f->pin[p] = v;
    ++f->pin_writes[p];
}
static bool f_gr(void *c, enum radioctrl_pin p) { return ((struct fake *)c)->pin[p]; }
static void f_comw(void *c, enum radioctrl_com com, const uint8_t *d, size_t n)
{
    struct fake *f = c;

    if (com == RC_COM1) {
        f->com1_len = n < sizeof f->com1 ? n : sizeof f->com1;
        memcpy(f->com1, d, f->com1_len);
    } else if (com == RC_COM2) {
        f->com2_bytes += (int)n;
    }
}
static void f_rtb(void *c) { (void)c; }
static void f_rtbyte(void *c, uint8_t b) { (void)b; ++((struct fake *)c)->radio_tx_bytes; }
static void f_rte(void *c) { (void)c; }
static void f_kascii(void *c, const uint8_t *m, size_t n) { (void)c; (void)m; (void)n; }
static void f_ktimed(void *c, const uint8_t e[8], bool b) { (void)c; (void)e; (void)b; }
static void f_fsk(void *c, uint8_t x) { (void)c; (void)x; }
static void f_mute_seq(void *c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; }
static void f_spk(void *c, bool m) { (void)m; ++((struct fake *)c)->speaker_mutes; }
static void f_info(void *c, const char *t) { (void)c; (void)t; }
static void f_disc(void *c) { (void)c; }
static void f_resolve(void *c, const char *n) { (void)c; (void)n; }
static bool f_resolved(void *c, uint8_t ip[4]) { (void)c; (void)ip; return false; }
static void f_reset(void *c, uint32_t d, uint8_t r) { (void)c; (void)d; (void)r; }
static void f_ptt(void *c, bool on, bool k) { (void)c; (void)on; (void)k; }
static bool f_take(void *c, const uint8_t **d, size_t *n) { (void)c; (void)d; (void)n; return false; }
static void f_ext(void *c) { (void)c; }
static void f_cfg(void *c) { ++((struct fake *)c)->configure_outputs; }
static void f_status(void *c, uint16_t p) { (void)c; (void)p; }
static void f_log(void *c, uint8_t tag, const char *l)
{
    (void)tag;
    struct fake *f = c;
    ++f->logs;
    strncpy(f->last_log, l, sizeof f->last_log - 1);
}

static int h_com0(void *c)
{
    struct fake *f = c;
    ++f->com0_reads;
    return f->com0_in_pos < f->com0_in_len ? f->com0_in[f->com0_in_pos++] : -1;
}
static bool h_ready(void *c) { (void)c; return true; }
static int h_sipcmd(void *c, int cmd, const char *a)
{
    struct fake *f = c;
    ++f->cmds;
    f->last_cmd = cmd;
    f->sends_at_last_cmd = f->sends;
    (void)snprintf(f->info, sizeof f->info, "%s", a != NULL ? a : "");
    return f->call;
}
static void h_setcall(void *c, int s) { ((struct fake *)c)->call = (uint8_t)s; }
static void h_audio(void *c, int q) { (void)q; ++((struct fake *)c)->audio_calls; }
static void h_led(void *c, unsigned i, uint16_t p) { (void)i; (void)p; ++((struct fake *)c)->leds; }
static bool h_pin(void *c, enum radio_modes_pin p) { return p == RADIO_MODES_PIN_IN0 && ((struct fake *)c)->in0_high; }
static void h_pinw(void *c, enum radio_modes_pin p, bool v) { (void)c; (void)p; (void)v; }
static void h_txd(void *c, bool on) { (void)c; (void)on; }
static bool h_false(void *c) { (void)c; return false; }
static bool h_usb_ptt(void *c) { return ((struct fake *)c)->usb_ptt; }
static void h_void(void *c) { (void)c; }
static void h_pulse(void *c, const uint8_t *s, size_t n, uint8_t e) { (void)s; (void)n; (void)e; ++((struct fake *)c)->mute_seq_to_pulse; }
static void h_pulse_ptt(void *c, bool on) { (void)c; (void)on; }
static void h_capture(void *c) { ++((struct fake *)c)->pulse_capture_init; }
static void h_wpm(void *c, uint8_t w) { (void)c; (void)w; }

static void setup(struct radio_modes *rm, struct fake *f, uint8_t mode, bool panel)
{
    struct radioctrl_config cfg;
    struct radioctrl_hal rh;
    struct radio_modes_hal mh;
    struct radio_modes_settings set;

    memset(f, 0, sizeof *f);
    f->call = 2;
    f->net_up = true;
    memset(&cfg, 0, sizeof cfg);
    cfg.mode = mode;
    cfg.control_panel = panel;
    cfg.cmd_port = 13002;
    strcpy(cfg.sip_contact, "10.0.0.2");
    memset(&rh, 0, sizeof rh);
    rh.ctx = f;
    rh.network_up = f_net; rh.call_state = f_call; rh.udp_open = f_open; rh.udp_send = f_send;
    rh.gpio_write = f_gw; rh.gpio_read = f_gr; rh.com_write = f_comw;
    rh.radio_tx_begin = f_rtb; rh.radio_tx_byte = f_rtbyte; rh.radio_tx_end = f_rte;
    rh.keyer_ascii = f_kascii; rh.keyer_timed_event = f_ktimed; rh.fsk_push = f_fsk;
    rh.mute_sequence = f_mute_seq; rh.speaker_mute = f_spk; rh.sip_send_info = f_info;
    rh.sip_disconnect = f_disc; rh.resolve_name = f_resolve; rh.resolve_result = f_resolved;
    rh.request_reset = f_reset; rh.ptt_set = f_ptt; rh.mute_sequence_take = f_take;
    rh.send_ext_inputs = f_ext; rh.reset_ext_inputs = f_ext; rh.queue_ext_inputs = f_ext; rh.mute_sequence_clear = f_ext; rh.configure_outputs = f_cfg;
    rh.status_led = f_status; rh.log = f_log;
    memset(&mh, 0, sizeof mh);
    mh.ctx = f;
    mh.com0_read = h_com0; mh.system_ready = h_ready; mh.sip_command = h_sipcmd;
    mh.set_call_state = h_setcall; mh.audio_set_coding = h_audio; mh.led_set = h_led;
    mh.pin_read = h_pin; mh.pin_write = h_pinw; mh.com0_txd_enable = h_txd; mh.ptt_input = h_false;
    mh.fsk_active = h_false; mh.usb_ptt = h_usb_ptt; mh.com0_flush_rx = h_void; mh.pulse_play = h_pulse;
    mh.pulse_ptt_frame = h_pulse_ptt; mh.pulse_capture_init = h_capture; mh.tone_playing = h_false;
    mh.tone_stop = h_void; mh.keyer_speed_set = h_wpm;
    memset(&set, 0, sizeof set);
    set.com0_baud = 38400;
    set.com2_baud = 9600;
    radio_modes_init(rm, &cfg, &rh, &mh, &set);
    rm->rc.ready = true;
}

static const bool POWER_LINE[RADIOCTRL_MODE_COUNT] = {
    [1] = true, [3] = true, [4] = true, [6] = true, [13] = true, [15] = true, [16] = true, [19] = true};

static void select_every_mode(void)
{
    for (uint8_t mode = 0; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        for (int panel = 0; panel < 2; ++panel) {
            static struct radio_modes rm;
            struct fake f;
            const struct radioctrl_mode_handlers *h = radio_modes_table()[mode];

            setup(&rm, &f, mode, panel != 0);
            CHECK(h != NULL);
            radio_modes_select(&rm);
            CHECK_EQ_INT((int)radio_modes_group_of(mode), (int)rm.group);
            CHECK(rm.rc.mode.poll == h->poll);
            CHECK(rm.rc.mode.periodic == h->periodic);
            CHECK(rm.rc.mode.sip_data == h->sip_data);
            CHECK(rm.rc.mode.init == h->init);
            CHECK(rm.rc.mode.poll != NULL && rm.rc.mode.periodic != NULL && rm.rc.mode.sip_data != NULL);
            CHECK_EQ_INT(POWER_LINE[mode], rm.rc.mode.drive_power_line);
            /* radio side: the shared power-line setup ran once, on top of any mode extras */
            CHECK_EQ_INT((POWER_LINE[mode] && !panel) ? 1 : 0, f.configure_outputs >= 1 ? 1 : 0);
            if (POWER_LINE[mode] && !panel)
                CHECK(!f.pin[RC_PIN_POWER_P130]);
            if (mode == 9)
                CHECK_EQ_INT(1, f.pulse_capture_init);

            /* every entry point runs without touching a missing HAL function */
            rm.rc.ready = true;
            rm.rc.mode.poll(&rm.rc);
            rm.rc.mode.periodic(&rm.rc);
            rm.rc.mode.sip_data(&rm.rc, "Dummy");
            if (rm.rc.mode.tick_10ms != NULL)
                rm.rc.mode.tick_10ms(&rm.rc);
            if (rm.rc.mode.on_comm_timeout != NULL)
                rm.rc.mode.on_comm_timeout(&rm.rc);
            radio_modes_tick_1ms(&rm);
        }
    }
}

static void handlers_are_distinct_per_mode(void)
{
    /* modes of one group share the adapters but the table must hand out the right power-line variant */
    CHECK(radio_modes_table()[0]->poll == radio_modes_table()[1]->poll);
    CHECK(radio_modes_table()[0]->poll != radio_modes_table()[5]->poll);
    CHECK(radio_modes_table()[5]->poll != radio_modes_table()[10]->poll);
    CHECK(radio_modes_table()[10]->poll != radio_modes_table()[15]->poll);
    CHECK(radio_modes_table()[2]->on_comm_timeout != NULL);
    CHECK(radio_modes_table()[6]->on_comm_timeout != NULL);
    CHECK(radio_modes_table()[14]->on_comm_timeout != NULL);
    CHECK(radio_modes_table()[3]->on_comm_timeout == NULL);
}

static void unknown_mode_installs_nothing(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, RADIOCTRL_MODE_COUNT, false);
    radio_modes_select(&rm);
    CHECK(rm.rc.mode.poll == NULL);
    CHECK_EQ_INT(RADIO_MODES_GROUP_NONE, rm.group);
    CHECK(f.logs > 0);
    CHECK(strstr(f.last_log, "unknown program mode") != NULL);
    CHECK(radio_modes_group_of(RADIOCTRL_MODE_COUNT) == RADIO_MODES_GROUP_NONE);
    CHECK(radio_modes_group_of(MODES_D_CTRL) == RADIO_MODES_GROUP_D);
}

/* The handlers must reach the module that owns the mode, through the right HAL. */
static void mode0_poll_forwards_serial_byte_as_datagram(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 0, false);
    radio_modes_select(&rm);
    radioctrl_open(&rm.rc);
    radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
    radioctrl_set_tx_port(&rm.rc, 13002);
    f.com0_in[0] = 0x41;
    f.com0_in_len = 1;
    rm.rc.mode.poll(&rm.rc);
    CHECK_EQ_INT(1, f.sends);
    CHECK_EQ_INT(2, (int)f.last_len);
    CHECK_EQ_INT(0x00, f.last[0]);
    CHECK_EQ_INT(0x41, f.last[1]);
}

static void group_c_and_d_poll_read_com0(void)
{
    for (uint8_t mode = 10; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, mode, false);
        radio_modes_select(&rm);
        f.com0_reads = 0;
        rm.rc.mode.poll(&rm.rc);
        /* mode 15 reads COM0 only in its framed 19200 baud variant */
        if (mode != 15)
            CHECK(f.com0_reads > 0);
    }
}

/* One byte is both the remote hang-up flag of modes 2/15/16 and the slow-filtered power pin of the core. */
static void shared_byte_3c9(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 15, true);
    radio_modes_select(&rm);
    /* "RemoteDisconnect" over SIP: module raises the flag, core view sees the same byte */
    rm.rc.mode.sip_data(&rm.rc, "RemoteDisconnect");
    CHECK(rm.rc.power_filtered != 0);
    CHECK(rm.rc.connect_phase == 2);
    /* the periodic handler in call hangs up exactly once the hold-off is over, then audio-up clears it */
    for (int i = 0; i < 40; ++i)
        rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_INT(0, rm.rc.power_filtered);
}

static void comm_timeout_extras(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 2, false);
    radio_modes_select(&rm);
    f.pin[RC_PIN_RADIO_PTT] = true;
    rm.rc.mode.on_comm_timeout(&rm.rc);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);

    setup(&rm, &f, 6, false);
    radio_modes_select(&rm);
    f.pin[RC_PIN_RADIO_PTT] = true;
    f.pin[RC_PIN_POWER_P130] = true;
    rm.rc.mode.on_comm_timeout(&rm.rc);
    CHECK(!f.pin[RC_PIN_RADIO_PTT] && !f.pin[RC_PIN_POWER_P130]);

    setup(&rm, &f, 14, false);
    radio_modes_select(&rm);
    f.radio_tx_bytes = 0;
    rm.rc.mode.on_comm_timeout(&rm.rc);
    CHECK_EQ_INT(8, f.radio_tx_bytes); /* "PS0;" twice */

    f.radio_tx_bytes = 0;
    rm.env.leave_radio_on = true;      /* read live, no new select */
    rm.rc.mode.on_comm_timeout(&rm.rc);
    CHECK_EQ_INT(0, f.radio_tx_bytes);
}

/* OpenRRC option "leave radio on": it reaches the module of every mode that offers it, and PTT still drops with the call. */
static void leave_radio_on_reaches_the_modes(void)
{
    static struct radio_modes rm;
    struct fake f;

    CHECK(!radio_modes_can_leave_on(RADIOCTRL_MODE_COUNT));
    CHECK(!radio_modes_can_leave_on(255));
    for (uint8_t mode = 0; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        const bool offered = mode == 1 || mode == 2 || mode == 3 || mode == 4 || mode == 10 || mode == 12 || mode == 14 ||
                             mode == 15 || mode == 16 || mode >= 18;
        CHECK_EQ_INT(offered, radio_modes_can_leave_on(mode));
        setup(&rm, &f, mode, false);
        rm.env.leave_radio_on = true;
        radio_modes_select(&rm);
        radio_modes_ptt(&rm, 1, mode != 2 && mode != 12);
        f.pin[RC_PIN_RADIO_PTT] = mode != 11;
        radio_modes_call_ended(&rm);
        CHECK(rm.rc.mute_flag == 0 && !rm.rc.tx_flag);
        if (mode != 2 && mode != 12 && !(mode == 7 && rm.rc.ic2725_flag))
            CHECK_EQ_INT(mode == 11, f.pin[RC_PIN_RADIO_PTT]);
    }
}

static void wake_consumes_latches(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 4, true);
    radio_modes_select(&rm);
    rm.rc.power_on_request = true;
    CHECK(radio_modes_wake(&rm));
    CHECK(!rm.rc.power_on_request);
    CHECK(!radio_modes_wake(&rm));
    rm.rc.disconnect_request = true;
    CHECK(radio_modes_wake(&rm));
    setup(&rm, &f, 0, true);
    radio_modes_select(&rm);
    rm.rc.power_on_request = true;
    CHECK(!radio_modes_wake(&rm)); /* mode 0: web latch only */
    setup(&rm, &f, 5, true);
    radio_modes_select(&rm);
    rm.rc.disconnect_request = true;
    CHECK(!radio_modes_wake(&rm)); /* modes 5..9 other than 6/7: result 0 (default branch) */
}

static const uint8_t PEER_IP[4] = {10, 0, 0, 2};

/* Radio commands of anybody but the other end of the call do nothing, in every mode: no CAT, no send port. */
static void udp_rx_hears_the_peer_only(void)
{
    static struct radio_modes rm;
    struct fake f;
    static const uint8_t stranger[4] = {10, 0, 0, 3};
    const uint8_t cat[] = {0x00, 'T', 'X', ';'};

    for (uint8_t mode = 0; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        setup(&rm, &f, mode, false);
        radio_modes_select(&rm);
        radioctrl_set_peer(&rm.rc, PEER_IP);
        rm.rc.tx_port = 13002;
        f.radio_tx_bytes = 0;
        f.com2_bytes = 0;
        radio_modes_udp_rx(&rm, cat, sizeof cat, stranger, 666);
        f.call = 0;   /* no call: not even the last peer */
        radio_modes_udp_rx(&rm, cat, sizeof cat, PEER_IP, 667);
        CHECK_EQ_INT(0, f.radio_tx_bytes);
        CHECK_EQ_INT(0, f.com2_bytes);
        CHECK_EQ_INT(13002, rm.rc.tx_port);
        CHECK_EQ_INT(0, radioctrl_cmd_activity(&rm.rc));
    }
}

static void udp_rx_routes_by_group(void)
{
    static struct radio_modes rm;
    struct fake f;
    const uint8_t keepalive[6] = {RC_MSG_KEEPALIVE, 'D', 'u', 'm', 'm', 'y'};

    for (uint8_t mode = 0; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        setup(&rm, &f, mode, false);
        radio_modes_select(&rm);
        radioctrl_set_peer(&rm.rc, PEER_IP);
        radio_modes_udp_rx(&rm, keepalive, sizeof keepalive, PEER_IP, 13002);
        CHECK_EQ_INT(0, f.sends);
    }
}

/* Peer announcement: modes 10 and 14 hand over to the mode 4 handlers. */
static uint8_t com2_set_value;
static bool com2_set_apply;
static int com2_set_calls;
static void h_com2_set(void *c, uint8_t mode, bool apply)
{
    (void)c;
    com2_set_value = mode;
    com2_set_apply = apply;
    ++com2_set_calls;
}

static void peer_fallback_takes_over_serial(void)
{
    static struct radio_modes rm;
    struct fake f;
    const char frame[] = "FA;";

    setup(&rm, &f, 10, false);
    rm.hal.com2_mode_set = h_com2_set;
    com2_set_calls = 0;
    radio_modes_select(&rm);
    radioctrl_open(&rm.rc);
    radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
    radioctrl_set_tx_port(&rm.rc, 13002);

    memcpy(f.com0_in, frame, 3);
    f.com0_in_len = 3;
    rm.rc.mode.poll(&rm.rc);
    CHECK(!rm.fallback_a.cat_reply_seen); /* mode 10 handled it */

    radio_modes_peer_announce(&rm, false, 10); /* an RRC in mode 10 */
    CHECK(!peer_fallback_active(&rm.peer));
    CHECK_EQ_INT(9, rm.rc.cfg.com2_function);
    CHECK_EQ_INT(9, com2_set_value);
    CHECK(com2_set_apply);

    radio_modes_peer_announce(&rm, false, 4); /* an RRC in mode 4 */
    CHECK(peer_fallback_active(&rm.peer));
    CHECK_EQ_INT(4, rm.rc.cfg.com2_function);
    CHECK_EQ_INT(4, com2_set_value);
    CHECK_EQ_INT(2, com2_set_calls);
    CHECK(strstr(f.last_log, "R-> mode 10/14, peer user agent RRC [4]") != NULL);
    f.com0_in_pos = 0;
    f.sends = 0;
    rm.rc.mode.poll(&rm.rc);
    CHECK(rm.fallback_a.cat_reply_seen);
    CHECK_EQ_INT(1, f.sends);
    CHECK_EQ_INT(0x00, f.last[0]);
    CHECK(memcmp(&f.last[1], "FA;", 3) == 0);

    radio_modes_peer_announce(&rm, false, 10); /* back to a normal peer */
    rm.fallback_a.cat_reply_seen = false;
    f.com0_in_pos = 0;
    rm.rc.mode.poll(&rm.rc);
    CHECK(!rm.fallback_a.cat_reply_seen);
}

static void peer_fallback_periodic_and_udp(void)
{
    static struct radio_modes rm;
    struct fake f;
    const uint8_t datagram[] = {0x00, 'M', 'D'};

    setup(&rm, &f, 14, false);
    radio_modes_select(&rm);
    radioctrl_open(&rm.rc);
    radio_modes_peer_announce(&rm, true, PEER_MODE_UNKNOWN); /* a nano / PC client */
    CHECK_EQ_STR("R-> mode 10/14, peer user agent PC [255]", f.last_log);
    CHECK(rm.peer.peer_flag);

    f.radio_tx_bytes = 0;
    radioctrl_set_peer(&rm.rc, PEER_IP);
    radio_modes_udp_rx(&rm, datagram, sizeof datagram, PEER_IP, 13002);
    CHECK_EQ_INT(3, f.radio_tx_bytes); /* mode 4 adds the terminator: MD; */
    CHECK_EQ_INT(13002, rm.rc.tx_port);

    rm.rc.mode.periodic(&rm.rc); /* in call: radio up */
    f.call = 0;
    f.radio_tx_bytes = 0;
    rm.rc.mode.periodic(&rm.rc); /* hang-up: mode 14 power-off strings, twice; the peer flag selects COM2 */
    CHECK_EQ_INT(8, f.com2_bytes);
    CHECK_EQ_INT(0, f.radio_tx_bytes);

}

/* Modes 10/14 and the mode 4 fallback work on the same bytes: the COM0 line buffer and its length, the radio-up flag,
 * the want-call byte and the panel traffic mark. A peer announcement in the middle of a line or of a call must not lose them. */
static void peer_fallback_shares_firmware_bytes(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 10, false);
    radio_modes_select(&rm);
    radioctrl_open(&rm.rc);
    radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
    radioctrl_set_tx_port(&rm.rc, 13002);

    /* a half received line in mode 10's buffer is finished by the mode 4 handler */
    f.com0_in[0] = 'F';
    f.com0_in[1] = 'A';
    f.com0_in_len = 2;
    rm.rc.mode.poll(&rm.rc);
    CHECK_EQ_INT(2, rm.m.c.rx_len);
    radio_modes_peer_announce(&rm, false, 4);
    f.com0_in[0] = '1';
    f.com0_in[1] = ';';
    f.com0_in_len = 2;
    f.com0_in_pos = 0;
    f.sends = 0;
    rm.rc.mode.poll(&rm.rc);
    CHECK_EQ_INT(1, f.sends);
    CHECK(memcmp(&f.last[1], "FA1;", 4) == 0);
    CHECK_EQ_INT(0, rm.m.c.rx_len);

    /* the radio was switched on by mode 10's own handler; the mode 4 hang-up clears the shared flag */
    rm.m.c.radio_flag = true;
    rm.m.c.want_call = true;
    f.call = 0;
    rm.rc.mode.periodic(&rm.rc);
    CHECK(!rm.m.c.radio_flag);

    /* and the other way round: the mode 4 handler raises it, mode 10's view follows */
    f.call = 2;
    rm.rc.mode.periodic(&rm.rc);
    CHECK(rm.m.c.radio_flag);
}

/* Modes 3/4 panel: the 8 V mirror reports the IN0 contact as PTT only when "IN0 mode" is PTT and the pin is low. */
static void panel_in0_mode_selects_the_ptt_contact(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 4, true);
    radio_modes_select(&rm);
    f.in0_high = true;
    rm.rc.cfg.in0_mode = RC_IN0_PTT;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOff", f.info);              /* contact open: the first report is the idle level */

    f.in0_high = false;
    rm.rc.cfg.in0_mode = RC_IN0_KEYER;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_INT(1, f.cmds);                    /* contact closed but not a PTT input: no change */

    rm.rc.cfg.in0_mode = RC_IN0_PTT;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOn", f.info);
}

/* The USB RTS PTT latch is the second PTT term of the 8 V mirror; it is read live. */
static void panel_usb_rts_ptt_reports_8v_on(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 4, true);
    radio_modes_select(&rm);
    f.in0_high = true;
    rm.rc.cfg.in0_mode = RC_IN0_KEYER;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOff", f.info);

    f.usb_ptt = true;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOn", f.info);

    f.usb_ptt = false;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOff", f.info);
}

/* The panel's 8V report stores its state in the PTT byte, which rtp_send and status.htm read;
 * the transmit shadow is not written there. */
static void panel_8v_report_sets_the_ptt_byte(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 18, true);
    radio_modes_select(&rm);
    f.in0_high = true;
    rm.rc.cfg.in0_mode = RC_IN0_KEYER;
    rm.rc.mode.periodic(&rm.rc);
    f.usb_ptt = true;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOn", f.info);
    CHECK_EQ_INT(1, rm.rc.mute_flag);
    CHECK(!rm.rc.tx_flag);
    CHECK(radioctrl_ptt_on(&rm.rc));
    f.usb_ptt = false;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_INT(0, rm.rc.mute_flag);
    CHECK(!radioctrl_ptt_on(&rm.rc));
}

/* The "Last link error" byte of status.htm: a communication timeout stores 1 when it is 0; a mode handler that
 * shows its error LED stores 2 when it is 0 and clears it to 0. A 1 survives a pass in which the module keeps its LED on. */
static void error_byte_takes_the_firmware_values(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 7, false);
    radio_modes_select(&rm);
    rm.rc.comm_lost_led = 1;                                   /* as a communication timeout leaves it */
    radio_modes_ptt(&rm, 1, false);                            /* enters and leaves group B, LED untouched */
    CHECK_EQ_INT(1, rm.rc.comm_lost_led);
    rm.rc.mode.sip_data(&rm.rc, "8VOff");                      /* every SIP radio-data entry clears the error blink */
    CHECK_EQ_INT(0, rm.rc.comm_lost_led);
}

/* Mode 1 panel in call state 6 (SIP error): the CI-V loop stores 2 into the error byte on every pass, also over the 1 a communication
 * timeout left there. */
static void mode1_panel_sip_error_stores_2_over_a_timeout(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 1, true);
    radio_modes_select(&rm);
    f.call = 6;
    rm.rc.comm_lost_led = 1;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_INT(2, rm.rc.comm_lost_led);
}

/* Modes 18 and 19, panel, call state 6: the error byte becomes 2 on every pass, also over the 1 a
 * communication timeout left there (the radio unit stores 2 only when it is 0). */
static void modes_18_19_panel_sip_error_stores_2_over_a_timeout(void)
{
    static const uint8_t modes[] = {18, 19};

    for (size_t i = 0; i < sizeof modes; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, modes[i], true);
        radio_modes_select(&rm);
        f.call = 6;
        rm.rc.comm_lost_led = 1;
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(2, rm.rc.comm_lost_led);
    }
}

/* The radio unit keeps the 1 of a timeout in call state 6 (modes 18 and 19 store 2 only over a 0). */
static void modes_18_19_radio_sip_error_keeps_a_timeout(void)
{
    static const uint8_t modes[] = {18, 19};

    for (size_t i = 0; i < sizeof modes; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, modes[i], false);
        radio_modes_select(&rm);
        f.call = 6;
        rm.rc.comm_lost_led = 1;
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(1, rm.rc.comm_lost_led);
    }
}

/* Mode 18: the beep-level restore datagram goes out before the 8V synchroniser
 * runs in the same pass. */
static void mode18_beep_restore_precedes_the_8v_report(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 18, false);
    radio_modes_select(&rm);
    radioctrl_open(&rm.rc);
    radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
    radioctrl_set_tx_port(&rm.rc, 13002);
    f.call = 2;
    f.pin[RC_PIN_SENSE_P325] = true;
    rm.m.d.beep_restore = 1;
    rm.m.d.beep_level = '5';
    f.sends = 0;
    f.cmds = 0;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_STR("8VOn", f.info);
    CHECK(f.sends >= 1);
    CHECK_EQ_INT(1, f.sends_at_last_cmd);
}

static void mode18_mirrors_cat_before_translation(void)
{
    static const struct {
        bool panel;
        uint8_t com1, com2, call;
        bool local, remote;
    } cases[] = {
        {false, 11, 9, 2, true, true},
        {false, 11, 9, 0, true, false},
        {false, 11, 4, 2, false, false},
        {false, 7, 9, 2, true, true},
        {false, 7, 9, 0, true, false},
        {false, 6, 9, 2, true, false},
        {false, 4, 9, 2, false, false},
        {true, 6, 9, 2, true, false},
        {true, 6, 4, 2, false, false},
        {true, 7, 9, 2, false, false},
        {true, 11, 9, 2, false, false},
    };
    static const uint8_t reply[] = "ID023;"; /* Consumed by the translator, but mirrored intact. */
    const size_t len = sizeof reply - 1;

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, 18, cases[i].panel);
        rm.set.com1_mode = cases[i].com1;
        rm.rc.cfg.com2_function = cases[i].com2;
        radio_modes_select(&rm);
        radioctrl_open(&rm.rc);
        radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
        radioctrl_set_tx_port(&rm.rc, 13002);
        f.call = cases[i].call;
        f.sends = 0;
        memcpy(f.com0_in, reply, len);
        f.com0_in_len = len;

        rm.rc.mode.poll(&rm.rc);
        CHECK(rm.m.d.sg);
        CHECK_EQ_INT(cases[i].local ? len : 0, f.com1_len);
        if (cases[i].local)
            CHECK(memcmp(f.com1, reply, len) == 0);
        CHECK_EQ_INT(cases[i].remote ? 1 : 0, f.sends);
        if (cases[i].remote) {
            CHECK_EQ_INT(len + 1, f.last_len);
            CHECK_EQ_INT(RC_MSG_COM1, f.last[0]);
            CHECK(memcmp(f.last + 1, reply, len) == 0);
        }
    }
}

/* The 8V synchroniser keeps one byte per side (radio unit, panel) for every caller: the mode 10/14 handlers and
 * the mode 4 functions they hand over to after a peer announcement. A change of handler set in a call neither repeats nor
 * skips an 8V report. The radio-unit pass failed before the shared byte; the panel pass passed already and guards the same
 * rule. */
static void peer_fallback_shares_the_8v_byte(void)
{
    static const bool sides[] = {false, true};

    for (size_t i = 0; i < 2; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, 10, sides[i]);
        radio_modes_select(&rm);
        radioctrl_open(&rm.rc);
        radioctrl_set_peer(&rm.rc, (const uint8_t[4]){10, 0, 0, 2});
        radioctrl_set_tx_port(&rm.rc, 13002);
        f.call = 2;
        f.pin[RC_PIN_SENSE_P325] = true;
        f.cmds = 0;
        rm.rc.mode.periodic(&rm.rc);                     /* mode 10's own pass reports 8V on */
        CHECK_EQ_STR("8VOn", f.info);
        const int after_native = f.cmds;

        radio_modes_peer_announce(&rm, false, 4);       /* the mode 4 functions take over */
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(after_native, f.cmds);             /* no second 8VOn */

        f.pin[RC_PIN_SENSE_P325] = false;
        rm.rc.mode.periodic(&rm.rc);                     /* the fallback reports 8V off */
        CHECK_EQ_STR("8VOff", f.info);
        const int after_fallback = f.cmds;

        radio_modes_peer_announce(&rm, false, 10);      /* back to mode 10's handlers */
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(after_fallback, f.cmds);           /* no second 8VOff */
    }
}

/* Remote PTT on the radio unit: its PTT byte and the shadow take the level itself, 1 or 2
 * (remote PTT with the alternative flag, FSK), and the level is the duplicate filter. rtp_send's radio-side throttle tests
 * the byte for == 1, so 2 must survive the glue. */
static void ptt_level_reaches_the_shared_byte(void)
{
    static const uint8_t MODES[] = {1, 5, 7, 9, 16};

    for (size_t i = 0; i < sizeof MODES; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, MODES[i], false);
        radio_modes_select(&rm);
        radio_modes_ptt(&rm, 2, false);
        CHECK_EQ_INT(2, rm.rc.mute_flag);
        CHECK(rm.rc.tx_flag);
        radio_modes_ptt(&rm, 1, false);
        CHECK_EQ_INT(1, rm.rc.mute_flag);
        radio_modes_ptt(&rm, 0, false);
        CHECK_EQ_INT(0, rm.rc.mute_flag);
        CHECK(!rm.rc.tx_flag);
    }
}

/* The end of a call releases the radio the way each mode needs it, once, and only if it was transmitting. */
static void call_end_releases_the_radio(void)
{
    static struct radio_modes rm;
    struct fake f;

    for (uint8_t mode = 0; mode < RADIOCTRL_MODE_COUNT; ++mode) {
        setup(&rm, &f, mode, false);
        radio_modes_select(&rm);
        const int logs = f.logs;
        radio_modes_call_ended(&rm);
        CHECK_EQ_INT(logs, f.logs);                 /* receiving: nothing is sent */
        radio_modes_ptt(&rm, 1, mode != 2 && mode != 12);   /* those two take no PTT from the keyer */
        f.pin[RC_PIN_RADIO_PTT] = mode != 11;
        radio_modes_call_ended(&rm);
        CHECK_EQ_STR("ptt off: call ended", f.last_log);
        CHECK(rm.rc.mute_flag == 0 && !rm.rc.tx_flag && !rm.rc.ptt_by_keyer && !rm.rc.ptt_by_rtp);
        if (mode != 2 && mode != 12 && !(mode == 7 && rm.rc.ic2725_flag))
            CHECK_EQ_INT(mode == 11, f.pin[RC_PIN_RADIO_PTT]);
        /* the next call can key the radio by audio frames: the keyer does not own the PTT any more */
        radio_modes_ptt(&rm, 1, false);
        CHECK(rm.rc.mute_flag != 0 || rm.rc.tx_flag);
    }
}

/* After a gap in the audio the next frame with the PTT flag keys the radio again. */
static void ptt_resumes_after_an_audio_gap(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 16, false);
    radio_modes_select(&rm);
    radio_modes_ptt(&rm, 1, false);
    CHECK(f.pin[RC_PIN_RADIO_PTT]);
    radio_modes_rtp_timeout(&rm);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
    radio_modes_ptt(&rm, 1, false);
    CHECK(f.pin[RC_PIN_RADIO_PTT]);
}

static void rtp_timeout_releases_the_radio(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 12, false);
    radio_modes_select(&rm);
    rm.rc.tx_flag = true;
    f.radio_tx_bytes = 0;
    radio_modes_rtp_timeout(&rm);
    CHECK_EQ_INT(18, f.radio_tx_bytes); /* the DX-SR8 PTT-off string */
    CHECK(!rm.rc.tx_flag);
    CHECK_EQ_INT(1, f.logs > 0);

    setup(&rm, &f, 4, false);
    radio_modes_select(&rm);
    rm.m.a.ptt_off_pending = true;
    rm.m.a.ptt_off_ticks = 5;
    f.pin[RC_PIN_RADIO_PTT] = true;
    radio_modes_rtp_timeout(&rm);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
    CHECK(!rm.m.a.ptt_off_pending);
    CHECK_EQ_INT(0, rm.m.a.ptt_off_ticks);

    setup(&rm, &f, 12, true); /* a control panel does nothing */
    radio_modes_select(&rm);
    f.radio_tx_bytes = 0;
    radio_modes_rtp_timeout(&rm);
    CHECK_EQ_INT(0, f.radio_tx_bytes);
}

static void peer_announce_is_ignored_on_a_panel(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 10, true);
    radio_modes_select(&rm);
    radio_modes_peer_announce(&rm, true, 4);
    CHECK(!peer_fallback_active(&rm.peer));
}

/* The periodic handlers of modes 5..9 return unless the network and the core are up. */
static void group_b_periodic_waits_for_the_link(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 5, false);
    radio_modes_select(&rm);
    f.net_up = false;
    f.leds = 0;
    rm.rc.mode.periodic(&rm.rc);
    CHECK_EQ_INT(0, f.leds);
    f.net_up = true;
    rm.rc.mode.periodic(&rm.rc);
    CHECK(f.leds > 0);
}

/* Modes 5, 7 and 9 keep the connect request in the byte the core calls connect_phase. */
static void group_b_shares_the_connect_byte(void)
{
    static const uint8_t SHARING[] = {5, 7, 9};

    for (size_t i = 0; i < sizeof SHARING; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, SHARING[i], true);
        radio_modes_select(&rm);
        rm.rc.connect_phase = 3;
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(rm.rc.connect_phase, rm.m.b.conn_req);
    }
}

/* A panel's RemoteDisconnect in a call raises the shared hang-up byte and the connect request for every group B mode. */
static void group_b_remote_disconnect_marks_the_hangup(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 7, true);
    radio_modes_select(&rm);
    rm.rc.mode.sip_data(&rm.rc, "RemoteDisconnect");
    CHECK(rm.m.b.remote_hangup);
    CHECK(rm.rc.power_filtered != 0);
}

/* Group B and A radio units record the PTT level in the transmit memo on an accepted change. */
static void ptt_updates_the_transmit_memo(void)
{
    static const uint8_t MODES[] = {1, 5, 7, 9};

    for (size_t i = 0; i < sizeof MODES; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, MODES[i], false);
        radio_modes_select(&rm);
        radio_modes_ptt(&rm, true, false);
        CHECK(rm.rc.tx_flag);
        radio_modes_ptt(&rm, false, false);
        CHECK(!rm.rc.tx_flag);
    }
}

/* The shared PTT entry cancels the core's delayed release unless the keyer calls it. */
static void ptt_cancels_the_delayed_release(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 15, false);
    radio_modes_select(&rm);
    radioctrl_ptt_delay_arm(&rm.rc);
    CHECK(rm.rc.ptt_off_ticks != 0);
    radio_modes_ptt(&rm, true, false);
    CHECK_EQ_INT(0, rm.rc.ptt_off_ticks);
}

/* Group D drives only P3.26 from the PTT entry; the PTT byte holds 1, or 2 after an FSK start, and an
 * identical level is dropped. A panel ignores the call. */
static void group_d_ptt_drives_only_the_pin(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 16, false);
    radio_modes_select(&rm);
    radio_modes_ptt(&rm, true, false);
    CHECK(f.pin[RC_PIN_RADIO_PTT]);
    CHECK(rm.m.d.ptt_active);
    f.pin_writes[RC_PIN_RADIO_PTT] = 0;
    radio_modes_ptt(&rm, true, false);
    CHECK_EQ_INT(0, f.pin_writes[RC_PIN_RADIO_PTT]);
    radio_modes_ptt(&rm, false, false);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
    CHECK(!rm.m.d.ptt_active);

    setup(&rm, &f, 16, true);
    radio_modes_select(&rm);
    radio_modes_ptt(&rm, true, false);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
}

/* 8VOnFSK is level 2: it passes the duplicate filter even while the plain 8VOn level 1 is keyed. */
static void group_d_fsk_start_is_a_distinct_level(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 16, false);
    radio_modes_select(&rm);
    rm.rc.mode.sip_data(&rm.rc, "8VOn");
    CHECK(f.pin[RC_PIN_RADIO_PTT]);
    f.pin_writes[RC_PIN_RADIO_PTT] = 0;
    rm.rc.mode.sip_data(&rm.rc, "8VOn");
    CHECK_EQ_INT(0, f.pin_writes[RC_PIN_RADIO_PTT]);
    rm.rc.mode.sip_data(&rm.rc, "8VOnFSK");
    CHECK_EQ_INT(1, f.pin_writes[RC_PIN_RADIO_PTT]);
}

/* The mode selection clears P1.30 once (drive_power_line); the module inits must not repeat the write. */
static void power_line_is_cleared_once_on_selection(void)
{
    static const uint8_t MODES[] = {1, 3, 4, 6, 13, 15, 16, 19};

    for (size_t i = 0; i < sizeof MODES; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, MODES[i], false);
        radio_modes_select(&rm);
        CHECK_EQ_INT(1, f.pin_writes[RC_PIN_POWER_P130]);
    }
}

/* RemoteDisconnect in a call raises the wake latch as well; the wake query takes the mode's own wake flag first and
 * leaves the latch for the next query (mode 17 consumes it). */
static void mode17_remote_disconnect_raises_the_wake_latch(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 17, true);
    radio_modes_select(&rm);
    rm.rc.mode.sip_data(&rm.rc, "RemoteDisconnect");
    CHECK(rm.latch_wake);
    CHECK(rm.m.d.wake_flag);
    CHECK(radio_modes_wake(&rm));
    CHECK(rm.latch_wake);
    CHECK(radio_modes_wake(&rm));
    CHECK(!rm.latch_wake);
    CHECK(!radio_modes_wake(&rm));
}

/* The FT-100 / FT-857 control panel asks the wake query only while its hold-off runs or when it may call: in a call with
 * the hold-off at zero a pending request stays pending, and a request seen under a running hold-off stops the countdown. */
static void group_d_wake_query_runs_only_where_the_firmware_calls_it(void)
{
    static const uint8_t MODES[] = {15, 16};

    for (size_t i = 0; i < sizeof MODES; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, MODES[i], true);
        radio_modes_select(&rm);
        rm.rc.ready = true;
        rm.rc.mode.periodic(&rm.rc);           /* call up: audio start loads the hold-off */
        CHECK(rm.m.d.audio_on);
        rm.m.d.hold = 0;
        rm.rc.power_on_request = true;
        rm.rc.mode.periodic(&rm.rc);
        CHECK(rm.rc.power_on_request);

        rm.m.d.hold = 5;
        rm.rc.mode.periodic(&rm.rc);
        CHECK(!rm.rc.power_on_request);
        CHECK_EQ_INT(5, rm.m.d.hold);
        rm.rc.mode.periodic(&rm.rc);
        CHECK_EQ_INT(4, rm.m.d.hold);
    }
}

/* The power key is debounced once per tick, by the core: the mode 7 module must not add samples of its own. */
static void mode7_power_key_is_debounced_once_per_tick(void)
{
    static struct radio_modes rm;
    struct fake f;

    setup(&rm, &f, 7, true);
    radio_modes_select(&rm);
    rm.rc.ic2725_flag = true;
    rm.rc.power_stable = 0;
    rm.rc.power_sample_n = 2;
    rm.rc.power_samples[0] = 0;
    rm.rc.power_samples[1] = 1;
    rm.rc.power_samples[2] = 1;
    f.pin[RC_PIN_POWER_P130] = true;
    radioctrl_tick_10ms(&rm.rc);                /* third sample disagrees with the first: no change, counter restarts */
    radioctrl_tick_10ms(&rm.rc);
    radioctrl_tick_10ms(&rm.rc);
    CHECK_EQ_INT(0, rm.rc.power_stable);
    CHECK(!rm.rc.power_on_request);
    CHECK_EQ_INT(2, rm.rc.power_sample_n);
    radioctrl_tick_10ms(&rm.rc);
    CHECK_EQ_INT(1, rm.rc.power_stable);
    CHECK(rm.rc.power_on_request);
}

/* The type-7 handler (radioctrl) replays the symbols on TIMER0 in every mode and never calls the speaker mute; radioctrl
 * sets the mute flag. */
static void type7_mute_sequence_only_replays(void)
{
    static const uint8_t on[] = {0, 0, 0, 0, 0, 0, 0, 3, 1};
    static const uint8_t modes[] = {5, 9, 13};

    for (size_t i = 0; i < sizeof modes; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, modes[i], false);
        radio_modes_select(&rm);
        radio_modes_mute_sequence(&rm, on, sizeof on);
        CHECK_EQ_INT(1, f.mute_seq_to_pulse);
        CHECK_EQ_INT(0, f.speaker_mutes);
        CHECK(!rm.rc.mute_flag);
    }
}

static void radio_on_follows_shared_panel_activity(void)
{
    static const uint8_t modes[] = {4, 5, 10, 18};

    for (size_t i = 0; i < sizeof modes; ++i) {
        static struct radio_modes rm;
        struct fake f;

        setup(&rm, &f, modes[i], true);
        radio_modes_select(&rm);
        CHECK(!radio_modes_radio_on(&rm));
        rm.rc.panel_activity = 2;
        CHECK(radio_modes_radio_on(&rm));
        radioctrl_tick_1s(&rm.rc);
        CHECK(radio_modes_radio_on(&rm));
        if (modes[i] == 18 && rm.rc.mode.poll != NULL) {
            rm.rc.mode.poll(&rm.rc);
            CHECK_EQ_INT(1, rm.rc.panel_activity);
            CHECK(rm.m.d.data_seen);
        }
        radioctrl_tick_1s(&rm.rc);
        CHECK(!radio_modes_radio_on(&rm));
    }
}

int main(void)
{
    RUN(select_every_mode);
    RUN(handlers_are_distinct_per_mode);
    RUN(unknown_mode_installs_nothing);
    RUN(mode0_poll_forwards_serial_byte_as_datagram);
    RUN(group_c_and_d_poll_read_com0);
    RUN(shared_byte_3c9);
    RUN(comm_timeout_extras);
    RUN(leave_radio_on_reaches_the_modes);
    RUN(wake_consumes_latches);
    RUN(udp_rx_routes_by_group);
    RUN(udp_rx_hears_the_peer_only);
    RUN(peer_fallback_takes_over_serial);
    RUN(peer_fallback_periodic_and_udp);
    RUN(peer_fallback_shares_firmware_bytes);
    RUN(peer_announce_is_ignored_on_a_panel);
    RUN(panel_in0_mode_selects_the_ptt_contact);
    RUN(panel_usb_rts_ptt_reports_8v_on);
    RUN(panel_8v_report_sets_the_ptt_byte);
    RUN(ptt_level_reaches_the_shared_byte);
    RUN(error_byte_takes_the_firmware_values);
    RUN(mode1_panel_sip_error_stores_2_over_a_timeout);
    RUN(modes_18_19_panel_sip_error_stores_2_over_a_timeout);
    RUN(modes_18_19_radio_sip_error_keeps_a_timeout);
    RUN(mode18_beep_restore_precedes_the_8v_report);
    RUN(mode18_mirrors_cat_before_translation);
    RUN(peer_fallback_shares_the_8v_byte);
    RUN(rtp_timeout_releases_the_radio);
    RUN(call_end_releases_the_radio);
    RUN(ptt_resumes_after_an_audio_gap);
    RUN(group_b_periodic_waits_for_the_link);
    RUN(group_b_shares_the_connect_byte);
    RUN(group_b_remote_disconnect_marks_the_hangup);
    RUN(ptt_updates_the_transmit_memo);
    RUN(ptt_cancels_the_delayed_release);
    RUN(group_d_ptt_drives_only_the_pin);
    RUN(group_d_fsk_start_is_a_distinct_level);
    RUN(power_line_is_cleared_once_on_selection);
    RUN(mode17_remote_disconnect_raises_the_wake_latch);
    RUN(group_d_wake_query_runs_only_where_the_firmware_calls_it);
    RUN(mode7_power_key_is_debounced_once_per_tick);
    RUN(type7_mute_sequence_only_replays);
    RUN(radio_on_follows_shared_panel_activity);
    return test_report("radio_modes");
}
