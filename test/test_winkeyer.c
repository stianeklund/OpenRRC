/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/keyer/cw_keyer.h"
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
    unsigned tone_stops;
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

static void mock_sidetone_stop(void *ctx)
{
    ((struct mock *)ctx)->tone_stops++;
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
        .sidetone_on = true,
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
        .sidetone_stop = mock_sidetone_stop,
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

/* Length of the second key-down of the run. */
static uint32_t second_element_ms(const struct fixture *f)
{
    return f->mock.events[3].timestamp_ms - f->mock.events[2].timestamp_ms;
}

/* ---- tables ---- */

static void dit_length_follows_paris_timing(void)
{
    CHECK_EQ_INT(60, winkeyer_dit_ms(20));
    CHECK_EQ_INT(240, winkeyer_dit_ms(5));
    CHECK_EQ_INT(0, winkeyer_dit_ms(0));
    CHECK_EQ_INT(44, winkeyer_dit_ms(4)); /* 300 truncated to a byte */
}

static const char *pattern_of(uint8_t character, char text[WINKEYER_PATTERN_MAX])
{
    (void)winkeyer_pattern(character, text);
    return text;
}

static void pattern_table(void)
{
    char text[WINKEYER_PATTERN_MAX];

    CHECK_EQ_STR(".-", pattern_of('A', text));
    CHECK_EQ_STR("-----", pattern_of('0', text));
    CHECK_EQ_STR("..--..", pattern_of('?', text));
    CHECK_EQ_STR("-..-.", pattern_of('/', text));
    CHECK_EQ_STR(".-.-", pattern_of(0xC4, text));
    CHECK_EQ_STR("", pattern_of(' ', text));
    CHECK_EQ_STR("", pattern_of('|', text));    /* timing, not elements */
    CHECK_EQ_STR("", pattern_of('a', text));    /* lower case is not keyed */
    CHECK_EQ_STR("", pattern_of('#', text));
    CHECK_EQ_STR("", pattern_of(0xFF, text));
    CHECK_EQ_INT(2, winkeyer_pattern('A', text));
}

static void winkeyer_prosign_characters(void)
{
    char text[WINKEYER_PATTERN_MAX];

    CHECK_EQ_STR(".-..-.", pattern_of('"', text));   /* RR */
    CHECK_EQ_STR("...-..-", pattern_of('$', text));  /* SX, the longest */
    CHECK_EQ_STR(".----.", pattern_of('\'', text)); /* WG */
    CHECK_EQ_STR(".-.-.", pattern_of('<', text));    /* AR */
    CHECK_EQ_STR("...-.-", pattern_of('>', text));   /* SK */
    CHECK_EQ_STR(".--.-.", pattern_of('@', text));   /* AC */
    CHECK_EQ_STR(".-...", pattern_of('[', text));    /* AS */
    CHECK_EQ_STR("-..-.", pattern_of('\\', text));  /* DN */
    CHECK_EQ_STR("-.--.", pattern_of(']', text));    /* KN */
    CHECK_EQ_STR("---...", pattern_of(':', text));   /* usual Morse kept */
}

/* Every character v2.95 keys (the radio site's table) is keyed the same way. */
static void v295_characters_are_unchanged(void)
{
    char text[WINKEYER_PATTERN_MAX];

    for (unsigned c = 0; c < 256; ++c) {
        const char *v295 = cw_keyer_pattern((uint8_t)c);
        if (*v295 != '\0') {
            CHECK_EQ_STR(v295, pattern_of((uint8_t)c, text));
        }
    }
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
    RX(&f, 0x00, 0x03); /* host close */
    RX(&f, 0x00, 0x01); /* reset */
    RX(&f, 0x00, 0x77); /* unknown */
    CHECK_EQ_INT(0, port1_len(&f));
    CHECK_EQ_INT(0, f.wk.cmd_len);
    f.wk.buffered_wpm = 40;
    RX(&f, 0x00, 0x77);
    CHECK_EQ_INT(40, f.wk.buffered_wpm);
    RX(&f, 0x00, 0x0A); /* WK1 mode clears the buffered speed */
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
}

/* Host close ends the host's session: its speed, buffered speed, pause and echo go, the unit's speed applies again
 * (v2.95 kept a host's fixed speed after the program closed). */
static void host_close_ends_the_session(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 30, 0x0E, 0x04, 0x06, 0x01);
    f.wk.buffered_wpm = 35;
    RX(&f, 0x00, 0x03);
    CHECK_EQ_INT(0, f.wk.host_wpm);
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
    CHECK(!f.wk.paused);
    CHECK(!f.wk.echo);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(60, f.mock.events[0].dit_ms);           /* the speed source's 20 wpm */
}

/* Admin reset: the session ends and the buffer is cleared, idle reported (v2.95 ignored it). */
static void admin_reset_clears_the_buffer(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 30);
    rx_text(&f, "ABC");
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x00, 0x01);
    CHECK_EQ_INT(0, f.wk.ring_count);
    CHECK_EQ_INT(0, f.wk.elements);
    CHECK_EQ_INT(0, f.wk.host_wpm);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 0));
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

static void status_request_reports_the_current_state(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x15);
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 0));
    f.wk.busy_reported = true;
    RX(&f, 0x15);
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 1));
    f.wk.wait_seconds = 3;
    RX(&f, 0x15);
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY | WINKEYER_STATUS_WAIT, port1(&f, 2));
    CHECK_EQ_INT(3, port1_len(&f));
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

static void space_adds_four_dits_and_unknown_characters_nothing(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, " ");
    ticks(&f, 1);
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(0, port1_len(&f) > 1); /* first tick only reports the speed */
    CHECK_EQ_INT(240, f.wk.countdown_ms);
    CHECK_EQ_INT(0, f.wk.ring_count);
    rx_text(&f, "e#");
    ticks(&f, 241);                     /* dropped one per tick once the space ends */
    CHECK_EQ_INT(0, f.mock.event_count);
    CHECK_EQ_INT(0, f.wk.countdown_ms);
    CHECK_EQ_INT(0, f.wk.ring_count);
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

/* A letter is echoed once it has been sent: on the key-up of its last element, before the idle status. */
static void echo_follows_each_sent_character(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "E");
    ticks(&f, 1);                                        /* key-down; key-up 60 ms later */
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    ticks(&f, 59);
    CHECK_EQ_INT(1, port1_len(&f));
    ticks(&f, 1);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT('E', port1(&f, 1));
    CHECK_EQ_INT(2 + 60, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(2 + 60, f.wk.now_ms);
    ticks(&f, 180);                                      /* letter space, then idle */
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 2));

    setup(&f);                                           /* A: after its dah, not when the dah starts */
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "A");
    ticks(&f, 1);
    clear_serial(&f);
    ticks(&f, 120 + 179);
    CHECK_EQ_INT(0, port1_len(&f));
    ticks(&f, 1);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT('A', port1(&f, 0));
    CHECK_EQ_INT(f.mock.events[3].timestamp_ms, f.wk.now_ms);
}

/* A space is echoed (as v2.95 does) once its time is over. */
static void echo_includes_spaces(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, " ");
    ticks(&f, 240);
    CHECK_EQ_INT(0, port1_len(&f));
    ticks(&f, 1);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(' ', port1(&f, 0));
}

/* Clear buffer ends the character in progress: it is not echoed, and no echo turns up after the clear. */
static void clear_buffer_cancels_a_pending_echo(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "T");
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x0A);
    ticks(&f, 1000);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 0));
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
    CHECK_EQ_INT(4, port1_len(&f));
    CHECK_EQ_INT('B', port1(&f, 2));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 3));    /* v2.95 left the status at busy */
    ticks(&f, 100);
    CHECK_EQ_INT(4, port1_len(&f));
    CHECK(!f.wk.busy_reported);
}

