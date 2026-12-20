/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/winkeyer/winkeyer.h"
#include "test.h"

#define MAX_SERIAL 512
#define MAX_EVENTS 64
#define MAX_TONES 16

struct tone {
    uint16_t hz;
    uint8_t volume;
    uint16_t ms;
};

struct mock {
    uint8_t serial[WINKEYER_PORT_COUNT + 1][MAX_SERIAL];
    size_t serial_len[WINKEYER_PORT_COUNT + 1];
    bool port_mode[WINKEYER_PORT_COUNT + 1];
    unsigned wpm;
    bool in_call;
    struct winkeyer_key_event events[MAX_EVENTS];
    size_t event_count;
    struct tone tones[MAX_TONES];
    size_t tone_count;
    char console[512];
};

static void mock_serial_write(void *ctx, unsigned port, const uint8_t *data, size_t len)
{
    struct mock *m = ctx;
    for (size_t i = 0; i < len && m->serial_len[port] < MAX_SERIAL; ++i) {
        m->serial[port][m->serial_len[port]++] = data[i];
    }
}

static bool mock_port_is_winkeyer(void *ctx, unsigned port)
{
    return ((struct mock *)ctx)->port_mode[port];
}

static unsigned mock_speed(void *ctx)
{
    return ((struct mock *)ctx)->wpm;
}

static bool mock_call_active(void *ctx)
{
    return ((struct mock *)ctx)->in_call;
}

static void mock_key_event(void *ctx, const struct winkeyer_key_event *event)
{
    struct mock *m = ctx;
    if (m->event_count < MAX_EVENTS) {
        m->events[m->event_count++] = *event;
    }
}

static void mock_sidetone(void *ctx, uint16_t hz, uint8_t volume, uint16_t ms)
{
    struct mock *m = ctx;
    if (m->tone_count < MAX_TONES) {
        m->tones[m->tone_count++] = (struct tone){hz, volume, ms};
    }
}

static void mock_print(void *ctx, const char *text)
{
    struct mock *m = ctx;
    size_t used = strlen(m->console);

    if (used + strlen(text) < sizeof m->console) {
        strcpy(m->console + used, text);
    }
}

struct fixture {
    struct mock mock;
    struct winkeyer wk;
};

static void setup(struct fixture *f)
{
    memset(f, 0, sizeof *f);
    f->mock.port_mode[1] = true;
    f->mock.wpm = 20; /* dit 60 ms, dah 180 ms */
    f->mock.in_call = true;
    const struct winkeyer_config config = {
        .control_panel = true,
        .keyer_enabled = true,
        .dah_ratio_x10 = WINKEYER_DEFAULT_DAH_RATIO_X10,
        .sidetone_hz = WINKEYER_DEFAULT_SIDETONE_HZ,
        .sidetone_volume = WINKEYER_DEFAULT_SIDETONE_VOLUME,
        .key_param = WINKEYER_DEFAULT_KEY_PARAM,
    };
    const struct winkeyer_hal hal = {
        .ctx = &f->mock,
        .serial_write = mock_serial_write,
        .port_is_winkeyer = mock_port_is_winkeyer,
        .speed_wpm = mock_speed,
        .call_active = mock_call_active,
        .key_event = mock_key_event,
        .sidetone = mock_sidetone,
        .print = mock_print,
    };
    winkeyer_init(&f->wk, &config, &hal);
}

static void rx(struct fixture *f, const uint8_t *bytes, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        winkeyer_rx_byte(&f->wk, bytes[i]);
    }
}

#define RX(f, ...)                                                   \
    do {                                                             \
        const uint8_t bytes_[] = {__VA_ARGS__};                      \
        rx((f), bytes_, sizeof bytes_);                              \
    } while (0)

static void rx_text(struct fixture *f, const char *text)
{
    rx(f, (const uint8_t *)text, strlen(text));
}

static void ticks(struct fixture *f, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        winkeyer_tick_ms(&f->wk);
    }
}

