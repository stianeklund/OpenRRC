/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Behavioural tests for radio modes 0-4.
 * A recording fake HAL replaces the UARTs, UDP socket, GPIO and SIP session. */
#include "../src/radio/modes_a.h"
#include "test.h"

#define LOG_MAX 1024

struct fake {
    uint8_t com0_in[512];
    size_t com0_in_len, com0_in_pos;

    uint8_t com0_out[512];
    size_t com0_out_len;
    int holds_open, holds_close;
    uint8_t com1_out[64];
    size_t com1_out_len;
    uint8_t com2_out[128];
    size_t com2_out_len;

    uint8_t udp[8][300];
    size_t udp_len[8];
    enum modes_a_frame udp_frame[8];
    uint8_t udp_type[8];
    int udp_count;
    size_t ant_len;
    enum modes_a_frame ant_frame;
    int ant_count;

    int state;
    int answer_result;
    int sip_calls;
    enum sip_command sip_cmd[16];
    char sip_arg[16][24];
    int coding, coding_calls;
    int mute_calls, mute_last;
    int p326, p326_writes, p130, p130_writes;
    uint16_t led[2];
    bool link;
    char log[LOG_MAX];
};

static int f_com0_read(void *c)
{
    struct fake *f = c;
    return f->com0_in_pos < f->com0_in_len ? f->com0_in[f->com0_in_pos++] : -1;
}
static void f_com0_write(void *c, uint8_t b)
{
    struct fake *f = c;
    f->com0_out[f->com0_out_len++] = b;
}
static void f_hold(void *c, bool h)
{
    struct fake *f = c;
    if (h) {
        ++f->holds_open;
    } else {
        ++f->holds_close;
    }
}
static void f_com1(void *c, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    memcpy(f->com1_out + f->com1_out_len, d, n);
    f->com1_out_len += n;
}
static void f_com2(void *c, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    memcpy(f->com2_out + f->com2_out_len, d, n);
    f->com2_out_len += n;
}
static void f_udp(void *c, const uint8_t *d, size_t n, enum modes_a_frame fr, uint8_t type)
{
    struct fake *f = c;
    memcpy(f->udp[f->udp_count], d, n);
    f->udp_len[f->udp_count] = n;
    f->udp_frame[f->udp_count] = fr;
    f->udp_type[f->udp_count] = type;
    ++f->udp_count;
}
static void f_ant(void *c, const uint8_t *d, size_t n, enum modes_a_frame fr)
{
    struct fake *f = c;
    (void)d;
    f->ant_len = n;
    f->ant_frame = fr;
    ++f->ant_count;
}
/* Type 0 is serial data for the mode; anything else the core consumes. */
static int f_dispatch(void *c, uint8_t *msg, uint16_t *len)
{
    (void)c;
    (void)len;
    return msg[0] == 0 ? 0 : 1;
}
static int f_sip(void *c, enum sip_command cmd, const char *arg)
{
    struct fake *f = c;
    f->sip_cmd[f->sip_calls] = cmd;
    snprintf(f->sip_arg[f->sip_calls], sizeof f->sip_arg[0], "%s", arg != NULL ? arg : "");
    ++f->sip_calls;
    return cmd == SIP_CMD_ANSWER ? f->answer_result : f->state;
}
static int f_state(void *c) { return ((struct fake *)c)->state; }
static void f_set_state(void *c, int s) { ((struct fake *)c)->state = s; }
static bool f_link(void *c) { return ((struct fake *)c)->link; }
static void f_coding(void *c, uint8_t q)
{
    struct fake *f = c;
    f->coding = q;
    ++f->coding_calls;
}
static void f_mute(void *c, bool m)
{
    struct fake *f = c;
    f->mute_last = m;
    ++f->mute_calls;
}
static void f_pin(void *c, enum modes_a_pin p, bool level)
{
    struct fake *f = c;
    if (p == MODES_A_PIN_OUT_P326) {
        f->p326 = level;
        ++f->p326_writes;
    } else {
        f->p130 = level;
        ++f->p130_writes;
    }
}
static void f_led(void *c, unsigned i, uint16_t p) { ((struct fake *)c)->led[i] = p; }
static void f_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    struct fake *f = c;
    strncat(f->log, line, LOG_MAX - strlen(f->log) - 2);
    strcat(f->log, "\n");
}

static void setup(struct fake *f, struct modes_a *m, enum modes_a_mode mode, bool panel)
{
    struct modes_a_config cfg = {0};
    struct modes_a_hal hal = {0};

    memset(f, 0, sizeof *f);
    f->link = true;
    f->state = SIP_STATE_IN_CALL;
    f->answer_result = SIP_STATE_IN_CALL;

    cfg.control_panel = panel;
    cfg.com0_baud = 9600;
    cfg.com2_baud = 9600;
    cfg.char_timeout_ms = 20;
    cfg.audio_quality = 4;
    cfg.frame_ms = 60;
    cfg.contact = "radio.example";

    hal.ctx = f;
    hal.com0_read = f_com0_read;
    hal.com0_write = f_com0_write;
    hal.com0_tx_hold = f_hold;
    hal.com1_write = f_com1;
    hal.com2_write = f_com2;
    hal.udp_send = f_udp;
    hal.antenna_tx = f_ant;
    hal.dispatch = f_dispatch;
    hal.sip_command = f_sip;
    hal.call_state = f_state;
    hal.set_call_state = f_set_state;
    hal.link_ready = f_link;
    hal.audio_set_coding = f_coding;
    hal.mute_speaker = f_mute;
    hal.pin_set = f_pin;
    hal.led_set = f_led;
    hal.log = f_log;
    modes_a_init(m, mode, &cfg, &hal);
}

static void feed(struct fake *f, const void *d, size_t n)
{
    memcpy(f->com0_in, d, n);
    f->com0_in_len = n;
    f->com0_in_pos = 0;
}

static int count_info(const struct fake *f, const char *text)
{
    int n = 0;
    for (int i = 0; i < f->sip_calls; ++i) {
        if (f->sip_cmd[i] == SIP_CMD_INFO && strcmp(f->sip_arg[i], text) == 0) {
            ++n;
        }
    }
    return n;
}

/* ---- mode 0 ------------------------------------------------------------- */