/* The call ends in the middle of a character: its remaining elements are not keyed when the next call starts. */
static void a_character_cut_by_the_end_of_a_call_is_abandoned(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "O");
    ticks(&f, 1);                                        /* the first dah of O */
    f.mock.in_call = false;
    rx_text(&f, "E");
    ticks(&f, 240 + 2);                                  /* O and E are dropped */
    CHECK_EQ_INT(0, f.wk.ring_count);
    f.mock.in_call = true;
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(60, f.mock.tones[1].ms);                /* E, not the second dah of O */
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

/* A message that ends with a buffered command still ends with the idle status (v2.95 left the host at busy). */
static void idle_follows_a_trailing_buffered_command(void)
{
    static const uint8_t endings[][2] = {{0x1F, 0}, {0x1E, 0}, {0x18, 0x00}, {0x1C, 30}, {0x19, 1}};

    for (size_t i = 0; i < sizeof endings / sizeof endings[0]; ++i) {
        struct fixture f;
        setup(&f);
        ticks(&f, 1);
        clear_serial(&f);
        rx_text(&f, "E");
        rx(&f, endings[i], endings[i][0] == 0x1F || endings[i][0] == 0x1E ? 1u : 2u);
        ticks(&f, 240);
        CHECK_EQ_INT(1, port1_len(&f));
        ticks(&f, 1);                                    /* the command runs as the letter space ends */
        CHECK_EQ_INT(0, f.wk.ring_count);
        CHECK_EQ_INT(2, port1_len(&f));
        CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 1));
    }
}

/* A wait at the end of a message: busy until it is over. */
static void idle_follows_a_trailing_wait(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    rx_text(&f, "E");
    RX(&f, 0x1A, 1);
    ticks(&f, 241);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY | WINKEYER_STATUS_WAIT, port1(&f, 1));
    winkeyer_tick_second(&f.wk);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 2));
}

/* Below WinKeyer's 5 wpm the dit would not fit the key event's byte (v2.95 keyed 4 wpm with a 44 ms dit): 5 wpm. */
static void speeds_below_five_wpm_key_at_five(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 4);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(240, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(1 + 240, f.mock.events[1].timestamp_ms);

    setup(&f);
    f.mock.wpm = 0;                                      /* the speed source has none */
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(240, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(240 + 720, f.wk.countdown_ms);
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

/* Clear buffer ends the character in progress; the element on the air and its space still run out. */
static void clear_buffer_mid_character_drops_the_remaining_elements(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "A");
    ticks(&f, 1);
    RX(&f, 0x0A);
    CHECK_EQ_INT(0, f.wk.elements);
    CHECK_EQ_INT(120, f.wk.countdown_ms);
    rx_text(&f, "A");
    ticks(&f, 119);                      /* the dit of the aborted A and its space */
    CHECK_EQ_INT(2, f.mock.event_count);
    ticks(&f, 1);
    CHECK_EQ_INT(4, f.mock.event_count); /* the new A starts from its first element */
    CHECK_EQ_INT(60, f.mock.tones[1].ms);
}

/* v2.95 keyed the rest of the aborted character in place of the first one queued after the clear. */
static void text_after_clear_starts_a_new_character(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "A");
    ticks(&f, 1);
    RX(&f, 0x0A);
    rx_text(&f, "E");
    clear_serial(&f);
    ticks(&f, 120);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(60, f.mock.tones[1].ms); /* E, not the pending dah of A */
    ticks(&f, 60 + 180);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(3, port1_len(&f));       /* busy, E echoed, idle: no A */
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    CHECK_EQ_INT('E', port1(&f, 1));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 2));
}

/* Clear buffer also ends a running 1Ah wait: text sent after it is keyed at once. */
static void clear_buffer_ends_a_wait(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1A, 5);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(5, f.wk.wait_seconds);
    RX(&f, 0x0A);
    CHECK_EQ_INT(0, f.wk.wait_seconds);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(2, f.mock.event_count);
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
    CHECK_EQ_INT(1, port1_len(&f)); /* XOFF status at byte 86 */
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE | WINKEYER_STATUS_XOFF, port1(&f, 0));
    RX(&f, 'B');
    CHECK_EQ_INT(128, f.wk.ring_count);
    CHECK_EQ_INT(1, port1_len(&f)); /* echo off: dropped silently */
    RX(&f, 0x0E, 0x04);
    RX(&f, 'C');
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT('C', port1(&f, 1));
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

/* The insert as it was first written (copy out with the insertion, copy back), kept as the reference for the
 * in-place shift. */
static void reference_insert(uint8_t ring[WINKEYER_BUFFER_SIZE], uint8_t head, uint8_t count, uint8_t tail, uint8_t byte)
{
    const uint8_t position = (uint8_t)((tail + 1u) & (WINKEYER_BUFFER_SIZE - 1u));
    uint8_t shifted[WINKEYER_BUFFER_SIZE + 1u];
    size_t shifted_len = 0;
    uint8_t index = head;

    for (uint8_t i = 0; i < count; ++i) {
        if (index == position) {
            shifted[shifted_len++] = ' ';
        }
        shifted[shifted_len++] = ring[index];
        index = (uint8_t)((index + 1u) & (WINKEYER_BUFFER_SIZE - 1u));
    }
    index = head;
    for (size_t i = 0; i < shifted_len; ++i) {
        ring[index] = shifted[i];
        index = (uint8_t)((index + 1u) & (WINKEYER_BUFFER_SIZE - 1u));
    }
    ring[position] = byte;
}

/* Every queue length and insert position, the queue starting at the ring's start, middle and end (wrapping). */
static void insert_matches_the_reference_everywhere(void)
{
    static const uint8_t heads[] = {0, 1, 64, 120, 127};
    unsigned mismatches = 0;

    for (size_t h = 0; h < sizeof heads; ++h) {
        for (unsigned count = 0; count < WINKEYER_BUFFER_SIZE; ++count) {
            for (unsigned tail = 0; tail < WINKEYER_BUFFER_SIZE; ++tail) {
                struct fixture f;
                uint8_t expected[WINKEYER_BUFFER_SIZE];

                setup(&f);
                for (unsigned i = 0; i < WINKEYER_BUFFER_SIZE; ++i) {
                    f.wk.ring[i] = (uint8_t)(0x20u + i % 0x5Fu);
                }
                memcpy(expected, f.wk.ring, sizeof expected);
                f.wk.ring_head = heads[h];
                f.wk.ring_count = (uint8_t)count;
                f.wk.ring_tail = (uint8_t)tail;
                f.wk.insert_mode = true;
                reference_insert(expected, heads[h], (uint8_t)count, (uint8_t)tail, '#');
                RX(&f, '#');
                mismatches += memcmp(expected, f.wk.ring, sizeof expected) != 0;
                mismatches += f.wk.ring_tail != ((tail + 1u) & (WINKEYER_BUFFER_SIZE - 1u));
                mismatches += f.wk.ring_count != count + 1u;
            }
        }
    }
    CHECK_EQ_INT(0, mismatches);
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
    ticks(&f, 1);          /* the speed byte of the first tick */
    clear_serial(&f);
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
    rx_text(&f, "E");      /* text too: v2.95 queued it and keyed it between the paddle's elements */
    CHECK_EQ_INT(0, f.wk.ring_count);
    RX(&f, 0x02, 30);      /* immediate commands still work */
    CHECK_EQ_INT(30, f.wk.host_wpm);
    ticks(&f, 300);
    CHECK_EQ_INT(0, f.mock.event_count);

    winkeyer_paddle(&f.wk, false);
    CHECK(!f.wk.paddle_lock);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 1));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 2));
}