static void clear_serial(struct fixture *f)
{
    memset(f->mock.serial_len, 0, sizeof f->mock.serial_len);
}

static size_t port1_len(const struct fixture *f)
{
    return f->mock.serial_len[1];
}

static uint8_t port1(const struct fixture *f, size_t i)
{
    return f->mock.serial[1][i];
}

/* ---- tables ---- */

static void dit_length_follows_paris_timing(void)
{
    CHECK_EQ_INT(60, winkeyer_dit_ms(20));
    CHECK_EQ_INT(240, winkeyer_dit_ms(5));
    CHECK_EQ_INT(0, winkeyer_dit_ms(0));
    CHECK_EQ_INT(44, winkeyer_dit_ms(4)); /* 300 truncated to a byte */
}

static void pattern_table(void)
{
    CHECK_EQ_STR(".-", winkeyer_pattern('A'));
    CHECK_EQ_STR("-----", winkeyer_pattern('0'));
    CHECK_EQ_STR("..--..", winkeyer_pattern('?'));
    CHECK_EQ_STR("-..-.", winkeyer_pattern('/'));
    CHECK_EQ_STR(".-.-", winkeyer_pattern(0xC4));
    CHECK_EQ_STR("", winkeyer_pattern(' '));
    CHECK_EQ_STR("", winkeyer_pattern('a')); /* lower case is not keyed */
    CHECK_EQ_STR("", winkeyer_pattern('@'));
    CHECK_EQ_STR("", winkeyer_pattern(0xFF));
}

/* ---- admin and status commands ---- */

static void host_open_replies_on_winkeyer_ports_only(void)
{
    struct fixture f;
    setup(&f);
    f.mock.port_mode[3] = true;
    RX(&f, 0x00, 0x02);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_REVISION, port1(&f, 0));
    CHECK_EQ_INT(0, f.mock.serial_len[2]);
    CHECK_EQ_INT(1, f.mock.serial_len[3]);
    CHECK_EQ_INT(0, f.wk.cmd_len);
}

static void admin_waits_for_sub_command(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00);
    CHECK_EQ_INT(1, f.wk.cmd_len);
    CHECK_EQ_INT(0, port1_len(&f));
}

static void echo_test_returns_third_byte(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00, 0x04);
    CHECK_EQ_INT(0, port1_len(&f));
    RX(&f, 0x5A);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(0x5A, port1(&f, 0));
}

static void admin_value_replies(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00, 0x07);
    CHECK_EQ_INT(WINKEYER_GET_VALUES_LEN, port1_len(&f));
    for (size_t i = 0; i < port1_len(&f); ++i) {
        CHECK_EQ_INT(0, port1(&f, i));
    }
    clear_serial(&f);
    const uint8_t one_byte_subs[] = {0x05, 0x06, 0x09, 0x10};
    for (size_t i = 0; i < sizeof one_byte_subs; ++i) {
        RX(&f, 0x00, one_byte_subs[i]);
    }
    CHECK_EQ_INT(sizeof one_byte_subs, port1_len(&f));
}

static void admin_without_reply_is_silent(void)
{
    struct fixture f;
    setup(&f);
    f.wk.buffered_wpm = 40;
    RX(&f, 0x00, 0x03); /* host close */
    RX(&f, 0x00, 0x01); /* reset: not implemented */
    RX(&f, 0x00, 0x77); /* unknown */
    CHECK_EQ_INT(0, port1_len(&f));
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(40, f.wk.buffered_wpm);
    RX(&f, 0x00, 0x0A); /* WK1 mode clears the buffered speed */
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
}

static void calibrate_swallows_one_extra_byte(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00, 0x00);
    CHECK_EQ_INT(2, f.wk.cmd_len);
    RX(&f, 'E');
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(0, f.wk.ring_count);
    RX(&f, 0x00, 0x0E, 0x01); /* standalone message: one byte, not a message number */
    RX(&f, 0x00, 0x0F, 0x01); /* load defaults: also only one byte */
    CHECK_EQ_INT(0, f.wk.cmd_len);
    RX(&f, 'T');
    CHECK_EQ_INT(1, f.wk.ring_count);
}