static void mode0_every_byte_is_a_datagram(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_TRANSPARENT, true);
    feed(&f, "abc", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(3, f.udp_count);
    CHECK_EQ_INT(1, f.udp_len[1]);
    CHECK_EQ_INT('b', f.udp[1][0]);
    CHECK_EQ_INT(MODES_A_FRAME_RAW, f.udp_frame[2]);
    CHECK_EQ_INT(0, f.udp_type[0]);

    f.state = SIP_STATE_IDLE;
    f.udp_count = 0;
    feed(&f, "x", 1);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);      /* outside a call nothing is read or sent */
    CHECK_EQ_INT(0, (int)f.com0_in_pos);
}

static void mode0_udp_payload_goes_to_com0(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 'h', 'i', 0xFD};
    setup(&f, &m, MODES_A_TRANSPARENT, true);
    modes_a_udp_rx(&m, msg, sizeof msg, 4000);
    CHECK_EQ_INT(3, f.com0_out_len);
    CHECK_EQ_INT(0xFD, f.com0_out[2]);
    CHECK_EQ_INT(1, f.holds_open);     /* a panel brackets the burst */
    CHECK_EQ_INT(1, f.holds_close);
    CHECK_EQ_INT(4000, m.tx_port);
    CHECK(strstr(f.log, "peer UDP port now 4000") != NULL);

    f.log[0] = 0;
    modes_a_udp_rx(&m, msg, sizeof msg, 4000);
    CHECK(strstr(f.log, "peer UDP port now") == NULL);   /* only logged on change */

    const uint8_t keepalive[] = {0x02, 0x00};              /* consumed by the core */
    f.com0_out_len = 0;
    modes_a_udp_rx(&m, keepalive, sizeof keepalive, 4000);
    CHECK_EQ_INT(0, f.com0_out_len);

    f.state = SIP_STATE_IDLE;
    modes_a_udp_rx(&m, msg, sizeof msg, 4000);
    CHECK_EQ_INT(0, f.com0_out_len);
}

static void mode0_radio_unit_does_not_arm_watchdog(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 'h'};
    setup(&f, &m, MODES_A_TRANSPARENT, false);
    modes_a_udp_rx(&m, msg, sizeof msg, 1);
    CHECK_EQ_INT(0, m.silence_ticks);
    CHECK_EQ_INT(0, f.holds_open);
}

static void mode0_eom_over_sip_drives_ptt(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_TRANSPARENT, false);
    modes_a_sip_radio_data(&m, "EOM1");
    CHECK_EQ_INT(1, f.p326);
    modes_a_sip_radio_data(&m, "EOM0");
    CHECK_EQ_INT(1, f.p326);           /* released only after the delay */
    CHECK_EQ_INT(7, m.ptt_off_ticks);  /* 60 ms frame: 60 / 10 + 1 */
    for (int i = 0; i < 6; ++i) {
        modes_a_tick_ptt(&m);
    }
    CHECK_EQ_INT(1, f.p326);
    modes_a_tick_ptt(&m);
    CHECK_EQ_INT(0, f.p326);

    modes_a_sip_radio_data(&m, "EOM1");
    modes_a_sip_radio_data(&m, "EOM0");
    modes_a_sip_radio_data(&m, "EOM1");        /* PTT on again cancels the pending release */
    CHECK_EQ_INT(0, m.ptt_off_ticks);
    CHECK_EQ_INT(1, f.p326);
}

static void mode0_sense_line_is_sent_as_eom(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_TRANSPARENT, true);
    m.in.sense_8v = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.sip_calls);
    CHECK_EQ_INT(SIP_CMD_INFO, f.sip_cmd[0]);
    CHECK_EQ_STR("EOM1", f.sip_arg[0]);
    CHECK_EQ_INT(2, m.ptt);            /* the sense bit P3.25 & 2, not 1 */
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.sip_calls);      /* only on a change */
    m.in.sense_8v = false;
    modes_a_periodic(&m);
    CHECK_EQ_STR("EOM0", f.sip_arg[1]);

    f.state = SIP_STATE_IDLE;
    m.in.sense_8v = true;
    int before = f.sip_calls;
    modes_a_periodic(&m);
    CHECK_EQ_INT(before, f.sip_calls);
}

static void mode0_panel_dials_on_request_and_hangs_up(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_TRANSPARENT, true);
    f.state = SIP_STATE_IDLE;
    m.retry_timer = 0;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.sip_calls);      /* no request yet */
    modes_a_connect_request(&m);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.sip_calls);
    CHECK_EQ_INT(SIP_CMD_CALL, f.sip_cmd[0]);
    CHECK_EQ_STR("radio.example", f.sip_arg[0]);
    CHECK_EQ_INT(30, m.retry_timer);
    CHECK_EQ_INT(1, m.stay_connected);
    CHECK_EQ_INT(MODES_A_LED_OFF, f.led[1]);
    CHECK_EQ_INT(MODES_A_LED_ON, f.led[0]);

    f.state = SIP_STATE_IN_CALL;
    m.retry_timer = 0;
    modes_a_periodic(&m);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.coding_calls);   /* audio coding applied once per call */
    CHECK_EQ_INT(4, f.coding);
    CHECK_EQ_INT(MODES_A_LED_ON, f.led[1]);

    modes_a_connect_request(&m);       /* another request while in the call hangs up */
    modes_a_periodic(&m);
    CHECK_EQ_INT(SIP_CMD_HANGUP, f.sip_cmd[f.sip_calls - 1]);
    CHECK_EQ_INT(5, m.retry_timer);
    CHECK_EQ_INT(0, m.stay_connected);
}

static void mode0_radio_answers_a_call(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_TRANSPARENT, false);
    f.state = SIP_STATE_RINGING;
    m.in.negotiated_quality = 7;
    modes_a_periodic(&m);
    CHECK_EQ_INT(SIP_CMD_ANSWER, f.sip_cmd[0]);
    CHECK_EQ_INT(7, f.coding);

    f.answer_result = SIP_STATE_RINGING;   /* answer failed: nothing applied */
    f.coding_calls = 0;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.coding_calls);
}

/* ---- mode 1 ------------------------------------------------------------- */

static void mode1_frames_are_cut_at_fe_and_fd(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t in[] = {0x12, 0xFE, 0xFE, 0xE0, 0x94, 0x03, 0x00, 0x07, 0xFD};
    setup(&f, &m, MODES_A_ICOM_CIV, false);
    feed(&f, in, sizeof in);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(MODES_A_FRAME_FEFE, f.udp_frame[0]);
    CHECK_EQ_INT(5, f.udp_len[0]);     /* E0 94 03 00 07, no FE/FD */
    CHECK_EQ_INT(0xE0, f.udp[0][0]);
    CHECK_EQ_INT(1, f.ant_count);      /* a radio unit mirrors to the antenna switch */
    CHECK_EQ_INT(MODES_A_FRAME_FEFE, f.ant_frame);
    CHECK_EQ_INT(0, m.rx_len);
}