/* The paddle keyer calls the hook on every element: break-in status goes once, and a host command split by an element
 * stays whole (v2.95 reset the parser, so 02h 0Fh became 0Fh load defaults taking the next 15 bytes). */
static void paddle_elements_keep_the_command_framing(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x02);
    winkeyer_paddle(&f.wk, true);
    RX(&f, 0x0F);                                        /* 15 wpm */
    winkeyer_paddle(&f.wk, true);
    winkeyer_paddle(&f.wk, true);
    CHECK_EQ_INT(15, f.wk.host_wpm);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    RX(&f, 0x15);                                        /* status request: answered, not swallowed */
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BREAKIN_BUSY, port1(&f, 0));
    CHECK_EQ_INT(WINKEYER_STATUS_BREAKIN_BUSY, port1(&f, 1));
    winkeyer_paddle(&f.wk, false);
    winkeyer_paddle(&f.wk, false);                       /* a second release sends nothing */
    CHECK_EQ_INT(4, port1_len(&f));
}

/* A contest exchange sent fast with 1Ch and ended by 1Eh: clearing it, or breaking in with the paddle, also ends the
 * buffered speed, whose cancel was cleared with the buffer (v2.95 stayed at the buffered speed). */
static void clear_and_break_in_end_a_buffered_speed(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x1C, 30, '5', 'N', 'N', 0x1E, ' ', 'T', 'U');
    ticks(&f, 2);
    CHECK_EQ_INT(30, f.wk.buffered_wpm);
    RX(&f, 0x0A);
    CHECK_EQ_INT(0, f.wk.buffered_wpm);

    setup(&f);
    RX(&f, 0x1C, 30, '5', 'N', 'N', 0x1E);
    ticks(&f, 2);
    winkeyer_paddle(&f.wk, true);
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
}

/* Characters above 7Fh are keyed but not echoed: a host reads such a byte as status (Ä is C4h, "busy") or speed. */
static void characters_above_7f_are_not_echoed(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    RX(&f, 0x0E, 0x04, 0xC4);                            /* mode: echo; then Ä */
    clear_serial(&f);
    ticks(&f, 1000);
    CHECK_EQ_INT(8, f.mock.event_count);                 /* .-.- keyed */
    CHECK_EQ_INT(2, port1_len(&f));                      /* busy and idle only */
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 1));
}

/* A full buffer takes a buffered command whole or not at all, and the overflow echo is for letters only. */
static void full_buffer_drops_whole_commands(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    ticks(&f, 1);
    RX(&f, 0x0E, 0x04);
    for (unsigned i = 0; i < WINKEYER_BUFFER_SIZE - 1u; ++i) {
        RX(&f, 'E');
    }
    clear_serial(&f);
    RX(&f, 0x1C, 30);                                    /* needs 2 bytes, 1 free: dropped whole */
    CHECK_EQ_INT(WINKEYER_BUFFER_SIZE - 1u, f.wk.ring_count);
    CHECK_EQ_INT(0, port1_len(&f));                      /* command bytes are not echoed */
    RX(&f, 'A', 'B');                                    /* A fits, B is dropped and echoed (v2.95) */
    CHECK_EQ_INT(WINKEYER_BUFFER_SIZE, f.wk.ring_count);
    CHECK_EQ_INT('A', f.wk.ring[WINKEYER_BUFFER_SIZE - 1u]);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT('B', port1(&f, 0));
}

/* A wait stalls the message: the PTT tail runs out during it, and the text after it gets the first extension. */
static void ptt_drops_during_a_wait(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x10, 20);
    rx_text(&f, "E");
    RX(&f, 0x1A, 1);
    rx_text(&f, "E");
    ticks(&f, 1 + 260 + 181);                            /* E (80 + 180), the wait starts, 3 dits of tail pass */
    CHECK(!f.wk.ptt_on);
    winkeyer_tick_second(&f.wk);
    ticks(&f, 1);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(80, second_element_ms(&f));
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

/* ---- WinKeyer spacing and host keying parameters ---- */

static void pad_adds_half_a_dit(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "E|E");
    ticks(&f, 271);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1 + 240 + 30, f.mock.events[2].timestamp_ms); /* E + letter gap, then half a dit */

    setup(&f);
    RX(&f, 0x02, 21);                                           /* dit 57: the half rounds up */
    rx_text(&f, "E|E");
    ticks(&f, 1 + 228 + 29);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1 + 228 + 29, f.mock.events[2].timestamp_ms);
}

static void pad_is_echoed(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    RX(&f, 0x0E, 0x04);
    rx_text(&f, "|");
    clear_serial(&f);
    ticks(&f, 1);
    CHECK_EQ_INT(30, f.wk.countdown_ms);
    ticks(&f, 29);
    CHECK_EQ_INT(0, port1_len(&f));
    ticks(&f, 1);                                        /* once its half dit is over */
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT('|', port1(&f, 0));
}

static void word_space_is_seven_dits_or_six_with_contest_spacing(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "E E");
    ticks(&f, 481);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1 + 60 + 180 + 240, f.mock.events[2].timestamp_ms);

    setup(&f);
    RX(&f, 0x0E, 0x01);
    CHECK(f.wk.keying.contest_spacing);
    rx_text(&f, "E E");
    ticks(&f, 421);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1 + 60 + 180 + 180, f.mock.events[2].timestamp_ms);
}

static void unknown_last_character_still_reports_idle(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    rx_text(&f, "E#");
    ticks(&f, 1);
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 0));
    ticks(&f, 240);
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 1));
    CHECK_EQ_INT(0, f.wk.ring_count);
}

static void weighting_moves_time_from_the_space_into_the_element(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x03, 75);                                  /* +30 ms at a 60 ms dit */
    rx_text(&f, "A");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 90, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(120, f.wk.countdown_ms);              /* element period unchanged */
    ticks(&f, 120);
    CHECK_EQ_INT(121, f.mock.events[2].timestamp_ms);
    CHECK_EQ_INT(121 + 210, f.mock.events[3].timestamp_ms);
    CHECK_EQ_INT(210 + 150, f.wk.countdown_ms);
    CHECK_EQ_INT(90, f.mock.tones[0].ms);

    setup(&f);
    RX(&f, 0x03, 25);                                  /* lighter: -30 ms */
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 30, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(240, f.wk.countdown_ms);
}

static void weight_and_ratio_are_kept_in_range(void)
{
    struct fixture f;
    setup(&f);
    CHECK_EQ_INT(50, f.wk.keying.weight);
    RX(&f, 0x03, 95);
    CHECK_EQ_INT(90, f.wk.keying.weight);
    RX(&f, 0x03, 0);
    CHECK_EQ_INT(50, f.wk.keying.weight);              /* 0 = not set */
    RX(&f, 0x17, 99);
    CHECK_EQ_INT(66, f.wk.keying.ratio);
    RX(&f, 0x17, 20);
    CHECK_EQ_INT(33, f.wk.keying.ratio);
    RX(&f, 0x17, 0);
    CHECK_EQ_INT(0, f.wk.keying.ratio);                /* back to the unit's setting */
    RX(&f, 0x0D, 5);
    CHECK_EQ_INT(0, f.wk.keying.farnsworth_wpm);       /* below 10 wpm: off */
}

static void key_compensation_adds_fixed_time(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x11, 10);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 70, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(70 + 170, f.wk.countdown_ms);
}