static void speed_pot_byte(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x05, 10, 0, 0); /* minimum 10 wpm */
    CHECK_EQ_INT(10, f.wk.pot_min_wpm);
    RX(&f, 0x07);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(0x8A, port1(&f, 0)); /* 0x80 | (20 - 10) */
    f.mock.wpm = 5;
    RX(&f, 0x07);
    CHECK_EQ_INT(0x80, port1(&f, 1)); /* below the minimum */
    f.mock.wpm = 100;
    RX(&f, 0x07);
    CHECK_EQ_INT(0x80 | ((100 - 10) & 0x3F), port1(&f, 2));
}

static void setup_pot_waits_for_all_parameters(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x05, 12, 5);
    CHECK_EQ_INT(0, f.wk.pot_min_wpm);
    CHECK_EQ_INT(3, f.wk.cmd_len);
    RX(&f, 0);
    CHECK_EQ_INT(12, f.wk.pot_min_wpm);
}

static void tick_reports_speed_changes(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    CHECK_EQ_INT(1, port1_len(&f)); /* first tick: 0 -> 20 */
    CHECK_EQ_INT(0x94, port1(&f, 0)); /* minimum is still 0: 0x80 | 20 */
    f.wk.pot_min_wpm = 15;
    ticks(&f, 5);
    CHECK_EQ_INT(1, port1_len(&f));
    f.mock.wpm = 22;
    ticks(&f, 1);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(0x87, port1(&f, 1));
}

static void status_request_always_answers_idle(void)
{
    struct fixture f;
    setup(&f);
    f.wk.busy_reported = true;
    RX(&f, 0x15);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 0));
}

static void simple_parameter_commands_are_consumed(void)
{
    struct fixture f;
    setup(&f);
    const uint8_t one_param[] = {0x01, 0x06, 0x09, 0x0B, 0x0C, 0x10, 0x12, 0x14};
    for (size_t i = 0; i < sizeof one_param; ++i) {
        RX(&f, one_param[i]);
        CHECK_EQ_INT(1, f.wk.cmd_len);
        RX(&f, 0x20); /* would be a character if it were not a parameter */
        CHECK_EQ_INT(0, f.wk.cmd_len);
    }
    RX(&f, 0x04, 0x20, 0x20);
    RX(&f, 0x13);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, port1_len(&f));
}

static void load_defaults_waits_for_fifteen_parameters(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0F);
    for (int i = 0; i < 14; ++i) {
        RX(&f, 0x41);
    }
    CHECK_EQ_INT(15, f.wk.cmd_len);
    RX(&f, 0x41);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(0, f.wk.ring_count);
}

static void command_buffer_wraps_after_24_bytes(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0F);
    for (int i = 0; i < 22; ++i) {
        f.wk.cmd[1 + i] = 0;
    }
    f.wk.cmd_len = WINKEYER_CMD_MAX; /* as if a long command were pending */
    RX(&f, 'Q');
    CHECK_EQ_INT(1, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.cmd_len);
}

static void speed_commands(void)
{
    struct fixture f;
    setup(&f);
    f.wk.buffered_wpm = 33;
    RX(&f, 0x02, 30);
    CHECK_EQ_INT(30, f.wk.host_wpm);
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
    f.wk.buffered_wpm = 33;
    RX(&f, 0x03, 50); /* weighting: ignored but clears the buffered speed */
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
    CHECK_EQ_INT(30, f.wk.host_wpm);
}

static void mode_register_sets_echo(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0E, 0x04);
    CHECK(f.wk.echo);
    RX(&f, 0x0E, 0xFB);
    CHECK(!f.wk.echo);
}

/* ---- keyer timing ---- */