static void mode1_panel_mutes_on_status_frame(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t in[] = {0xFE, 0xFE, 0x94, 0xE0, 0x1C, 0x00, 0x01, 0xFD};
    setup(&f, &m, MODES_A_ICOM_CIV, true);
    feed(&f, in, sizeof in);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(0, f.ant_count);
    CHECK_EQ_INT(1, f.mute_last);
    CHECK_EQ_INT(1, m.ptt);
    CHECK_EQ_INT(2, m.panel_tx_recent);
    CHECK(strstr(f.log, "speaker mute 1 (CAT)") != NULL);

    const uint8_t other[] = {0xFE, 0xFE, 0x94, 0xE0, 0x03, 0xFD};
    f.mute_calls = 0;
    feed(&f, other, sizeof other);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.mute_calls);

    /* the command and the byte behind it are compared as one 16-bit value: 1C 0D ... is not a status frame */
    const uint8_t not_status[] = {0xFE, 0xFE, 0x5C, 0x92, 0x1C, 0x0D, 0xDB, 0xFD};
    feed(&f, not_status, sizeof not_status);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.mute_calls);
}

static void mode1_one_frame_per_pass(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t in[] = {0xFE, 0xFE, 1, 2, 0xFD, 0xFE, 0xFE, 3, 4, 0xFD};
    setup(&f, &m, MODES_A_ICOM_CIV, true);
    feed(&f, in, sizeof in);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(2, f.udp_count);
    CHECK_EQ_INT(3, f.udp[1][0]);
}

static void mode1_udp_rewraps_the_frame(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 0xFE, 0xFE, 0xE0, 0x94, 0x03, 0xFD, 0xAA};
    setup(&f, &m, MODES_A_ICOM_CIV, false);
    modes_a_udp_rx(&m, msg, sizeof msg, 9);
    const uint8_t want[] = {0xFE, 0xFE, 0xE0, 0x94, 0x03, 0xFD};
    CHECK_EQ_INT(sizeof want, f.com0_out_len);
    CHECK(memcmp(want, f.com0_out, sizeof want) == 0);   /* bytes after FD are dropped */
    CHECK_EQ_INT(180, m.silence_ticks);

    const uint8_t bad[] = {0x00, 0x11, 0x22};
    f.com0_out_len = 0;
    modes_a_udp_rx(&m, bad, sizeof bad, 9);
    CHECK_EQ_INT(0, f.com0_out_len);
    CHECK(strstr(f.log, "network message of unknown type 11h") != NULL);
}

static void mode1_radio_watchdog_hangs_up(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_ICOM_CIV, false);
    m.silence_ticks = 2;
    modes_a_tick_1s(&m);
    CHECK_EQ_INT(0, f.sip_calls);
    modes_a_tick_1s(&m);
    CHECK_EQ_INT(SIP_CMD_HANGUP, f.sip_cmd[0]);
    CHECK_EQ_INT(MODES_A_LED_ERROR, f.led[1]);
    modes_a_tick_1s(&m);
    CHECK_EQ_INT(1, f.sip_calls);      /* once only */
}

static void mode1_radio_supervisor_drives_link_pin(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_ICOM_CIV, false);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.p130);
    CHECK_EQ_INT(MODES_A_LED_ON, f.led[1]);
    CHECK(m.radio_up);
    f.state = SIP_STATE_IDLE;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.p130);
    CHECK(!m.radio_up);
    CHECK_EQ_INT(MODES_A_LED_OFF, f.led[1]);
    f.state = SIP_STATE_ERROR;
    modes_a_periodic(&m);
    CHECK_EQ_INT(MODES_A_LED_ERROR, f.led[1]);
    CHECK_EQ_INT(0, f.p130);
}

/* ---- 8V line and PTT shared by modes 1-4 -------------------------------- */

static void radio_unit_signals_8v_line(void)
{
    static const enum modes_a_mode modes[] = {MODES_A_ICOM_CIV, MODES_A_FT8X7, MODES_A_SERIAL_CAT};
    for (size_t i = 0; i < 3; ++i) {
        struct fake f;
        struct modes_a m;
        setup(&f, &m, modes[i], false);
        m.in.sense_8v = true;
        modes_a_periodic(&m);
        CHECK_EQ_STR("8VOn", f.sip_arg[0]);
        modes_a_periodic(&m);
        CHECK_EQ_INT(1, f.sip_calls);
        m.in.sense_8v = false;
        modes_a_periodic(&m);
        CHECK_EQ_STR("8VOff", f.sip_arg[1]);
    }
}

static void panel_signals_ptt_inputs_as_8v(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    m.in.in0_ptt = true;
    modes_a_periodic(&m);
    CHECK_EQ_STR("8VOn", f.sip_arg[0]);
    CHECK_EQ_INT(1, f.mute_last);
    CHECK_EQ_INT(1, m.ptt);
    CHECK_EQ_INT(1, f.sip_calls);
    m.in.in0_ptt = false;
    modes_a_periodic(&m);
    CHECK_EQ_STR("8VOff", f.sip_arg[1]);
    CHECK_EQ_INT(0, f.mute_last);
}

static void panel_fsk_uses_fsk_names_and_skips_mute(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, true);
    m.in.fsk = true;
    m.in.keyer_ptt = true;
    modes_a_periodic(&m);
    CHECK_EQ_STR("8VOnFSK", f.sip_arg[0]);
    CHECK_EQ_INT(0, f.mute_calls);
    m.in.keyer_ptt = false;
    modes_a_periodic(&m);
    CHECK_EQ_STR("8VOffFSK", f.sip_arg[1]);
}