static void host_ratio_sets_the_dah_and_a_three_dit_letter_gap(void)
{
    struct fixture f;
    setup(&f);
    f.wk.config.dah_ratio_x10 = 35;                    /* the unit's own setting is overridden */
    RX(&f, 0x17, 66);
    rx_text(&f, "T");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 237, f.mock.events[1].timestamp_ms); /* 3 * 60 * 66 / 50 */
    CHECK_EQ_INT(237 + 180, f.wk.countdown_ms);
}

static void farnsworth_stretches_the_spaces(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x02, 10, 0x0D, 20);                        /* 10 wpm overall, characters at 20 */
    rx_text(&f, "E E");
    ticks(&f, 1);
    CHECK_EQ_INT(60, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(1 + 60, f.mock.events[1].timestamp_ms);
    CHECK_EQ_INT(60 + 653, f.wk.countdown_ms);         /* 3/19 of (6000 - 1860) ms */
    ticks(&f, 713 + 871);                              /* 4/19 of it for the space */
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1 + 713 + 871, f.mock.events[2].timestamp_ms);

    setup(&f);
    RX(&f, 0x02, 30, 0x0D, 20);                        /* already faster: no effect */
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(40, f.mock.events[0].dit_ms);
    CHECK_EQ_INT(40 + 120, f.wk.countdown_ms);
}

/* 20 wpm, 20 ms first extension. The first E goes on the first tick: key-up at 1 + 80 = 81; with nothing queued the PTT
 * falls once the tail delay 3 * 60 = 180 ms has passed, after 81 + 180 = 261. */
static void first_extension_after_ptt_drop(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x10, 20);
    rx_text(&f, "EE");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 80, f.mock.events[1].timestamp_ms); /* first element after power-up */
    CHECK_EQ_INT(80 + 180, f.wk.countdown_ms);           /* space not shortened */
    ticks(&f, 260);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(60, second_element_ms(&f));             /* same message */

    setup(&f);                                           /* next message after the PTT fell: extended again */
    RX(&f, 0x10, 20);
    rx_text(&f, "E");
    ticks(&f, 262);                                      /* now 262: past 261 with nothing queued */
    CHECK(!f.wk.ptt_on);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(80, second_element_ms(&f));

    setup(&f);                                           /* typed one ms sooner: still held */
    RX(&f, 0x10, 20);
    rx_text(&f, "E");
    ticks(&f, 261);
    CHECK(f.wk.ptt_on);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(60, second_element_ms(&f));

    setup(&f);                                           /* a tail setting lengthens the delay: 180 + 30 * 10 = 480 */
    RX(&f, 0x10, 20, 0x04, 0, 30);
    rx_text(&f, "E");
    ticks(&f, 1 + 80 + 480);
    CHECK(f.wk.ptt_on);
    ticks(&f, 1);
    CHECK(!f.wk.ptt_on);

    setup(&f);                                           /* a trailing space holds the PTT: tail from its end */
    RX(&f, 0x10, 20);
    rx_text(&f, "E ");
    ticks(&f, 681);                                      /* space 261..501, then 180 ms of tail */
    CHECK(f.wk.ptt_on);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(60, second_element_ms(&f));
}

/* After paddle sending the transmitter is on: the tail delay counts from the paddle's release. */
static void paddle_release_holds_the_ptt(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x10, 20);
    winkeyer_paddle(&f.wk, true);
    winkeyer_paddle(&f.wk, false);
    ticks(&f, 180);
    CHECK(f.wk.ptt_on);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 180, f.mock.events[0].timestamp_ms);
    CHECK_EQ_INT(60, f.mock.events[1].timestamp_ms - f.mock.events[0].timestamp_ms);

    setup(&f);
    RX(&f, 0x10, 20);
    winkeyer_paddle(&f.wk, true);
    winkeyer_paddle(&f.wk, false);
    ticks(&f, 181);
    CHECK(!f.wk.ptt_on);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(80, f.mock.events[1].timestamp_ms - f.mock.events[0].timestamp_ms);
}

static void letterspace_adds_percent_steps(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00, 0x0F, 0x50);                          /* X1MODE: letterspace 5, i.e. 10 % */
    CHECK_EQ_INT(5, f.wk.keying.letterspace);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(60 + 198, f.wk.countdown_ms);
}

static void load_defaults_applies_the_keying_values(void)
{
    struct fixture f;
    setup(&f);
    f.wk.buffered_wpm = 25;
    RX(&f, 0x0F, 0x05, 30, 5, 75, 0, 0, 5, 30, 0, 0, 0, 50, 50, 0x06, 0x00);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(30, f.wk.host_wpm);
    CHECK_EQ_INT(0, f.wk.buffered_wpm);
    CHECK(f.wk.echo);
    CHECK(f.wk.keying.contest_spacing);
    CHECK_EQ_INT(75, f.wk.keying.weight);
    CHECK_EQ_INT(50, f.wk.keying.ratio);
    CHECK_EQ_INT(5, f.wk.pot_min_wpm);
    rx_text(&f, "T");
    ticks(&f, 1);
    CHECK_EQ_INT(1 + 140, f.mock.events[1].timestamp_ms); /* dah 120 + 20 weighting at dit 40 */
    CHECK_EQ_INT(140 + 100, f.wk.countdown_ms);
    CHECK_EQ_INT(800, f.mock.tones[0].hz);                /* sidetone stays the unit's */
}

/* A WK2 host may put anything in the last Load Defaults value ("don't care"): a test program sending FFh there spread
 * every letter of a message apart. The letter space stays 3 dits; admin 00h 0Fh still loads a letterspace. */
static void load_defaults_ignores_the_last_value(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x0F, 0x00, 16, 5, 50, 0, 0, 5, 30, 0, 0, 0, 50, 50, 0x06, 0xFF);
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(0, f.wk.keying.letterspace);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(75 + 225, f.wk.countdown_ms);             /* 16 wpm: dit 75, letter space 3 dits */
    RX(&f, 0x00, 0x0F, 0x50);
    CHECK_EQ_INT(5, f.wk.keying.letterspace);
}

static void host_open_and_close_reset_the_keying(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x03, 75, 0x17, 66, 0x0D, 30, 0x0E, 0x05, 0x11, 9);
    RX(&f, 0x00, 0x02);
    CHECK_EQ_INT(50, f.wk.keying.weight);
    CHECK_EQ_INT(0, f.wk.keying.ratio);
    CHECK_EQ_INT(0, f.wk.keying.farnsworth_wpm);
    CHECK_EQ_INT(0, f.wk.keying.key_comp_ms);
    CHECK(!f.wk.keying.contest_spacing);
    CHECK(f.wk.echo);                                     /* echo is not a keying value */
    RX(&f, 0x03, 75);
    RX(&f, 0x00, 0x03);
    CHECK_EQ_INT(50, f.wk.keying.weight);
}

static void pause_finishes_the_character_then_holds(void)
{
    struct fixture f;
    setup(&f);
    rx_text(&f, "AE");
    ticks(&f, 1);
    RX(&f, 0x06, 0x01);
    ticks(&f, 120);
    CHECK_EQ_INT(4, f.mock.event_count);                 /* the dah of A still goes */
    ticks(&f, 500);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK_EQ_INT(1, f.wk.ring_count);
    RX(&f, 0x06, 0x00);
    ticks(&f, 1);
    CHECK_EQ_INT(6, f.mock.event_count);

    RX(&f, 0x06, 0x01, 0x0A);                            /* clear buffer ends a pause */
    CHECK(!f.wk.paused);
}