static void dit_is_keyed_and_gap_follows(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    rx_text(&f, "E");
    f.mock.event_count = 0;
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.mock.event_count);
    CHECK(f.mock.events[0].key_down);
    CHECK_EQ_INT(2, f.mock.events[0].timestamp_ms); /* clock ticked twice */
    CHECK_EQ_INT(WINKEYER_DEFAULT_KEY_PARAM, f.mock.events[0].key_param);
    CHECK_EQ_INT(60, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(1, f.mock.events[0].sequence);
    CHECK(!f.mock.events[1].key_down);
    CHECK_EQ_INT(62, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(2, f.mock.events[1].sequence);
    CHECK_EQ_INT(1, f.mock.tone_count);
    CHECK_EQ_INT(800, f.mock.tones[0].hz);
    CHECK_EQ_INT(20, f.mock.tones[0].volume);
    CHECK_EQ_INT(60, f.mock.tones[0].ms);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(60 + 180, f.wk.countdown_ms); /* element + inter-character gap */
}

static void idle_status_follows_the_gap(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    rx_text(&f, "E");
    ticks(&f, 240);
    CHECK_EQ_INT(1, port1_len(&f)); /* busy only */
    ticks(&f, 1);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 1));
    ticks(&f, 50);
    CHECK_EQ_INT(2, port1_len(&f));
}

static void dah_uses_the_ratio_and_elements_have_gaps(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "A");
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.mock.event_count);
    CHECK_EQ_INT(1, f.mock.events[0].timestamp_ms);
    CHECK_EQ_INT(61, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(1, f.wk.ring_count); /* still being sent */
    CHECK_EQ_INT(120, f.wk.countdown_ms);
    ticks(&f, 119);
    CHECK_EQ_INT(2, f.mock.event_count);
    ticks(&f, 1); /* second element starts on the tick the countdown ends */
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(121, f.mock.events[2].timestamp_ms);
    CHECK_EQ_INT(121 + 180, f.mock.events[3].timestamp_ms);
    CHECK_EQ_INT(180, f.mock.tones[1].ms);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(360, f.wk.countdown_ms);
}

static void custom_dah_ratio(void)
{
    struct fixture f;
    setup(&f);
    f.wk.config.dah_ratio_x10 = 25;
    rx_text(&f, "T");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 150, f.mock.events[1].timestamp_ms);
}

static void sidetone_can_be_disabled(void)
{
    struct fixture f;
    setup(&f);
    f.wk.config.sidetone_hz = 0;
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.mock.tone_count);
    CHECK_EQ_INT(2, f.mock.event_count);
}

static void debug_text_follows_the_console_toggle(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_STR("", f.mock.console);   /* winkeyer-debug is off: only the unconditional lines print */

    setup(&f);
    f.wk.config.debug = true;
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_STR("winkeyer: queued 45\nwinkeyer: 'E' is .\n.\n", f.mock.console);
}

static void word_space_and_unknown_characters_only_add_a_gap(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, " ");
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(0, port1_len(&f) > 1); /* first tick only reports the speed */
    CHECK_EQ_INT(180, f.wk.countdown_ms);
    CHECK_EQ_INT(0, f.wk.ring_count);
    rx_text(&f, "e");
    ticks(&f, 180);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(180, f.wk.countdown_ms);
}

static void ring_resets_when_it_runs_empty(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "EE");
    ticks(&f, 1);
    CHECK_EQ_INT(1, f.wk.ring_count);
    CHECK_EQ_INT(1, f.wk.ring_head);
    ticks(&f, 240);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.ring_head);
    CHECK_EQ_INT(0, f.wk.ring_tail);
}

static void host_set_speed_overrides_the_source(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 30); /* dit 40 ms */
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(40, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(40 + 120, f.wk.countdown_ms);
    RX(&f, 0x02, 0); /* back to the speed source */
    rx_text(&f, "E");
    f.wk.countdown_ms = 0;
    ticks(&f, 1);
    CHECK_EQ_INT(60, f.mock.events[2].dit_ms);
}