static void sip_8v_messages(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, false);
    modes_a_sip_radio_data(&m, "8VOn");
    CHECK_EQ_INT(1, f.p326);
    CHECK_EQ_INT(1, m.ptt);
    modes_a_sip_radio_data(&m, "8VOff");
    CHECK_EQ_INT(1, f.p326);           /* delayed */
    for (int i = 0; i < 7; ++i) {
        modes_a_tick_ptt(&m);
    }
    CHECK_EQ_INT(0, f.p326);
    CHECK_EQ_INT(0, m.ptt);
    modes_a_sip_radio_data(&m, "8VOnFSK");
    CHECK_EQ_INT(2, m.ptt);

    setup(&f, &m, MODES_A_FT8X7, true);        /* panel: mirrored on its pin */
    modes_a_sip_radio_data(&m, "8VOn");
    CHECK_EQ_INT(1, f.p326);
    modes_a_sip_radio_data(&m, "8VOff");
    CHECK_EQ_INT(0, f.p326);

    modes_a_sip_radio_data(&m, "RemoteDisconnect");
    CHECK(m.request_remote_hangup);
    CHECK(strstr(f.log, "radio unit asks to hang up") != NULL);
    setup(&f, &m, MODES_A_FT8X7, false);       /* only a panel honours it */
    modes_a_sip_radio_data(&m, "RemoteDisconnect");
    CHECK(!m.request_remote_hangup);
}

static void keyer_ptt_and_rtp_ptt_exclude_each_other(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    modes_a_ptt(&m, 1, MODES_A_PTT_KEYER);
    CHECK_EQ_INT(1, f.p326);
    modes_a_ptt(&m, 1, MODES_A_PTT_RTP);
    CHECK_EQ_INT(1, m.ptt_keyer);
    CHECK_EQ_INT(0, m.ptt_rtp);
    modes_a_ptt(&m, 0, MODES_A_PTT_KEYER);
    CHECK_EQ_INT(0, f.p326);
    CHECK_EQ_INT(0, m.ptt_keyer);
    modes_a_ptt(&m, 1, MODES_A_PTT_RTP);
    modes_a_ptt(&m, 1, MODES_A_PTT_KEYER);
    CHECK_EQ_INT(0, m.ptt_keyer);
    CHECK(strstr(f.log, "R-> PTT 1 (keyer)") != NULL);
    CHECK(strstr(f.log, "R-> PTT 1 (rtp)") != NULL);
}

/* ---- mode 2 ------------------------------------------------------------- */

static void mode2_power_on_fe_counts(void)
{
    CHECK_EQ_INT(2, modes_a_ic7100_power_fe_count(300));
    CHECK_EQ_INT(2, modes_a_ic7100_power_fe_count(600));
    CHECK_EQ_INT(3, modes_a_ic7100_power_fe_count(1200));
    CHECK_EQ_INT(7, modes_a_ic7100_power_fe_count(4800));
    CHECK_EQ_INT(13, modes_a_ic7100_power_fe_count(9600));
    CHECK_EQ_INT(25, modes_a_ic7100_power_fe_count(19200));
    CHECK_EQ_INT(0, modes_a_ic7100_power_fe_count(38400));
    CHECK_EQ_INT(0, modes_a_ic7100_power_fe_count(115200));
}

static void mode2_radio_sends_power_command_once(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    m.cfg.com0_baud = 38400;
    m.in.ic7100_usb = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(13 + 7, f.com2_out_len);      /* 13 preamble FEs, then FE FE 88 E0 18 01 FD */
    CHECK_EQ_INT(0xFE, f.com2_out[12]);
    CHECK_EQ_INT(0x88, f.com2_out[15]);
    CHECK_EQ_INT(0x18, f.com2_out[17]);
    CHECK_EQ_INT(0xFD, f.com2_out[19]);
    CHECK_EQ_INT(0, f.p326);
    CHECK(m.radio_up);
    modes_a_periodic(&m);
    CHECK_EQ_INT(13 + 7, f.com2_out_len);      /* not repeated */

    setup(&f, &m, MODES_A_IC7100, false);
    m.cfg.com0_baud = 38400;
    m.cfg.com2_baud = 115200;
    m.in.ic7100_usb = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.com2_out_len);
    CHECK(strstr(f.log, "unknown COM2 baud rate") != NULL);
}

static void mode2_radio_presses_power_button_without_usb(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    modes_a_periodic(&m);              /* in call, radio still off */
    CHECK_EQ_INT(1, f.p326);
    CHECK(!m.radio_up);
    m.in.sense_8v = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.p326);
    CHECK(m.radio_up);
    CHECK_EQ_INT(0, f.com2_out_len);
    CHECK_EQ_INT(50, m.retry_timer);
}

static void mode2_radio_idle_with_radio_on_holds_button(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    f.state = SIP_STATE_IDLE;
    m.in.sense_8v = true;
    m.retry_timer = 3;
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.p326);
    CHECK(strstr(f.log, "R-> no call, radio off") != NULL);
    modes_a_periodic(&m);
    modes_a_periodic(&m);              /* timer reached 0 */
    CHECK_EQ_INT(0, f.p326);
}

static void mode2_panel_forwards_head_frames_and_mutes(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t status[] = {0xFE, 0x00, 0x01, 0xFD};
    setup(&f, &m, MODES_A_IC7100, true);
    feed(&f, status, sizeof status);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(4, f.udp_len[0]);
    CHECK_EQ_INT(MODES_A_FRAME_RAW, f.udp_frame[0]);
    CHECK_EQ_INT(1, m.ptt);
    CHECK_EQ_INT(1, f.mute_last);
    CHECK_EQ_INT(0, m.ic_flags);

    const uint8_t flags[] = {0xFE, 0x00, 0x05, 0xFD};
    feed(&f, flags, sizeof flags);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(4, m.ic_flags);       /* 0x05 with the PTT bit cleared */
    CHECK_EQ_INT(1, m.ptt);

    setup(&f, &m, MODES_A_IC7100, true);       /* 38400 baud: FE 11 xx FD, PTT is bit 1 */
    m.cfg.com0_baud = 38400;
    const uint8_t fast[] = {0xFE, 0x11, 0x0A, 0xFD};
    feed(&f, fast, sizeof fast);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(8, m.ic_flags);
    CHECK_EQ_INT(1, m.ptt);
}

static void mode2_panel_forwards_one_keepalive_in_a_thousand(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t keepalive[] = {0xFE, 0x0B, 0x00, 0xFD};
    setup(&f, &m, MODES_A_IC7100, true);
    feed(&f, keepalive, sizeof keepalive);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);      /* counter starts at 1000, so the first passes */
    CHECK_EQ_INT(0, m.comm_test_count);
    for (int i = 0; i < 999; ++i) {
        feed(&f, keepalive, sizeof keepalive);
        modes_a_serial_rx(&m);
    }
    CHECK_EQ_INT(1, f.udp_count);
    feed(&f, keepalive, sizeof keepalive);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(2, f.udp_count);
}