static void xoff_follows_the_buffer_level(void)
{
    struct fixture f;
    setup(&f);
    f.mock.in_call = false;
    ticks(&f, 1);
    clear_serial(&f);
    for (unsigned i = 0; i < WINKEYER_XOFF_LEVEL; ++i) {
        RX(&f, 'A');
    }
    CHECK_EQ_INT(0, port1_len(&f));
    rx_text(&f, "AAAAA");                                 /* 90 queued */
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE | WINKEYER_STATUS_XOFF, port1(&f, 0));
    ticks(&f, 1);
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY | WINKEYER_STATUS_XOFF, port1(&f, 1));
    ticks(&f, 3);
    CHECK_EQ_INT(2, port1_len(&f));                       /* 86 left */
    ticks(&f, 1);
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 2));
}

static void wait_shows_in_the_status(void)
{
    struct fixture f;
    setup(&f);
    ticks(&f, 1);
    clear_serial(&f);
    RX(&f, 0x1A, 1);
    rx_text(&f, "E");
    ticks(&f, 1);
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE | WINKEYER_STATUS_WAIT, port1(&f, 0));
    winkeyer_tick_second(&f.wk);
    CHECK_EQ_INT(WINKEYER_STATUS_IDLE, port1(&f, 1));
    ticks(&f, 1);
    CHECK_EQ_INT(WINKEYER_STATUS_BUSY, port1(&f, 2));
}

static void admin_parameters_are_read_whole(void)
{
    struct fixture f;
    setup(&f);
    RX(&f, 0x00, 0x13, 0x01, 0x02);                      /* RTTY registers: two bytes */
    RX(&f, 0x00, 0x16, 0x05);                            /* X2MODE */
    RX(&f, 0x00, 0x19, 0x01);                            /* sidetone volume */
    CHECK_EQ_INT(0, f.wk.cmd_len);
    CHECK_EQ_INT(0, f.wk.ring_count);
    RX(&f, 0x00, 0x0D);                                  /* load EEPROM: 256 data bytes */
    for (unsigned i = 0; i < 256; ++i) {
        RX(&f, 'X');
    }
    CHECK_EQ_INT(0, f.wk.ring_count);
    rx_text(&f, "E");
    CHECK_EQ_INT(1, f.wk.ring_count);
    CHECK_EQ_INT('E', f.wk.ring[0]);
    CHECK_EQ_INT(0, port1_len(&f));
}

/* ---- timing tables against K1EL's WinKeyer 2 interface document ----
 *
 * The expected numbers below are worked out by hand from K1EL's published WK2 manual (text and timing figures), not taken
 * from the engine: dit = 1200 / wpm ms; weighting adds (weight - 50) / 50 of a dit to every dit and dah and takes it from
 * the space after it (figure 4 draws the same amount on dits and dahs; the formula printed beside it is garbled);
 * dah = 3 * (ratio / 50) dits with a one-dit element space (figure 9); keying compensation adds fixed ms to every element
 * and takes them from the space after it (figure 8); first extension lengthens the first element sent after the PTT has
 * dropped and does not shorten the space after it (figure 7; PTT is held between the letters and words of a message and
 * falls 3 dits + tail * 10 ms after the last key-up with nothing queued); contest spacing makes the word space 6 dits
 * instead of 7; "|" is half a dit. Where the manual leaves a choice open the comment says which reading is used. Speeds
 * are picked so that the arithmetic comes out in whole ms. */

enum { TIMELINE_MAX = 8 };

struct timeline {
    unsigned on[TIMELINE_MAX];   /* key-down time of each element */
    unsigned off[TIMELINE_MAX];  /* key-up until the next key-down; after the last element, until the idle status */
    unsigned dit[TIMELINE_MAX];  /* dit length the key event carries */
    size_t n;
};

/* Tick one ms at a time until the engine reports idle; the elements and gaps come from the key events and the tick of the
 * idle status byte. */
static void run_timeline(struct fixture *f, unsigned max_ms, struct timeline *t)
{
    uint32_t idle_at = 0;

    memset(t, 0, sizeof *t);
    for (unsigned ms = 0; ms < max_ms && idle_at == 0; ++ms) {
        const size_t before = port1_len(f);

        winkeyer_tick_ms(&f->wk);
        for (size_t i = before; i < port1_len(f); ++i) {
            if (port1(f, i) == WINKEYER_STATUS_IDLE) {
                idle_at = f->wk.now_ms;
            }
        }
    }
    CHECK(idle_at != 0);
    for (size_t i = 0; i + 1 < f->mock.event_count && t->n < TIMELINE_MAX; i += 2) {
        const struct winkeyer_key_event *down = &f->mock.events[i];
        const struct winkeyer_key_event *up = &f->mock.events[i + 1];
        const uint32_t next = i + 2 < f->mock.event_count ? f->mock.events[i + 2].timestamp_ms : idle_at;

        CHECK(down->key_down && !up->key_down);
        t->on[t->n] = up->timestamp_ms - down->timestamp_ms;
        t->off[t->n] = next - up->timestamp_ms;
        t->dit[t->n] = down->dit_ms;
        if (t->n < f->mock.tone_count) {
            CHECK_EQ_INT(t->on[t->n], f->mock.tones[t->n].ms);   /* the local sidetone follows the key */
        }
        ++t->n;
    }
}

struct timing_case {
    uint8_t host[12];            /* host commands before the text */
    size_t host_len;
    const char *text;
    unsigned dit;
    size_t n;
    unsigned on[TIMELINE_MAX];
    unsigned off[TIMELINE_MAX];
};

static void check_timing_cases(const struct timing_case *cases, size_t count)
{
    for (size_t c = 0; c < count; ++c) {
        struct fixture f;
        struct timeline t;

        setup(&f);
        rx(&f, cases[c].host, cases[c].host_len);
        rx_text(&f, cases[c].text);
        run_timeline(&f, 20000, &t);
        if (t.n != cases[c].n) {
            fprintf(stderr, "timing case %zu (\"%s\"):\n", c, cases[c].text);
        }
        CHECK_EQ_INT(cases[c].n, t.n);
        for (size_t i = 0; i < t.n && i < cases[c].n; ++i) {
            if (t.on[i] != cases[c].on[i] || t.off[i] != cases[c].off[i] || t.dit[i] != cases[c].dit) {
                fprintf(stderr, "timing case %zu (\"%s\"), element %zu:\n", c, cases[c].text, i);
            }
            CHECK_EQ_INT(cases[c].on[i], t.on[i]);
            CHECK_EQ_INT(cases[c].off[i], t.off[i]);
            CHECK_EQ_INT(cases[c].dit, t.dit[i]);
        }
    }
}

#define HOST(...) {__VA_ARGS__}, sizeof (uint8_t[]){__VA_ARGS__}