static void keying_does_nothing_unless_control_panel_and_keyer(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "E");
    f.wk.config.control_panel = false;
    ticks(&f, 10);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(0, port1_len(&f));
    f.wk.config.control_panel = true;
    f.wk.config.keyer_enabled = false;
    ticks(&f, 10);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(1, f.wk.ring_count);
}

static void echo_follows_each_sent_character(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    CHECK_EQ_INT('E', port1(&f, 1));
}

static void echo_includes_spaces(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, " ");
    ticks(&f, 1);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(' ', port1(&f, 0));
}

static void without_a_call_text_is_discarded(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "AB");
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(1, f.wk.ring_count);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    CHECK_EQ_INT('A', port1(&f, 1));
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT('B', port1(&f, 2));
    /* the idle status is never sent in this state */
    ticks(&f, 100);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK(f.wk.busy_reported);
}

static void without_a_call_buffered_commands_use_their_length(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    RX(&f, 0x1B, 'A', 'R'); /* 3 bytes */
    RX(&f, 0x1C, 30);       /* 2 bytes */
    RX(&f, 0x1F);           /* 1 byte */
    CHECK_EQ_INT(6, f.wk.ring_count);
    ticks(&f, 1);
    CHECK_EQ_INT(3, f.wk.ring_count);
    ticks(&f, 1);
    CHECK_EQ_INT(1, f.wk.ring_count);
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.wk.ring_count);
}

/* ---- buffered commands ---- */

static void buffered_speed_change_applies_to_following_text(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1C, 30);
    rx_text(&f, "E");
    CHECK_EQ_INT(3, f.wk.ring_count);
    ticks(&f, 1); /* command */
    CHECK_EQ_INT(30, f.wk.buffered_wpm);
    CHECK_EQ_INT(1, f.wk.ring_count);
    ticks(&f, 1);
    CHECK_EQ_INT(40, f.mock.events[0].dit_ms);
}

static void buffered_speed_takes_priority_and_can_be_cancelled(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 15);                 /* host speed: dit 80 */
    RX(&f, 0x1C, 30, 'E', 0x1E, 'E'); /* 40, then cancelled */
    ticks(&f, 2);
    CHECK_EQ_INT(40, f.mock.events[0].dit_ms);
    ticks(&f, 160);                   /* element + gap, then the cancel command */
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
    ticks(&f, 1);
    CHECK_EQ_INT(80, f.mock.events[2].dit_ms);
}

static void buffered_wait_holds_until_seconds_elapse(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1A, 2);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.wk.wait_seconds);
    CHECK_EQ_INT(1, f.wk.ring_count);
    ticks(&f, 50);
    CHECK_EQ_INT(0, f.mock.event_count);
    winkeyer_tick_second(&f.wk);
    ticks(&f, 5);
    CHECK_EQ_INT(0, f.mock.event_count);
    winkeyer_tick_second(&f.wk);
    winkeyer_tick_second(&f.wk); /* stays at zero */
    CHECK_EQ_INT(0, f.wk.wait_seconds);
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.mock.event_count);
}

static void merge_shortens_the_gap_after_one_character(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1B, 'E', 'E');
    ticks(&f, 1);
    CHECK(f.wk.merge_pending);
    CHECK_EQ_INT(2, f.wk.ring_count);
    ticks(&f, 1);
    CHECK(!f.wk.merge_pending);
    CHECK_EQ_INT(60 + 60, f.wk.countdown_ms); /* one dit instead of three */
    ticks(&f, 120);
    CHECK_EQ_INT(60 + 180, f.wk.countdown_ms); /* second character: normal gap */
}

static void merge_needs_both_characters(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1B, 'A');
    CHECK_EQ_INT(0, f.wk.ring_count);
    RX(&f, 'R');
    CHECK_EQ_INT(3, f.wk.ring_count);
}