static void mode2_radio_keepalive_toward_head(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    m.in.sense_8v = true;
    for (int i = 0; i < 99; ++i) {
        modes_a_tick_1ms(&m);
    }
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.com0_out_len);
    modes_a_tick_1ms(&m);
    modes_a_serial_rx(&m);
    const uint8_t slow[] = {0xFE, 0x0B, 0x00, 0xFD};
    CHECK_EQ_INT(4, f.com0_out_len);
    CHECK(memcmp(f.com0_out, slow, 4) == 0);
    CHECK_EQ_INT(0, m.keepalive_ms);

    f.state = SIP_STATE_IDLE;
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(2, m.ic_flags);       /* outside a call: 2 (8 at 38400 baud) */
}

static void mode2_udp_tracks_flags_and_forwards(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 0xFE, 0x00, 0x01, 0xFD};
    setup(&f, &m, MODES_A_IC7100, false);
    modes_a_udp_rx(&m, msg, sizeof msg, 7);
    CHECK_EQ_INT(4, f.com0_out_len);
    CHECK_EQ_INT(0xFE, f.com0_out[0]);
    CHECK_EQ_INT(1, m.ptt);
    CHECK_EQ_INT(0, m.ic_flags);
    CHECK_EQ_INT(180, m.silence_ticks);
    CHECK_EQ_INT(0, m.keepalive_ms);
}

static void mode2_ptt_sends_head_frame(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    m.ic_flags = 4;
    modes_a_ptt(&m, 1, MODES_A_PTT_RTP);
    const uint8_t on[] = {0xFE, 0x00, 0x05, 0xFD};
    CHECK_EQ_INT(4, f.com0_out_len);
    CHECK(memcmp(on, f.com0_out, 4) == 0);
    f.com0_out_len = 0;
    modes_a_ptt(&m, 0, MODES_A_PTT_RTP);
    const uint8_t off[] = {0xFE, 0x00, 0x04, 0xFD};
    CHECK(memcmp(off, f.com0_out, 4) == 0);

    m.cfg.com0_baud = 38400;
    f.com0_out_len = 0;
    modes_a_ptt(&m, 1, MODES_A_PTT_RTP);
    const uint8_t fast[] = {0xFE, 0x11, 0x06, 0xFD};
    CHECK(memcmp(fast, f.com0_out, 4) == 0);

    modes_a_ptt(&m, 0, MODES_A_PTT_RTP);
    f.com0_out_len = 0;
    modes_a_ptt(&m, 1, MODES_A_PTT_KEYER);     /* the keyer never keys a mode-2 radio */
    CHECK_EQ_INT(0, f.com0_out_len);
}

static void mode2_onoff_over_sip(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    m.in.sense_8v = true;
    modes_a_sip_radio_data(&m, "ONOFF1");
    CHECK_EQ_INT(1, f.p326);
    modes_a_sip_radio_data(&m, "ONOFF0");
    CHECK_EQ_INT(0, f.p326);
    CHECK_EQ_INT(180, m.silence_ticks);

    m.in.sense_8v = false;             /* with the radio off it is not a power command */
    f.p326_writes = 0;
    modes_a_sip_radio_data(&m, "ONOFF1");
    CHECK_EQ_INT(0, f.p326_writes);
}

static void mode2_panel_reports_power_switch(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, true);
    modes_a_periodic(&m);              /* connects: sets up the in-call state */
    m.retry_timer = 0;
    m.p326 = true;
    modes_a_power_switch_changed(&m, true);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, count_info(&f, "ONOFF1"));
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, count_info(&f, "ONOFF1"));
    modes_a_power_switch_changed(&m, false);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, count_info(&f, "ONOFF0"));
}

static void mode2_panel_hangs_up_when_head_power_goes_off(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, true);
    modes_a_periodic(&m);
    m.retry_timer = 0;
    m.p326 = false;
    modes_a_periodic(&m);
    CHECK_EQ_INT(SIP_CMD_HANGUP, f.sip_cmd[f.sip_calls - 1]);
    CHECK_EQ_INT(10, m.retry_timer);
    CHECK_EQ_INT(0, m.stay_connected);
}

static void mode2_panel_first_connect(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, true);
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.coding_calls);
    CHECK_EQ_INT(30, m.retry_timer);
    CHECK_EQ_INT(0xFF, m.stay_connected);
    CHECK_EQ_INT(0, m.remote_disconnect);
}

static void mode2_comm_timeout_cuts_power(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_IC7100, false);
    f.p326 = 1;
    m.silence_ticks = 1;
    modes_a_tick_1s(&m);
    CHECK_EQ_INT(SIP_CMD_HANGUP, f.sip_cmd[0]);
    CHECK_EQ_INT(0, f.p326);
}

/* ---- mode 3 ------------------------------------------------------------- */

static void mode3_flushes_on_idle_timeout(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, true);
    feed(&f, "FA00;", 5);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);
    for (int i = 0; i < 20; ++i) {
        modes_a_tick_1ms(&m);
    }
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);      /* the limit is strict: 20 ms is not enough */
    modes_a_tick_1ms(&m);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(5, f.udp_len[0]);
    CHECK_EQ_INT(MODES_A_FRAME_RAW, f.udp_frame[0]);
    CHECK_EQ_INT(0, m.rx_len);
    CHECK_EQ_INT(2, m.panel_tx_recent);
    CHECK_EQ_INT(0, f.ant_count);
}

static void mode3_radio_mirrors_to_antenna_switch(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, false);
    feed(&f, "ab", 2);
    modes_a_serial_rx(&m);
    for (int i = 0; i < 25; ++i) {
        modes_a_tick_1ms(&m);
    }
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(1, f.ant_count);
    CHECK_EQ_INT(MODES_A_FRAME_RAW, f.ant_frame);
}

static void mode3_flushes_a_full_buffer(void)
{
    struct fake f;
    struct modes_a m;
    uint8_t in[300];
    setup(&f, &m, MODES_A_FT8X7, true);
    memset(in, 'x', sizeof in);
    feed(&f, in, sizeof in);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(250, f.udp_len[0]);
    CHECK_EQ_INT(250, (int)f.com0_in_pos);
}