static void timing_table_speeds(void)
{
    static const struct timing_case cases[] = {
        /* 20 wpm: dit 1200 / 20 = 60, dah 180, element space 60, letter space 180, word space 7 * 60 = 420 */
        {HOST(0x02, 20, 0x17, 50), "A ", 60, 2, {60, 180}, {60, 420}},
        /* 5 wpm (lowest host speed): dit 1200 / 5 = 240, dah 720, letter space 720 */
        {HOST(0x02, 5, 0x17, 50), "N", 240, 2, {720, 240}, {240, 720}},
        /* 13 wpm: 1200 / 13 = 92.3, whole ms 92; letter space 3 * 92 = 276 */
        {HOST(0x02, 13, 0x17, 50), "E", 92, 1, {92}, {276}},
        /* 99 wpm (highest): 1200 / 99 = 12.1, whole ms 12; dah 36 */
        {HOST(0x02, 99, 0x17, 50), "U", 12, 3, {12, 12, 36}, {12, 12, 36}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

static void timing_table_weighting(void)
{
    static const struct timing_case cases[] = {
        /* 20 wpm, weight 40: dit 60 * 40 / 50 = 48 on; the 12 ms it lost go to the space: 60 + 12 = 72, 180 + 12 = 192 */
        {HOST(0x02, 20, 0x17, 50, 0x03, 40), "I", 60, 2, {48, 48}, {72, 192}},
        /* 20 wpm, weight 50: no change */
        {HOST(0x02, 20, 0x17, 50, 0x03, 50), "I", 60, 2, {60, 60}, {60, 180}},
        /* 20 wpm, weight 60: dit 60 * 60 / 50 = 72 on; spaces 60 - 12 = 48 and 180 - 12 = 168 */
        {HOST(0x02, 20, 0x17, 50, 0x03, 60), "I", 60, 2, {72, 72}, {48, 168}},
        /* 40 wpm, weight 60 (weighting tracks speed): dit 30 * 60 / 50 = 36; spaces 30 - 6 = 24, 90 - 6 = 84 */
        {HOST(0x02, 40, 0x17, 50, 0x03, 60), "S", 30, 3, {36, 36, 36}, {24, 24, 84}},
        /* 20 wpm, weight 60 and 5 ms compensation: 72 + 5 = 77 on; spaces 120 - 77 = 43 and 180 - 12 - 5 = 163 */
        {HOST(0x02, 20, 0x17, 50, 0x03, 60, 0x11, 5), "I", 60, 2, {77, 77}, {43, 163}},
        /* dahs get the same 12 ms as dits (figure 4): T at 20 wpm, weight 60: 180 + 12 = 192 on, 180 - 12 = 168 */
        {HOST(0x02, 20, 0x17, 50, 0x03, 60), "T", 60, 1, {192}, {168}},
        /* weight 40, A: dit 60 - 12 = 48, space 60 + 12 = 72; dah 180 - 12 = 168, letter space 180 + 12 = 192 */
        {HOST(0x02, 20, 0x17, 50, 0x03, 40), "A", 60, 2, {48, 168}, {72, 192}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

static void timing_table_ratio_and_compensation(void)
{
    static const struct timing_case cases[] = {
        /* 24 wpm: dit 1200 / 24 = 50. Ratio 33: dah 3 * (33 / 50) * 50 = 99; letter space stays 3 dits = 150 */
        {HOST(0x02, 24, 0x17, 33), "A", 50, 2, {50, 99}, {50, 150}},
        /* ratio 50: dah 3 * 50 = 150 */
        {HOST(0x02, 24, 0x17, 50), "A", 50, 2, {50, 150}, {50, 150}},
        /* ratio 66: dah 3 * (66 / 50) * 50 = 198 */
        {HOST(0x02, 24, 0x17, 66), "A", 50, 2, {50, 198}, {50, 150}},
        /* 20 wpm, 10 ms compensation: 60 + 10 = 70 and 180 + 10 = 190 on; spaces 60 - 10 = 50 and 180 - 10 = 170 */
        {HOST(0x02, 20, 0x17, 50, 0x11, 10), "A", 60, 2, {70, 190}, {50, 170}},
        /* 40 wpm, 10 ms compensation (independent of speed): 30 + 10 = 40, 90 + 10 = 100; spaces 20 and 80 */
        {HOST(0x02, 40, 0x17, 50, 0x11, 10), "A", 30, 2, {40, 100}, {20, 80}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

/* Figure 7 of the manual: the first element is lengthened and the elements after it move back; the space after it is not
 * shortened. Inside a message the PTT is held, so only its first element is extended (first_extension_after_ptt_drop
 * covers a new message after the tail delay). */
static void timing_table_first_extension(void)
{
    static const struct timing_case cases[] = {
        /* 20 wpm, 20 ms: the first dit is 60 + 20 = 80, its space stays 60; the second A is in the same message */
        {HOST(0x02, 20, 0x17, 50, 0x10, 20), "AA", 60, 4, {80, 180, 60, 180}, {60, 180, 60, 180}},
        /* "E E": the key is up 180 + 240 = 420 ms, longer than the tail delay 3 * 60 = 180, but the word space is part of
         * the message: PTT held, the second E is not extended */
        {HOST(0x02, 20, 0x17, 50, 0x10, 20), "E E", 60, 2, {80, 60}, {420, 180}},
        /* Farnsworth 12/50 wpm: the 672 ms letter space is far longer than the tail delay 3 * 24 = 72, but the E is
         * queued: T is 72 + 20 = 92, E 24 */
        {HOST(0x02, 12, 0x17, 50, 0x0D, 50, 0x10, 20), "TE", 24, 2, {92, 24}, {672, 672}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

/* K1EL's manual gives no spacing formula for Farnsworth ("spacing between characters is determined by the sending rate"),
 * so the expected spaces follow the ARRL Farnsworth formula: the delay per word is
 * ta = 60000 / s - 37200 / c ms (s = overall wpm, c = character wpm), the letter space is 3 * ta / 19 and the word space
 * 7 * ta / 19. The speed pairs make these whole ms. */
static void timing_table_farnsworth(void)
{
    static const struct timing_case cases[] = {
        /* s 5, c 24: dit 50; ta = 12000 - 1550 = 10450; letter 3 * 550 = 1650, word 7 * 550 = 3850 */
        {HOST(0x02, 5, 0x17, 50, 0x0D, 24), "E E", 50, 2, {50, 50}, {3850, 1650}},
        /* s 12, c 50: dit 24, dah 72; ta = 5000 - 744 = 4256; letter 3 * 224 = 672 */
        {HOST(0x02, 12, 0x17, 50, 0x0D, 50), "TE", 24, 2, {72, 24}, {672, 672}},
        /* 30 wpm is above the Farnsworth speed 20: Farnsworth is off, dit 40, letter space 120 */
        {HOST(0x02, 30, 0x17, 50, 0x0D, 20), "E", 40, 1, {40}, {120}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

/* Letterspace: the manual gives "0 to 15 in 2 % increments" but not what the percentage is of; read here as a percentage
 * of the 3-dit letter space. It is loaded with admin 15 (00h 0Fh) in the upper nibble, the WK2 X1MODE layout in K1EL's
 * WK3 manual (the WK2 v23 manual's own table shows the lower nibble). */
static void timing_table_spacing(void)
{
    static const struct timing_case cases[] = {
        /* contest spacing (mode bit 0), 20 wpm: word space 6 * 60 = 360 */
        {HOST(0x02, 20, 0x17, 50, 0x0E, 0x01), "E E", 60, 2, {60, 60}, {360, 180}},
        /* "|" at 20 wpm: letter space 180 + half a dit 30 = 210 */
        {HOST(0x02, 20, 0x17, 50), "E|E", 60, 2, {60, 60}, {210, 180}},
        /* letterspace 15 (30 %), 20 wpm: 180 * 1.30 = 234 */
        {HOST(0x02, 20, 0x17, 50, 0x00, 0x0F, 0xF0), "EE", 60, 2, {60, 60}, {234, 234}},
        /* letterspace 5 (10 %), 24 wpm: 150 * 1.10 = 165 */
        {HOST(0x02, 24, 0x17, 50, 0x00, 0x0F, 0x50), "EE", 50, 2, {50, 50}, {165, 165}},
    };

    check_timing_cases(cases, sizeof cases / sizeof cases[0]);
}

/* ---- host session replay ---- */

/* A logging program's start-up and a short over, as the K1EL manual describes the host side: three NOPs to resync,
 * echo test, open (reply: revision 23), WK2 mode, the 15 load defaults values, status and speed pot requests, then text
 * with serial echo and status polling while it is sent, get values and close. Every reply byte is checked in order. */
static void host_session_replay(void)
{
    struct fixture f;
    size_t at = 0;

    setup(&f);
    ticks(&f, 1);                                          /* the unit was already running */
    clear_serial(&f);
    f.mock.event_count = 0;

    RX(&f, 0x13, 0x13, 0x13);                              /* NOPs: no reply */
    CHECK_EQ_INT(0, port1_len(&f));
    RX(&f, 0x00, 0x04, 0x55);                              /* echo test */
    CHECK_EQ_INT(1, port1_len(&f));
    CHECK_EQ_INT(0x55, port1(&f, at++));
    RX(&f, 0x00, 0x02);                                    /* open */
    CHECK_EQ_INT(2, port1_len(&f));
    CHECK_EQ_INT(23, port1(&f, at++));
    RX(&f, 0x00, 0x0B);                                    /* WK2 mode: no reply */
    /* load defaults: mode (serial echo), 25 wpm, sidetone, weight 50, lead-in, tail, pot min 10, pot range 25,
     * first extension, compensation, Farnsworth, paddle switchpoint, ratio 50, pin configuration, X1MODE */
    RX(&f, 0x0F, 0x04, 25, 5, 50, 0, 0, 10, 25, 0, 0, 0, 50, 50, 0x05, 0x00);
    CHECK_EQ_INT(2, port1_len(&f));
    RX(&f, 0x15);                                          /* status: idle */
    CHECK_EQ_INT(3, port1_len(&f));
    CHECK_EQ_INT(0xC0, port1(&f, at++));
    RX(&f, 0x07);                                          /* speed pot: 10xxxxxx, 20 wpm - minimum 10 = 10 */
    CHECK_EQ_INT(4, port1_len(&f));
    CHECK_EQ_INT(0x80 | 10, port1(&f, at++));
    RX(&f, 0x02, 30, 0x0E, 0x04);                          /* 30 wpm, mode: serial echo; no replies */
    CHECK_EQ_INT(4, port1_len(&f));

    rx_text(&f, "TU");
    ticks(&f, 1);                                          /* T starts: busy */
    CHECK_EQ_INT(0xC4, port1(&f, at++));
    CHECK_EQ_INT(2, f.mock.event_count);
    CHECK_EQ_INT(40, f.mock.events[0].dit_ms);             /* 1200 / 30 */
    ticks(&f, 299);                                        /* T is done (120 on + 120 space), U is being sent */
    RX(&f, 0x15);                                          /* status poll while sending: busy */
    CHECK_EQ_INT(0xC4, port1(&f, port1_len(&f) - 1));
    ticks(&f, 1000);
    CHECK_EQ_INT(8, f.mock.event_count);                   /* T: 2 key edges, U: 6 */
    /* after the busy byte: T echoed once it was sent, the status reply, U echoed, then idle */
    CHECK_EQ_INT('T', port1(&f, at++));
    CHECK_EQ_INT(0xC4, port1(&f, at++));
    CHECK_EQ_INT('U', port1(&f, at++));
    CHECK_EQ_INT(0xC0, port1(&f, at++));
    CHECK_EQ_INT(at, port1_len(&f));
    /* dit 40: T is 120 on and 120 letter space, so U starts 240 ms after T */
    CHECK_EQ_INT(240, f.mock.events[2].timestamp_ms - f.mock.events[0].timestamp_ms);

    RX(&f, 0x00, 0x07);                                    /* get values: 15 bytes */
    CHECK_EQ_INT(at + 15, port1_len(&f));
    at += 15;
    RX(&f, 0x00, 0x03);                                    /* close: no reply */
    RX(&f, 0x15);
    CHECK_EQ_INT(at + 1, port1_len(&f));
    CHECK_EQ_INT(0xC0, port1(&f, at));
}

/* 0Bh 01h keys down at once and repeats the key-down every 250 ms (the radio site lets go of a key held 1 s without an
 * event); 0Bh 00h lets go. Text waits while the key is held. */
static void key_immediate_tunes(void)
{
    struct fixture f;

    setup(&f);
    RX(&f, 0x0B, 0x01);
    CHECK_EQ_INT(1, f.mock.event_count);
    CHECK(f.mock.events[0].key_down);
    CHECK(f.wk.tune);
    rx_text(&f, "E");
    ticks(&f, 1000);
    CHECK_EQ_INT(5, f.mock.event_count);              /* 250, 500, 750, 1000 */
    for (size_t i = 0; i < f.mock.event_count; ++i) {
        CHECK(f.mock.events[i].key_down);
    }
    CHECK_EQ_INT(f.mock.events[0].timestamp_ms + 1000, f.mock.events[4].timestamp_ms);
    CHECK_EQ_INT(1, f.mock.tone_count);               /* one local sidetone for the whole tune */
    CHECK_EQ_INT(WINKEYER_DEFAULT_SIDETONE_HZ, f.mock.tones[0].hz);
    CHECK_EQ_INT(60000, f.mock.tones[0].ms);
    CHECK_EQ_INT(0, f.mock.tone_stops);
    RX(&f, 0x0B, 0x00);
    CHECK(!f.wk.tune);
    CHECK_EQ_INT(1, f.mock.tone_stops);              /* it ends with the key */
    CHECK_EQ_INT(6, f.mock.event_count);
    CHECK(!f.mock.events[5].key_down);
    ticks(&f, 2);
    CHECK_EQ_INT(8, f.mock.event_count);              /* the E follows */
    CHECK(f.mock.events[6].key_down);
    CHECK(f.mock.events[6].timestamp_ms >= f.mock.events[5].timestamp_ms);
    RX(&f, 0x0B, 0x00);                               /* key up again: nothing */
    CHECK_EQ_INT(8, f.mock.event_count);
}

/* With the sidetone pitch at 0 a tune plays no local tone. */
static void key_immediate_without_sidetone(void)
{
    struct fixture f;

    setup(&f);
    f.wk.config.sidetone_hz = 0;
    RX(&f, 0x0B, 0x01);
    CHECK(f.wk.tune);
    CHECK_EQ_INT(0, f.mock.tone_count);
}

/* With the sidetone switch off (pitch still non-zero), text and tune key normally without local sidetone. */
static void sidetone_source_gate(void)
{
    struct fixture f;

    setup(&f);
    f.wk.config.sidetone_on = false;
    rx_text(&f, "E");
    ticks(&f, 300);
    CHECK_EQ_INT(2, f.mock.event_count);
    CHECK(f.mock.events[0].key_down && !f.mock.events[1].key_down);
    CHECK_EQ_INT(0, f.mock.tone_count);

    RX(&f, 0x0B, 0x01);
    CHECK(f.wk.tune);
    CHECK_EQ_INT(3, f.mock.event_count);
    CHECK(f.mock.events[2].key_down);
    CHECK_EQ_INT(0, f.mock.tone_count);
    RX(&f, 0x0B, 0x00);
    CHECK(!f.wk.tune);
    CHECK_EQ_INT(4, f.mock.event_count);
    CHECK(!f.mock.events[3].key_down);
    CHECK_EQ_INT(0, f.mock.tone_stops);

    /* With the switch back on, both text and tune play local sidetone again. */
    f.wk.config.sidetone_on = true;
    rx_text(&f, "E");
    ticks(&f, 300);
    CHECK_EQ_INT(1, f.mock.tone_count);
    RX(&f, 0x0B, 0x01);
    CHECK_EQ_INT(2, f.mock.tone_count);
    RX(&f, 0x0B, 0x00);
    CHECK_EQ_INT(1, f.mock.tone_stops);
}

/* A tune started during an element is stamped after that element's key-up, which went out ahead. */
static void key_immediate_waits_for_the_element_in_progress(void)
{
    struct fixture f;

    setup(&f);
    rx_text(&f, "T");
    ticks(&f, 2);
    CHECK_EQ_INT(2, f.mock.event_count);
    const uint32_t key_up = f.mock.events[1].timestamp_ms;
    RX(&f, 0x0B, 0x01);
    CHECK_EQ_INT(3, f.mock.event_count);
    CHECK(f.mock.events[2].key_down);
    CHECK_EQ_INT(key_up, f.mock.events[2].timestamp_ms);
    RX(&f, 0x0B, 0x00);
    CHECK(!f.mock.events[3].key_down);
    CHECK(f.mock.events[3].timestamp_ms >= key_up);
}

/* Every way out lets go of the key: buffer clear, paddle, host close, the call or the keyer ending, and the limit. */
static void key_immediate_ends_on_every_exit(void)
{
    struct fixture f;
    static const uint8_t exits[][2] = {{0x0A, 0}, {0x00, 0x03}, {0x00, 0x02}, {0x00, 0x01}};

    for (size_t i = 0; i < sizeof exits / sizeof exits[0]; ++i) {
        setup(&f);
        RX(&f, 0x0B, 0x01);
        rx(&f, exits[i], exits[i][0] == 0x0A ? 1u : 2u);
        CHECK(!f.wk.tune);
        CHECK(!f.mock.events[f.mock.event_count - 1].key_down);
    }

    setup(&f);
    RX(&f, 0x0B, 0x01);
    winkeyer_paddle(&f.wk, true);
    CHECK(!f.wk.tune);
    CHECK(!f.mock.events[f.mock.event_count - 1].key_down);
    RX(&f, 0x0B, 0x01);                               /* refused during break-in */
    CHECK(!f.wk.tune);

    setup(&f);
    RX(&f, 0x0B, 0x01);
    f.mock.in_call = false;
    ticks(&f, 1);
    CHECK(!f.wk.tune);
    CHECK(!f.mock.events[f.mock.event_count - 1].key_down);
    f.mock.console[0] = '\0';
    RX(&f, 0x0B, 0x01);                               /* no call: no tune, and the log says why */
    CHECK(!f.wk.tune);
    CHECK(strstr(f.mock.console, "winkeyer: tune refused, no call to the radio\n") != NULL);

    setup(&f);
    RX(&f, 0x0B, 0x01);
    f.wk.config.keyer_enabled = false;
    ticks(&f, 1);
    CHECK(!f.wk.tune);

    setup(&f);
    RX(&f, 0x0B, 0x01);
    ticks(&f, 59999);
    CHECK(f.wk.tune);
    f.mock.event_count = 0;                           /* the repeats filled the log */
    ticks(&f, 1);
    CHECK(!f.wk.tune);
    CHECK(!f.mock.events[f.mock.event_count - 1].key_down);
}

int main(void)
{
    RUN(dit_length_follows_paris_timing);
    RUN(pattern_table);
    RUN(winkeyer_prosign_characters);
    RUN(v295_characters_are_unchanged);
    RUN(host_open_replies_on_winkeyer_ports_only);
    RUN(admin_waits_for_sub_command);
    RUN(echo_test_returns_third_byte);
    RUN(admin_value_replies);
    RUN(admin_without_reply_is_silent);
    RUN(host_close_ends_the_session);
    RUN(admin_reset_clears_the_buffer);
    RUN(calibrate_swallows_one_extra_byte);
    RUN(speed_pot_byte);
    RUN(setup_pot_waits_for_all_parameters);
    RUN(tick_reports_speed_changes);
    RUN(status_request_reports_the_current_state);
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
    RUN(space_adds_four_dits_and_unknown_characters_nothing);
    RUN(ring_resets_when_it_runs_empty);
    RUN(host_set_speed_overrides_the_source);
    RUN(keying_does_nothing_unless_control_panel_and_keyer);
    RUN(echo_follows_each_sent_character);
    RUN(echo_includes_spaces);
    RUN(clear_buffer_cancels_a_pending_echo);
    RUN(without_a_call_text_is_discarded);
    RUN(a_character_cut_by_the_end_of_a_call_is_abandoned);
    RUN(without_a_call_buffered_commands_use_their_length);
    RUN(buffered_speed_change_applies_to_following_text);
    RUN(buffered_speed_takes_priority_and_can_be_cancelled);
    RUN(buffered_wait_holds_until_seconds_elapse);
    RUN(merge_shortens_the_gap_after_one_character);
    RUN(merge_needs_both_characters);
    RUN(buffered_ptt_and_key_commands_skip_their_parameter);
    RUN(idle_follows_a_trailing_buffered_command);
    RUN(idle_follows_a_trailing_wait);
    RUN(speeds_below_five_wpm_key_at_five);
    RUN(unknown_buffered_bytes_are_dropped);
    RUN(backspace_keeps_the_last_character);
    RUN(backspace_wraps_the_tail);
    RUN(clear_buffer_reports_idle_when_busy);
    RUN(clear_buffer_mid_character_drops_the_remaining_elements);
    RUN(text_after_clear_starts_a_new_character);
    RUN(clear_buffer_ends_a_wait);
    RUN(overflow_drops_bytes_and_echoes_them);
    RUN(ring_wraps_around);
    RUN(pointer_commands_move_the_append_position);
    RUN(pointer_command_waits_for_its_parameter);
    RUN(insert_mode_shifts_the_queue);
    RUN(insert_at_the_end_just_appends);
    RUN(insert_matches_the_reference_everywhere);
    RUN(fill_with_nulls_stops_at_the_buffer_end);
    RUN(pointer_positions_outside_the_buffer_are_ignored);
    RUN(paddle_flushes_and_locks_buffered_commands);
    RUN(paddle_elements_keep_the_command_framing);
    RUN(clear_and_break_in_end_a_buffered_speed);
    RUN(characters_above_7f_are_not_echoed);
    RUN(full_buffer_drops_whole_commands);
    RUN(ptt_drops_during_a_wait);
    RUN(paddle_is_ignored_when_keyer_disabled);
    RUN(all_winkeyer_ports_receive_output);
    RUN(pad_adds_half_a_dit);
    RUN(pad_is_echoed);
    RUN(word_space_is_seven_dits_or_six_with_contest_spacing);
    RUN(unknown_last_character_still_reports_idle);
    RUN(weighting_moves_time_from_the_space_into_the_element);
    RUN(weight_and_ratio_are_kept_in_range);
    RUN(key_compensation_adds_fixed_time);
    RUN(host_ratio_sets_the_dah_and_a_three_dit_letter_gap);
    RUN(farnsworth_stretches_the_spaces);
    RUN(first_extension_after_ptt_drop);
    RUN(paddle_release_holds_the_ptt);
    RUN(letterspace_adds_percent_steps);
    RUN(load_defaults_applies_the_keying_values);
    RUN(load_defaults_ignores_the_last_value);
    RUN(key_immediate_tunes);
    RUN(key_immediate_without_sidetone);
    RUN(sidetone_source_gate);
    RUN(key_immediate_waits_for_the_element_in_progress);
    RUN(key_immediate_ends_on_every_exit);
    RUN(host_open_and_close_reset_the_keying);
    RUN(pause_finishes_the_character_then_holds);
    RUN(xoff_follows_the_buffer_level);
    RUN(wait_shows_in_the_status);
    RUN(admin_parameters_are_read_whole);
    RUN(timing_table_speeds);
    RUN(timing_table_weighting);
    RUN(timing_table_ratio_and_compensation);
    RUN(timing_table_first_extension);
    RUN(timing_table_farnsworth);
    RUN(timing_table_spacing);
    RUN(host_session_replay);
    return test_report("winkeyer");
}