static void buffered_ptt_and_key_commands_skip_their_parameter(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x18, 1, 0x19, 5, 0x1D, 9, 0x1F, 0x1F);
    rx_text(&f, "E");
    CHECK_EQ_INT(9, f.wk.ring_count);
    ticks(&f, 5);
    CHECK_EQ_INT(0, f.mock.event_count);
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.mock.event_count);
}

static void unknown_buffered_bytes_are_dropped(void)
{
    struct fixture f;
    setup(&f);
    f.wk.ring[0] = 0x03;
    f.wk.ring_count = 1;
    f.wk.ring_tail = 1;
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, f.mock.event_count);
}

/* ---- buffer editing ---- */

static void backspace_keeps_the_last_character(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "ABC");
    RX(&f, 0x08);
    CHECK_EQ_INT(2, f.wk.ring_count);
    CHECK_EQ_INT(2, f.wk.ring_tail);
    RX(&f, 0x08);
    CHECK_EQ_INT(1, f.wk.ring_count);
    RX(&f, 0x08);
    CHECK_EQ_INT(1, f.wk.ring_count);
    rx_text(&f, "X");
    CHECK_EQ_INT('X', f.wk.ring[1]);
}

static void backspace_wraps_the_tail(void)
{
    struct fixture f;
    setup(&f);
    f.wk.ring_count = 3;
    f.wk.ring_tail = 0;
    RX(&f, 0x08);
    CHECK_EQ_INT(127, f.wk.ring_tail);
}

static void clear_buffer_reports_idle_when_busy(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "AB");
    ticks(&f, 1);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0A);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.ring_head);
    CHECK_EQ_INT(0, f.wk.ring_tail);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 0));
    RX(&f, 0x0A);
    CHECK_EQ_INT(1, port1_len(&f)); /* nothing owed any more */
}

static void clear_buffer_mid_character_keeps_the_remaining_elements_for_now(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "A");
    ticks(&f, 1);
    RX(&f, 0x0A);
    CHECK_EQ_STR("-", f.wk.pattern);
    ticks(&f, 119); /* countdown still running */
    CHECK_EQ_STR("-", f.wk.pattern);
    ticks(&f, 1);   /* countdown ends with an empty ring: element pointer reset */
    CHECK_EQ_STR("", f.wk.pattern);
    rx_text(&f, "A");
    ticks(&f, 1);
    CHECK_EQ_INT(4, f.mock.event_count); /* A restarts from its first element */
    CHECK_EQ_INT(60, f.mock.tones[1].ms);
}

static void text_after_clear_resumes_an_unfinished_character(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "A");
    ticks(&f, 1);
    RX(&f, 0x0A);
    rx_text(&f, "E");
    f.wk.countdown_ms = 0;
    ticks(&f, 1);
    CHECK_EQ_INT(180, f.mock.tones[1].ms); /* the pending dash of the aborted A */
}

static void overflow_drops_bytes_and_echoes_them(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    for (unsigned i = 0; i < WINKEYER_BUFFER_SIZE; ++i) {
        RX(&f, 'A');
    }
    CHECK_EQ_INT(128, f.wk.ring_count);
    RX(&f, 'B');
    CHECK_EQ_INT(128, f.wk.ring_count);
    CHECK_EQ_INT(0, port1_len(&f)); /* echo off: dropped silently */
    RX(&f, 0x0E, 0x04);
    RX(&f, 'C');
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT('C', port1(&f, 0));
    CHECK_EQ_INT(128, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.ring_tail);
}

static void ring_wraps_around(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    for (unsigned i = 0; i < 100; ++i) {
        RX(&f, 'A');
    }
    ticks(&f, 90);
    CHECK_EQ_INT(10, f.wk.ring_count);
    for (unsigned i = 0; i < 100; ++i) {
        RX(&f, 'B');
    }
    CHECK_EQ_INT(110, f.wk.ring_count);
    CHECK_EQ_INT(72, f.wk.ring_tail);
}