static void mode3_char_timer_restarts_on_each_byte(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, true);
    feed(&f, "a", 1);
    modes_a_serial_rx(&m);
    for (int i = 0; i < 15; ++i) {
        modes_a_tick_1ms(&m);
    }
    feed(&f, "b", 1);
    modes_a_serial_rx(&m);
    for (int i = 0; i < 15; ++i) {
        modes_a_tick_1ms(&m);
    }
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);
}

static void mode3_udp_forwards_and_arms_watchdog(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 1, 2, 3};
    setup(&f, &m, MODES_A_FT8X7, false);
    modes_a_udp_rx(&m, msg, sizeof msg, 5);
    CHECK_EQ_INT(3, f.com0_out_len);
    CHECK_EQ_INT(180, m.silence_ticks);
    CHECK_EQ_INT(0, f.holds_open);
}

/* ---- mode 4 ------------------------------------------------------------- */

static void mode4_collects_until_semicolon(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    feed(&f, "FA0140", 6);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);
    CHECK_EQ_INT(6, m.rx_len);
    feed(&f, "00000;ID;", 9);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(1, f.udp_count);
    CHECK_EQ_INT(12, f.udp_len[0]);
    CHECK_EQ_INT(';', f.udp[0][11]);
    CHECK(m.cat_reply_seen);
    CHECK_EQ_INT(1, f.ant_count);
    CHECK_EQ_INT(MODES_A_FRAME_RAW, f.ant_frame);
    CHECK_EQ_INT(0, m.rx_len);
    modes_a_serial_rx(&m);             /* the next frame is handled on the next pass */
    CHECK_EQ_INT(2, f.udp_count);
    CHECK_EQ_INT(3, f.udp_len[1]);
}

static void mode4_overflow_drops_bytes(void)
{
    struct fake f;
    struct modes_a m;
    uint8_t in[260];
    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    memset(in, 'x', sizeof in);
    feed(&f, in, sizeof in);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(250, m.rx_len);
    CHECK(strstr(f.log, "COM0 receive buffer full") != NULL);
}

static void mode4_com1_cross_routing(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, false);      /* radio, COM1 mode 7: COM1, type-3 datagram, main */
    m.cfg.com2_mode = 9;
    m.cfg.com1_mode = 7;
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(3, f.com1_out_len);
    CHECK_EQ_INT(2, f.udp_count);
    CHECK_EQ_INT(MODES_A_MSG_COM1, f.udp_type[0]);
    CHECK_EQ_INT(MODES_A_MSG_SERIAL, f.udp_type[1]);

    setup(&f, &m, MODES_A_SERIAL_CAT, false);      /* COM1 mode 6: local copy only */
    m.cfg.com2_mode = 9;
    m.cfg.com1_mode = 6;
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(3, f.com1_out_len);
    CHECK_EQ_INT(1, f.udp_count);

    setup(&f, &m, MODES_A_SERIAL_CAT, true);       /* panel: only mode 6 copies */
    m.cfg.com2_mode = 9;
    m.cfg.com1_mode = 7;
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.com1_out_len);
    CHECK_EQ_INT(1, f.udp_count);

    setup(&f, &m, MODES_A_SERIAL_CAT, false);      /* COM2 not in routing mode 9: no copy */
    m.cfg.com1_mode = 6;
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.com1_out_len);
}

static void mode4_not_in_call_sends_nothing(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    f.state = SIP_STATE_IDLE;
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    CHECK_EQ_INT(0, f.udp_count);
    CHECK_EQ_INT(0, m.rx_len);
}

static void mode4_udp_is_cut_at_first_semicolon(void)
{
    struct fake f;
    struct modes_a m;
    const uint8_t msg[] = {0x00, 'F', 'A', ';', 'X', ';'};
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    modes_a_udp_rx(&m, msg, sizeof msg, 5);
    CHECK_EQ_INT(3, f.com0_out_len);
    CHECK_EQ_INT(';', f.com0_out[2]);

    const uint8_t no_term[] = {0x00, 'F', 'A'};
    f.com0_out_len = 0;
    modes_a_udp_rx(&m, no_term, sizeof no_term, 5);
    CHECK_EQ_INT(3, f.com0_out_len);   /* the terminator is added */
    CHECK_EQ_INT(';', f.com0_out[2]);
    CHECK_EQ_INT(180, m.silence_ticks);
}

static void mode4_yaesu_power_commands(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.yaesu_power_onoff = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(4, f.com2_out_len);
    CHECK(memcmp(f.com2_out, "PS1;", 4) == 0);
    modes_a_periodic(&m);
    CHECK_EQ_INT(8, f.com2_out_len);   /* repeated each pass until the radio answers */
    feed(&f, "ID;", 3);
    modes_a_serial_rx(&m);
    modes_a_periodic(&m);
    CHECK_EQ_INT(8, f.com2_out_len);

    f.com2_out_len = 0;
    f.state = SIP_STATE_IDLE;
    modes_a_periodic(&m);              /* hang-up: power off, sent twice */
    CHECK_EQ_INT(8, f.com2_out_len);
    CHECK(memcmp(f.com2_out, "PS0;PS0;", 8) == 0);
    modes_a_periodic(&m);
    CHECK_EQ_INT(8, f.com2_out_len);   /* only once per call */

    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.com2_out_len);   /* nothing without the setting */
}

/* OpenRRC option "leave radio on": the end of a call sends no power-off and keeps the power line; PTT is not part of it. */
static void leave_radio_on_after_call(void)
{
    static const uint8_t MODES[] = {MODES_A_SERIAL_CAT, 1, 3};
    struct fake f;
    struct modes_a m;

    for (size_t i = 0; i < sizeof MODES; ++i) {
        for (int end = 0; end < 2; ++end) {
            for (int leave = 0; leave < 2; ++leave) {
                setup(&f, &m, MODES[i], false);
                m.cfg.yaesu_power_onoff = true;
                m.cfg.leave_radio_on = leave != 0;
                modes_a_periodic(&m);
                CHECK(f.p130);
                feed(&f, "ID;", 3);
                modes_a_serial_rx(&m);
                f.com0_out_len = f.com2_out_len = 0;
                f.state = end == 0 ? SIP_STATE_IDLE : SIP_STATE_ERROR;
                modes_a_periodic(&m);
                CHECK_EQ_INT(leave, f.p130);
                CHECK_EQ_INT(MODES[i] == MODES_A_SERIAL_CAT && !leave ? 8 : 0, f.com2_out_len);
                CHECK_EQ_INT(0, f.com0_out_len);
                CHECK(!m.radio_up);
            }
        }
    }
    /* no call since the restart: the option does not raise the line */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.leave_radio_on = true;
    f.state = SIP_STATE_IDLE;
    modes_a_periodic(&m);
    CHECK(!f.p130);
}

static void leave_radio_on_mode2_does_not_press_the_button(void)
{
    struct fake f;
    struct modes_a m;

    for (int end = 0; end < 2; ++end) {
        setup(&f, &m, MODES_A_IC7100, false);
        m.cfg.leave_radio_on = true;
        m.in.sense_8v = true;
        modes_a_periodic(&m);
        CHECK(m.radio_up);
        f.state = end == 0 ? SIP_STATE_IDLE : SIP_STATE_ERROR;
        for (int i = 0; i < 60; ++i) {
            modes_a_periodic(&m);
            CHECK_EQ_INT(0, f.p326);
        }
        CHECK(!m.radio_up);
        f.state = SIP_STATE_IN_CALL;       /* the next call finds the radio on: still no press */
        modes_a_periodic(&m);
        CHECK_EQ_INT(0, f.p326);
        CHECK(m.radio_up);
    }
}

/* Mode 4 handlers run for modes 10 and 14 (peer fallback): where the power strings go. */
static void fallback_hangup(struct fake *f, struct modes_a *m)
{
    f->state = SIP_STATE_IN_CALL;
    modes_a_periodic(m);
    f->com0_out_len = 0;
    f->com2_out_len = 0;
    f->holds_open = f->holds_close = 0;
    f->state = SIP_STATE_IDLE;
    modes_a_periodic(m);
}

static void fallback_power_routing(void)
{
    struct fake f;
    struct modes_a m;

    /* mode 10, option off: still switches the radio off, on COM0 inside a TX bracket per string */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 10;
    m.in.peer_mode = 4;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.com0_out_len + f.com2_out_len); /* no PS1; without the option */
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com0_out_len);
    CHECK(memcmp(f.com0_out, "PS0;PS0;", 8) == 0);
    CHECK_EQ_INT(0, f.com2_out_len);
    CHECK_EQ_INT(2, f.holds_open);
    CHECK_EQ_INT(2, f.holds_close);

    /* option on and the peer is mode 4: COM2, and the power-on string too */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 10;
    m.cfg.yaesu_power_onoff = true;
    m.in.peer_mode = 4;
    modes_a_periodic(&m);
    CHECK(f.com2_out_len == 4 && memcmp(f.com2_out, "PS1;", 4) == 0);
    CHECK_EQ_INT(0, f.com0_out_len);
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com2_out_len);
    CHECK_EQ_INT(0, f.com0_out_len);

    /* option on, peer flag set (nano): COM2 even though the peer did not announce mode 4 */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 10;
    m.cfg.yaesu_power_onoff = true;
    m.in.ic7100_usb = true;
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com2_out_len);

    /* option on, peer announced another mode: COM0 */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 10;
    m.cfg.yaesu_power_onoff = true;
    m.in.peer_mode = 10;
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com0_out_len);
    CHECK_EQ_INT(0, f.com2_out_len);

    /* mode 14: the K3 strings, on COM0 unless the peer announced mode 4 or set the flag */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 14;
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com0_out_len);
    CHECK_EQ_INT(0, f.com2_out_len);
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 14;
    m.in.peer_mode = 4; /* K3 rule ignores the option */
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com2_out_len);
    CHECK_EQ_INT(0, f.com0_out_len);

    /* mode 14 with the option on: both families, Yaesu strings first */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 14;
    m.cfg.yaesu_power_onoff = true;
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(16, f.com0_out_len);
    CHECK_EQ_INT(0, f.com2_out_len);

    /* a real mode 4 unit: unchanged, COM2 */
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 4;
    m.cfg.yaesu_power_onoff = true;
    fallback_hangup(&f, &m);
    CHECK_EQ_INT(8, f.com2_out_len);
    CHECK_EQ_INT(0, f.com0_out_len);
}

static void fallback_init_does_not_touch_pins(void)
{
    struct fake f;
    struct modes_a m;
    struct modes_a_config cfg = {0};
    struct modes_a_hal hal = {0};

    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    hal = m.hal;
    f.p130_writes = 0;
    modes_a_init_peer_fallback(&m, &cfg, &hal);
    CHECK_EQ_INT(0, f.p130_writes);
    CHECK_EQ_INT(MODES_A_SERIAL_CAT, m.mode);
    modes_a_init(&m, MODES_A_SERIAL_CAT, &cfg, &hal);
    CHECK_EQ_INT(1, f.p130_writes); /* a real mode selection drives the link line low */
}

/* The mode 4 handlers return early for the K3 twin: the ones that run for it report no 8V changes (radio unit) and leave
 * the key line alone in the idle and error states (control panel). A mode 10 or a real mode 4 unit does both. */
static void fallback_k3_twin_reports_no_8v(void)
{
    struct fake f;
    struct modes_a m;

    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 14;
    m.in.sense_8v = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, count_info(&f, "8VOn"));
    CHECK_EQ_INT(2, m.last_8v_sent);

    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cfg.program_mode = 10;
    m.in.sense_8v = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, count_info(&f, "8VOn"));

    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    m.cfg.program_mode = 14;
    f.state = SIP_STATE_IDLE;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.p326_writes);
    CHECK_EQ_INT(2, m.last_8v_sent);

    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    f.state = SIP_STATE_IDLE;
    modes_a_periodic(&m);
    CHECK_EQ_INT(1, f.p326_writes);
}

/* The CI-V panel loop re-issues the error LED on every pass in the error state; the other panel loops write it once. */
static void civ_panel_reissues_error_led(void)
{
    struct fake f;
    struct modes_a m;

    setup(&f, &m, MODES_A_ICOM_CIV, true);
    f.state = SIP_STATE_ERROR;
    modes_a_periodic(&m);
    CHECK_EQ_INT(MODES_A_LED_ERROR, f.led[1]);
    f.led[1] = 0;
    modes_a_periodic(&m);
    CHECK_EQ_INT(MODES_A_LED_ERROR, f.led[1]);

    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    f.state = SIP_STATE_ERROR;
    modes_a_periodic(&m);
    f.led[1] = 0;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.led[1]);
}