static void pointer_commands_move_the_append_position(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "ABC");
    RX(&f, 0x16, 0x02, 0x01);
    CHECK_EQ_INT(1, f.wk.ring_tail);
    CHECK(!f.wk.insert_mode);
    rx_text(&f, "X");
    CHECK_EQ_INT('X', f.wk.ring[1]);
    CHECK_EQ_INT(4, f.wk.ring_count);
    RX(&f, 0x16, 0x00);
    CHECK_EQ_INT(0, f.wk.ring_tail);
}

static void pointer_command_waits_for_its_parameter(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x16);
    CHECK_EQ_INT(1, f.wk.cmd_len);
    RX(&f, 0x02);
    CHECK_EQ_INT(2, f.wk.cmd_len);
    RX(&f, 7);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(7, f.wk.ring_tail);
    RX(&f, 0x16, 0x09);
    CHECK_EQ_INT(0, f.wk.cmd_len); /* unknown sub-command */
}

static void insert_mode_shifts_the_queue(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "ABC");
    RX(&f, 0x16, 0x01, 0x01);
    CHECK(f.wk.insert_mode);
    rx_text(&f, "Z");
    CHECK_EQ_INT(4, f.wk.ring_count);
    CHECK_EQ_INT('A', f.wk.ring[0]);
    CHECK_EQ_INT('B', f.wk.ring[1]);
    CHECK_EQ_INT('Z', f.wk.ring[2]);
    CHECK_EQ_INT('C', f.wk.ring[3]);
    CHECK_EQ_INT(2, f.wk.ring_tail);
    rx_text(&f, "Y");
    CHECK_EQ_INT('Z', f.wk.ring[2]);
    CHECK_EQ_INT('Y', f.wk.ring[3]);
    CHECK_EQ_INT('C', f.wk.ring[4]);
    CHECK_EQ_INT(5, f.wk.ring_count);
    RX(&f, 0x16, 0x00); /* reset leaves insert mode */
    CHECK(!f.wk.insert_mode);
}

static void insert_at_the_end_just_appends(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "AB");
    RX(&f, 0x16, 0x01, 0x01);
    rx_text(&f, "C"); /* position 2 is past the queue */
    CHECK_EQ_INT('C', f.wk.ring[2]);
    CHECK_EQ_INT(3, f.wk.ring_count);
}

static void fill_with_nulls_stops_at_the_buffer_end(void)
{
    struct fixture f;
    setup(&f);
    memset(f.wk.ring, 'x', sizeof f.wk.ring);
    RX(&f, 0x16, 0x02, 126);
    RX(&f, 0x16, 0x03, 5);
    CHECK_EQ_INT('x', f.wk.ring[125]);
    CHECK_EQ_INT(0, f.wk.ring[126]);
    CHECK_EQ_INT(0, f.wk.ring[127]);
    CHECK_EQ_INT('x', f.wk.ring[0]);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(126, f.wk.ring_tail);
}

static void pointer_positions_outside_the_buffer_are_ignored(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x16, 0x01, 200);
    CHECK_EQ_INT(0, f.wk.ring_tail);
    CHECK(!f.wk.insert_mode);
    CHECK_EQ_INT(0, f.wk.cmd_len);
}

/* ---- paddle ---- */

static void paddle_flushes_and_locks_buffered_commands(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "ABC");
    RX(&f, 0x16, 0x01, 0x01);
    winkeyer_paddle(&f.wk, true);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK(!f.wk.insert_mode);
    CHECK(f.wk.paddle_lock);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BREAKIN_BUSY, port1(&f, 0));

    RX(&f, 0x19, 1);       /* refused */
    RX(&f, 0x1F);          /* refused */
    RX(&f, 0x1B, 'A', 'R');
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    rx_text(&f, "E");      /* plain text is still accepted */
    CHECK_EQ_INT(1, f.wk.ring_count);

    winkeyer_paddle(&f.wk, false);
    CHECK(!f.wk.paddle_lock);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 1));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 2));
}