/* The CAT reply flag belongs to the mode 4 supervisor: answering a call in mode 1 or 3 leaves it alone. */
static void answer_clears_cat_reply_flag_in_mode4_only(void)
{
    struct fake f;
    struct modes_a m;

    setup(&f, &m, MODES_A_FT8X7, false);
    m.cat_reply_seen = true;
    f.state = SIP_STATE_RINGING;
    modes_a_periodic(&m);
    CHECK(m.cat_reply_seen);
}

static void mode4_answer_resets_cat_reply_flag(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, false);
    m.cat_reply_seen = true;
    f.state = SIP_STATE_RINGING;
    m.in.negotiated_quality = 3;
    modes_a_periodic(&m);
    CHECK(!m.cat_reply_seen);
    CHECK_EQ_INT(1, f.p130);
    CHECK_EQ_INT(3, f.coding);
}

/* ---- init and supervisor details ---------------------------------------- */

static void init_state(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, false);
    CHECK_EQ_INT(0, f.p130);
    CHECK_EQ_INT(1, f.p130_writes);
    CHECK_EQ_INT(30, m.retry_timer);
    CHECK_EQ_INT(2, m.last_8v_sent);
    CHECK_EQ_INT(2, m.remote_disconnect);
    CHECK_EQ_INT(1000, m.comm_test_count);

    setup(&f, &m, MODES_A_FT8X7, true);
    CHECK_EQ_INT(0, f.p130_writes);
    setup(&f, &m, MODES_A_TRANSPARENT, false);
    CHECK_EQ_INT(0, f.p130_writes);
}

static void periodic_does_nothing_without_a_link(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_SERIAL_CAT, true);
    f.link = false;
    m.in.sense_8v = true;
    modes_a_periodic(&m);
    CHECK_EQ_INT(0, f.sip_calls);
}

static void panel_error_state_redials_and_shows_led(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_FT8X7, true);
    f.state = SIP_STATE_ERROR;
    m.retry_timer = 0;
    modes_a_connect_request(&m);
    modes_a_periodic(&m);
    CHECK_EQ_INT(SIP_CMD_CALL, f.sip_cmd[0]);
    CHECK_EQ_INT(MODES_A_LED_ERROR, f.led[1]);
    CHECK(strstr(f.log, "CP-> radio wanted on, calling again after an error") != NULL);
}

static void panel_other_state_redial_forces_error_state(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_ICOM_CIV, true);
    f.state = SIP_STATE_REGISTERING;
    m.retry_timer = 0;
    modes_a_connect_request(&m);
    modes_a_periodic(&m);
    CHECK_EQ_INT(SIP_CMD_CALL, f.sip_cmd[0]);
    CHECK(strstr(f.log, "CP-> radio wanted on, calling again (call state 4)") != NULL);
}

static void radio_unit_connect_request_is_a_sip_message(void)
{
    struct fake f;
    struct modes_a m;
    setup(&f, &m, MODES_A_ICOM_CIV, false);
    modes_a_connect_request(&m);
    CHECK_EQ_INT(SIP_CMD_INFO, f.sip_cmd[0]);
    CHECK_EQ_STR("RemoteDisconnect", f.sip_arg[0]);
}

int main(void)
{
    RUN(mode0_every_byte_is_a_datagram);
    RUN(mode0_udp_payload_goes_to_com0);
    RUN(mode0_radio_unit_does_not_arm_watchdog);
    RUN(mode0_eom_over_sip_drives_ptt);
    RUN(mode0_sense_line_is_sent_as_eom);
    RUN(mode0_panel_dials_on_request_and_hangs_up);
    RUN(mode0_radio_answers_a_call);
    RUN(mode1_frames_are_cut_at_fe_and_fd);
    RUN(mode1_panel_mutes_on_status_frame);
    RUN(mode1_one_frame_per_pass);
    RUN(mode1_udp_rewraps_the_frame);
    RUN(mode1_radio_watchdog_hangs_up);
    RUN(mode1_radio_supervisor_drives_link_pin);
    RUN(radio_unit_signals_8v_line);
    RUN(panel_signals_ptt_inputs_as_8v);
    RUN(panel_fsk_uses_fsk_names_and_skips_mute);
    RUN(sip_8v_messages);
    RUN(keyer_ptt_and_rtp_ptt_exclude_each_other);
    RUN(mode2_power_on_fe_counts);
    RUN(mode2_radio_sends_power_command_once);
    RUN(mode2_radio_presses_power_button_without_usb);
    RUN(mode2_radio_idle_with_radio_on_holds_button);
    RUN(mode2_panel_forwards_head_frames_and_mutes);
    RUN(mode2_panel_forwards_one_keepalive_in_a_thousand);
    RUN(mode2_radio_keepalive_toward_head);
    RUN(mode2_udp_tracks_flags_and_forwards);
    RUN(mode2_ptt_sends_head_frame);
    RUN(mode2_onoff_over_sip);
    RUN(mode2_panel_reports_power_switch);
    RUN(mode2_panel_hangs_up_when_head_power_goes_off);
    RUN(mode2_panel_first_connect);
    RUN(mode2_comm_timeout_cuts_power);
    RUN(mode3_flushes_on_idle_timeout);
    RUN(mode3_radio_mirrors_to_antenna_switch);
    RUN(mode3_flushes_a_full_buffer);
    RUN(mode3_char_timer_restarts_on_each_byte);
    RUN(mode3_udp_forwards_and_arms_watchdog);
    RUN(mode4_collects_until_semicolon);
    RUN(mode4_overflow_drops_bytes);
    RUN(mode4_com1_cross_routing);
    RUN(mode4_not_in_call_sends_nothing);
    RUN(mode4_udp_is_cut_at_first_semicolon);
    RUN(mode4_yaesu_power_commands);
    RUN(leave_radio_on_after_call);
    RUN(leave_radio_on_mode2_does_not_press_the_button);
    RUN(fallback_power_routing);
    RUN(fallback_init_does_not_touch_pins);
    RUN(fallback_k3_twin_reports_no_8v);
    RUN(civ_panel_reissues_error_led);
    RUN(answer_clears_cat_reply_flag_in_mode4_only);
    RUN(mode4_answer_resets_cat_reply_flag);
    RUN(init_state);
    RUN(periodic_does_nothing_without_a_link);
    RUN(panel_error_state_redials_and_shows_led);
    RUN(panel_other_state_redial_forces_error_state);
    RUN(radio_unit_connect_request_is_a_sip_message);
    return test_report("modes_a");
}