static void paddle_is_ignored_when_keyer_disabled(void)
{
    struct fixture f;
    setup(&f);
    f.wk.config.keyer_enabled = false;
    rx_text(&f, "A");
    winkeyer_paddle(&f.wk, true);
    CHECK_EQ_INT(1, f.wk.ring_count);
    CHECK(!f.wk.paddle_lock);
    CHECK_EQ_INT(0, port1_len(&f));
}

static void all_winkeyer_ports_receive_output(void)
{
    struct fixture f;
    setup(&f);
    f.mock.port_mode[2] = true;
    f.mock.port_mode[3] = true;
    RX(&f, 0x15);
    for (unsigned p = 1; p <= 3; ++p) {
        CHECK_EQ_INT(1, f.mock.serial_len[p]);
        CHECK_EQ_INT(WINKEYER_STATUS_IDLE, f.mock.serial[p][0]);
    }
}

int main(void)
{
    RUN(dit_length_follows_paris_timing);
    RUN(pattern_table);
    RUN(host_open_replies_on_winkeyer_ports_only);
    RUN(admin_waits_for_sub_command);
    RUN(echo_test_returns_third_byte);
    RUN(admin_value_replies);
    RUN(admin_without_reply_is_silent);
    RUN(calibrate_swallows_one_extra_byte);
    RUN(speed_pot_byte);
    RUN(setup_pot_waits_for_all_parameters);
    RUN(tick_reports_speed_changes);
    RUN(status_request_always_answers_idle);
    RUN(simple_parameter_commands_are_consumed);
    RUN(load_defaults_waits_for_fifteen_parameters);
    RUN(command_buffer_wraps_after_24_bytes);
    RUN(speed_commands);
    RUN(mode_register_sets_echo);
    RUN(dit_is_keyed_and_gap_follows);
    RUN(idle_status_follows_the_gap);
    RUN(dah_uses_the_ratio_and_elements_have_gaps);
    RUN(custom_dah_ratio);
    RUN(sidetone_can_be_disabled);
    RUN(debug_text_follows_the_console_toggle);
    RUN(word_space_and_unknown_characters_only_add_a_gap);
    RUN(ring_resets_when_it_runs_empty);
    RUN(host_set_speed_overrides_the_source);
    RUN(keying_does_nothing_unless_control_panel_and_keyer);
    RUN(echo_follows_each_sent_character);
    RUN(echo_includes_spaces);
    RUN(without_a_call_text_is_discarded);
    RUN(without_a_call_buffered_commands_use_their_length);
    RUN(buffered_speed_change_applies_to_following_text);
    RUN(buffered_speed_takes_priority_and_can_be_cancelled);
    RUN(buffered_wait_holds_until_seconds_elapse);
    RUN(merge_shortens_the_gap_after_one_character);
    RUN(merge_needs_both_characters);
    RUN(buffered_ptt_and_key_commands_skip_their_parameter);
    RUN(unknown_buffered_bytes_are_dropped);
    RUN(backspace_keeps_the_last_character);
    RUN(backspace_wraps_the_tail);
    RUN(clear_buffer_reports_idle_when_busy);
    RUN(clear_buffer_mid_character_keeps_the_remaining_elements_for_now);
    RUN(text_after_clear_resumes_an_unfinished_character);
    RUN(overflow_drops_bytes_and_echoes_them);
    RUN(ring_wraps_around);
    RUN(pointer_commands_move_the_append_position);
    RUN(pointer_command_waits_for_its_parameter);
    RUN(insert_mode_shifts_the_queue);
    RUN(insert_at_the_end_just_appends);
    RUN(fill_with_nulls_stops_at_the_buffer_end);
    RUN(pointer_positions_outside_the_buffer_are_ignored);
    RUN(paddle_flushes_and_locks_buffered_commands);
    RUN(paddle_is_ignored_when_keyer_disabled);
    RUN(all_winkeyer_ports_receive_output);
    return test_report("winkeyer");
}
