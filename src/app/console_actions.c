/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/console_actions.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app/app_main.h"
#include "app/console_fmt.h"
#include "settings/settings.h"
#include "app/network_report.h"
#include "app/setup_editor.h"
#include "keyer/cw_keyer.h"
#include "net/dns_client.h"
#include "radio/modes_d.h"
#include "radio/program_modes.h"
#include "system/firmware_image.h"
#include "system/firmware_update.h"
#include "util/fmt.h"
#include "util/ipv4.h"

enum {
    TEXT_MAX = 160,
    TONE_1000_HZ = 1000,
    TONE_1000_LEVEL_DB = 10,
    TONE_1000_TIME_MS = 30000,
    CODEC_REG_LAST = 0x3d,
    FLASH_DUMP_HEAD_BYTES = 8,          /* flash `0`: 8 bytes at 0x000000 and at FLASH_DUMP_SECOND */
    FLASH_DUMP_SECOND = 0x1000,
    FLASH_DUMP_STAGING_BYTES = 100,     /* then 100 bytes at the staging base and 10000 (decimal) bytes further */
    FLASH_DUMP_STAGING_STEP = 10000,
    BAUDOT_CODES = 0x20,
    RTP_LOOPBACK_PORT = 10000,
    FLASH_ID_OK = 0xbf41,
    AUDIO_PATH_SOURCE = 1,
    CHARS_PER_WRITE = 48,
    PROFILE_EXTENSIONS = 5,
    RG_MESSAGE_LEN = 7,             /* "RG0nnn;" */
    YES_KEY = 'Y'
};

enum {
    TEST_PROGRAM_MODE = 3,          /* program mode of the 't' preset */
    TEST_COM2_MODE = 9,
    TEST_ETH_T = 4,
    PRODUCT_ID_STEREO_BIT = 4,
    UNIT_CONTROL = 1,
    UNIT_RADIO = 2
};

/* Typed server left empty. The NAT test needs a server that answers requests without the RFC 5389 magic cookie and names a
 * second address (CHANGED-ADDRESS). Deviation from v2.95, whose default server no longer answers. */
#define STUN_DEFAULT_SERVER "stun.sipgate.net"
static const char NOT_AVAILABLE[] = "not available in this build\n";
static const char SETUP_SAVE_FAILED[] = "\nsettings not saved\n";
/* Body of the console's SIP INFO test (sip menu key 5). The peer acts only on the radio bodies it knows ("8VOn",
 * "EOM1", ...) and ignores this one; it only shows that an INFO goes through. */
static const char SIP_INFO_TEXT[] = "OpenRRC INFO test";

/* ---- output ---- */

static void write_raw(struct console_actions *c, const char *text, size_t len)
{
    if (c->attached && len != 0) {
        ++c->writing;   /* a writer that polls the network (Telnet) can reach console_actions_trace again */
        c->io.write(c->io.ctx, (const uint8_t *)text, len);
        --c->writing;
    }
}

/* Text with every LF written as CR LF. */
static uint8_t num8_setting(const struct app *a, enum settings_id id)
{
    return (uint8_t)settings_get_number(&a->settings, id);
}

static void emit(struct console_actions *c, const char *text)
{
    char chunk[CHARS_PER_WRITE * 2];
    size_t n = 0;

    for (; *text != '\0'; ++text) {
        if (*text == '\n')
            chunk[n++] = '\r';
        chunk[n++] = *text;
        if (n >= CHARS_PER_WRITE) {
            write_raw(c, chunk, n);
            n = 0;
        }
    }
    write_raw(c, chunk, n);
}

/* The console printf already expands LF, as in v2.95. */
static void emitf(struct console_actions *c, const char *fmt, ...)
{
    char text[TEXT_MAX];
    va_list ap;
    size_t n;

    va_start(ap, fmt);
    n = console_vformat(text, sizeof text, fmt, ap);
    va_end(ap);
    write_raw(c, text, n < sizeof text ? n : sizeof text - 1);
}

static void emit_put(void *ctx, uint8_t byte)
{
    const char ch = (char)byte;

    write_raw(ctx, &ch, 1);
}

/* ---- input ---- */

/* The key waits of v2.95 (console prompts) run the main-loop body while the key reader returns no key:
 * Ethernet and the USB HID feed a console on Telnet or the HID terminal, and the scheduler flushes its output and feeds the
 * watchdog. Deviation: the nested console slot does not read keys meanwhile (console_actions_poll), where the nested
 * console dispatcher of v2.95 could take the key the prompt is waiting for. */
static int wait_key(struct console_actions *c)
{
    const struct platform_system_hal *sys = &c->app->hw->system;
    const bool outer = c->waiting;
    int key;

    c->waiting = true;
    while ((key = c->io.read_key(c->io.ctx)) < 0) {
        if (c->io.main_poll != NULL) {
            c->io.main_poll(c->io.ctx);
        } else {
            sys->idle(sys->ctx);
            sys->watchdog_feed(sys->ctx);
        }
    }
    c->waiting = outer;
    return key;
}

static int editor_get(void *ctx) { return wait_key(ctx); }

static unsigned parse_hex(const char *s)
{
    unsigned v = 0;

    for (;; ++s) {
        const char ch = *s;

        if (ch >= '0' && ch <= '9')
            v = v * 16u + (unsigned)(ch - '0');
        else if (ch >= 'a' && ch <= 'f')
            v = v * 16u + (unsigned)(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F')
            v = v * 16u + (unsigned)(ch - 'A' + 10);
        else
            return v;
    }
}

static bool is_digit_char(char ch)
{
    return ch >= '0' && ch <= '9';
}

static unsigned parse_dec(const char *s)
{
    unsigned v = 0;

    while (*s >= '0' && *s <= '9')
        v = v * 10u + (unsigned)(*s++ - '0');
    return v;
}

/* ---- helpers on the application ---- */

static enum audio_codec_type codec_type(const struct console_actions *c)
{
    return c->app->audio.codec_type == AUDIO_CODEC_WM8985 ? AUDIO_CODEC_WM8985 : AUDIO_CODEC_WM8510;
}

static void tone_note(struct console_actions *c, unsigned voice, uint16_t hz, uint8_t level_db, uint16_t ms)
{
    const struct audio_control_hal *h = &c->app->hw->audio.control;
    const struct audio_tone_note note = { hz, level_db, ms };

    h->tone_start(h->ctx, voice, &note, 1);
}

static void audio_idle(struct console_actions *c)
{
    struct app *a = c->app;

    audio_control_tone_stop(&a->audio, false);
    (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_IDLE, AUDIO_PATH_SOURCE);
    audio_control_set_bypass(&a->audio, false);
    rtp_disable(&a->rtp);
}

static bool audio_rtp_loopback(struct console_actions *c)
{
    struct app *a = c->app;
    uint8_t ip[4];

    if (!ipv4_parse(settings_get_string(&a->settings, SETTING_SIP_CONTACT), ip)) {
        emit(c, "host is not an IP address\n");
        return false;
    }
    if (!rtp_enable(&a->rtp, ip, RTP_LOOPBACK_PORT, ip, (uint16_t)settings_get_number(&a->settings, SETTING_AUDIO_PORT))) {
        emit(c, "rtp open failed\n");
        return false;
    }
    return true;
}

static const char *const AUDIO_PATHS[] = {"idle", "open", "bypass", "rtp"};
static const char *const QUALITY_RATES[] = {"8k", "12k", "16k", "24k"};
static const char *const QUALITY_CODINGS[] = {"g711", "lin12", "lin16"};
static const char *const LED_NAMES[] = {"off", "on", "slow", "normal", "fast", "superfast", "flash"};

static void codec_register(struct console_actions *c, uint8_t key, const char args[][CONSOLE_LINE_BUFFER])
{
    struct codec_adjust *codec = &c->audio->codec;
    const unsigned reg = parse_hex(args[0]);
    const uint16_t data = (uint16_t)parse_hex(args[1]);
    const enum audio_codec_type type = codec_type(c);

    switch (key) {
    case '1': codec_adjust_write(codec, type, reg, data); break;
    case '2': codec_adjust_set_bits(codec, type, reg, data); break;
    case '3': codec_adjust_clear_bits(codec, type, reg, data); break;
    default: emitf(c, "\nReg[%02x]=%03x", reg, codec_adjust_read(codec, type, reg)); break;
    }
}

/* Codec `9`: four registers per line, `R<dec>[<hex>]=<hex>` each followed by two spaces (as stock v2.95 prints it). */
static void codec_dump(struct console_actions *c)
{
    emit(c, "\n");
    for (unsigned reg = 0; reg <= CODEC_REG_LAST; ++reg) {
        emitf(c, "R%02u[%02x]=%03x  ", reg, reg, codec_adjust_read(&c->audio->codec, codec_type(c), reg));
        if (reg % 4u == 3u || reg == CODEC_REG_LAST)
            emit(c, "\n");
    }
}

static void codec_dialog(struct console_actions *c, enum codec_adjust_dialog_kind kind)
{
    const struct platform_system_hal *sys = &c->app->hw->system;
    struct codec_adjust_init_params params;
    struct codec_adjust_dialog d;
    char text[CODEC_ADJUST_TEXT_MAX];

    audio_platform_codec_params(c->audio, &params);
    sys->watchdog_start(sys->ctx, CONSOLE_ACTIONS_WDT_DIALOG_MS);
    codec_adjust_dialog_begin(&c->audio->codec, &d, kind, codec_type(c), &params, text, sizeof text);
    emit(c, text);
    while (!d.done) {
        codec_adjust_dialog_key(&c->audio->codec, &d, wait_key(c), text, sizeof text);
        emit(c, text);
    }
    sys->watchdog_start(sys->ctx, APP_WATCHDOG_BOOT_MS);
}

static void debug_level(struct console_actions *c, bool up)
{
    struct app *a = c->app;
    uint8_t level = a->debug_level;

    if (up && level < 3)
        ++level;
    else if (!up && level > 0)
        --level;
    if (level == a->debug_level)
        return;
    app_set_debug_level(a, level);
    emitf(c, "debug level %d\n", level);
}

/* The one-line answer of a toggle: its name and the new state, as the page shows it. */
static void reply_on(struct console_actions *c, const char *name, bool on)
{
    emitf(c, "%s  %s\n", name, on ? "on" : "off");
}

static void debug_toggle(struct console_actions *c, enum console_action action, uint8_t key)
{
    struct app *a = c->app;
    unsigned port;
    bool on;

    switch (action) {
    case CONSOLE_ACTION_DEBUG_COM_TRACE:
        port = (unsigned)(key - '0');
        on = !com_debug_get_trace(&a->com_debug, port);
        app_debug_com_trace_set(a, port, on);
        emitf(c, "com%u debug  %s\n", port, on ? "on" : "off");
        return;
    case CONSOLE_ACTION_DEBUG_COM_ASCII:
        port = (unsigned)(key - '4');
        on = !com_debug_get_ascii(&a->com_debug, port);
        com_debug_set_ascii(&a->com_debug, port, on);
        emitf(c, "com%u ascii  %s\n", port, on ? "on" : "off");
        return;
    case CONSOLE_ACTION_DEBUG_TIMESTAMP:
        on = !com_debug_get_timestamp(&a->com_debug);
        com_debug_set_timestamp(&a->com_debug, on);
        reply_on(c, "timestamps", on);
        return;
    default: {
        static const struct { uint8_t action, flag; const char *name; } FLAGS[] = {
            {CONSOLE_ACTION_DEBUG_DEBUG2, APP_DEBUG_DEBUG2, "debug2"},
            {CONSOLE_ACTION_DEBUG_ICOM_MIC, APP_DEBUG_ICOM_MIC, "icom mic"},
            {CONSOLE_ACTION_DEBUG_MODE10, APP_DEBUG_MODE10, "mode 10"},
            {CONSOLE_ACTION_DEBUG_WINKEYER, APP_DEBUG_WINKEYER, "winkeyer"},
        };
        unsigned i = 0;
        while (i + 1 < sizeof FLAGS / sizeof FLAGS[0] && FLAGS[i].action != action)
            ++i;
        on = !app_debug_flag_get(a, (enum app_debug_flag)FLAGS[i].flag);
        app_debug_flag_set(a, (enum app_debug_flag)FLAGS[i].flag, on);
        reply_on(c, FLAGS[i].name, on);
        return;
    }
    }
}

/* Debug menu 'y': loops until ESC. Every key from the isprint set of v2.95 (0x20..0x7e) is echoed as "%c\n"; '+' and '-' step a
 * 32-bit counter and send "RG0nnn;" then "RG1nnn;" to the radio as two COM0 messages of 7 bytes (a counter above 999 is cut to its first 7 characters).
 * v2.95 feeds the watchdog once per pass and polls the keys without waiting. */
static void yaesu_rg_test(struct console_actions *c)
{
    const struct platform_system_hal *sys = &c->app->hw->system;
    unsigned value = 0;
    int key;

    emit(c, "yaesu rg0/1 test, esc to exit\n");
    do {
        sys->watchdog_feed(sys->ctx);
        key = wait_key(c);
        if (key >= ' ' && key <= '~')
            emitf(c, "%c\n", key);
        if (key == '+' || key == '-') {
            value += key == '+' ? 1u : (unsigned)-1;
            for (unsigned unit = 0; unit < 2; ++unit) {
                char msg[16];

                (void)fmt_snprintf(msg, sizeof msg, "RG%u%03u;", unit, value);
                app_com0_message(c->app, (const uint8_t *)msg, RG_MESSAGE_LEN);
            }
        }
    } while (key != CONSOLE_KEY_ESC);
}

/* ---- flash ---- */

static void flash_dump_bytes(struct console_actions *c, const char *label, uint32_t addr, size_t len)
{
    uint8_t data[FLASH_DUMP_STAGING_BYTES];

    spi_flash_read(&c->app->flash, addr, data, len);
    emit(c, label);
    for (size_t i = 0; i < len; ++i)
        emitf(c, "%02x ", data[i]);
    emit(c, "\n");
}

/* Flash `0`, `1`, `2` output: settings head, sector 1 head, two staging windows. */
static void flash_dump(struct console_actions *c)
{
    flash_dump_bytes(c, "", 0, FLASH_DUMP_HEAD_BYTES);
    flash_dump_bytes(c, "", FLASH_DUMP_SECOND, FLASH_DUMP_HEAD_BYTES);
    flash_dump_bytes(c, "staging: ", FW_IMAGE_STAGING_BASE, FLASH_DUMP_STAGING_BYTES);
    flash_dump_bytes(c, "staging +10000: ", FW_IMAGE_STAGING_BASE + FLASH_DUMP_STAGING_STEP, FLASH_DUMP_STAGING_BYTES);
}

static void flash_action(struct console_actions *c, enum console_action action)
{
    struct spi_flash *f = &c->app->flash;

    switch (action) {
    case CONSOLE_ACTION_FLASH_READ: flash_dump(c); break;
    case CONSOLE_ACTION_FLASH_ID: emitf(c, "%04x\n", spi_flash_read_id(f)); break;
    case CONSOLE_ACTION_FLASH_STATUS: emitf(c, "%02x\n", spi_flash_read_status(f)); break;
    case CONSOLE_ACTION_FLASH_WRITE_STATUS: spi_flash_write_status(f, 0); break;
    case CONSOLE_ACTION_FLASH_ENABLE: spi_flash_write_enable(f); break;
    case CONSOLE_ACTION_FLASH_DISABLE: spi_flash_write_disable(f); break;
    case CONSOLE_ACTION_FLASH_ERASE_SECTOR: spi_flash_erase_sector(f, 0); break;
    case CONSOLE_ACTION_FLASH_ERASE_BLOCK: spi_flash_erase_block64(f, 0); break;
    case CONSOLE_ACTION_FLASH_ERASE_CHIP: spi_flash_chip_erase(f); break;
    case CONSOLE_ACTION_FLASH_DELETE_PROFILES:
        (void)firmware_update_erase_profiles(f);
        emit(c, "profiles deleted\n");
        break;
    default: emit(c, NOT_AVAILABLE); break;
    }
}

/* ---- OpenRRC option of program mode 20: CAT filter and pass-through groups (radio/modes_d.h, enum modes_d_ts590_pass) ---- */

static const char *const TS590_PASS_SHORT[] = {"s-meter", "rf gain", "status", "read-only", "queries", "errors", "filter"};

static const char *const TS590_PASS_NAMES[] = {
    "S-meter: SM passes as SM, no RG meter writes or echo filter",
    "RF gain: RG replies from radio pass (radio unit only)",
    "status: IF and PS replies pass, bare PS; queries pass",
    "read-only: ID BY FV MR XI VS3 VS4 replies, bare queries",
    "queries: bare RA; RM; PA; not mangled (control unit only)",
    "errors: ?; from the radio passes",
    "filter: mode 18 twin filter, a..f apply; off: unchanged CAT",
};

static void ts590_pass_show(struct console_actions *c)
{
    const uint8_t v = app_ts590_pass_get(c->app);
    struct openrrc_options stored;
    const bool have = app_options_read_stored(c->app, &stored);
    char line[64];

    /* fmt_snprintf, not the console's v2.95-style printf: upper-case hex as the documentation writes the values */
    const unsigned mode = (unsigned)settings_get_number(&c->app->settings, SETTING_MODE);
    (void)fmt_snprintf(line, sizeof line, "CAT controller (mode 20): %02X %s\n", (unsigned)v,
                       (v & MODES_D_CTRL_FILTER) ? "(filtered)" : "(unchanged CAT)");
    emit(c, line);
    for (unsigned i = 0; i < sizeof TS590_PASS_NAMES / sizeof TS590_PASS_NAMES[0]; ++i)
        emitf(c, "%c: [%c] %s\n", 'a' + (int)i, (v >> i) & 1u ? 'x' : ' ', TS590_PASS_NAMES[i]);
    if (have) {
        (void)fmt_snprintf(line, sizeof line, "flash: %02X%s\n", (unsigned)stored.ts590_pass,
                           stored.ts590_pass == v ? "" : " (differs, s saves)");
        emit(c, line);
    } else {
        emit(c, "flash: no record (boots with 00)\n");
    }
    if (mode != MODES_D_CTRL)
        emit(c, "note: used only in program mode 20; set it on both units\n");
}

static void ts590_pass_action(struct console_actions *c, enum console_action action, uint8_t key)
{
    uint8_t v = app_ts590_pass_get(c->app);

    switch (action) {
    case CONSOLE_ACTION_RADIO_TS590_PASS_TOGGLE:
        if (key >= 'a' && key <= 'g')
            v ^= (uint8_t)(1u << (key - 'a'));
        break;
    case CONSOLE_ACTION_RADIO_TS590_PASS_ALL: v |= MODES_D_TS590_PASS_ALL; break;   /* the groups; g stays as it is */
    case CONSOLE_ACTION_RADIO_TS590_PASS_NONE: v &= (uint8_t)~MODES_D_TS590_PASS_ALL; break;
    case CONSOLE_ACTION_RADIO_TS590_PASS_SAVE:
        emit(c, app_options_save(c->app) ? "pass-through saved\n" : "pass-through NOT saved (flash write failed or read-only build)\n");
        return;
    default: break;
    }
    app_ts590_pass_set(c->app, v);
    if (action == CONSOLE_ACTION_RADIO_TS590_PASS_TOGGLE && key >= 'a' && key <= 'g') {
        emitf(c, "pass %s  %s\n", TS590_PASS_SHORT[key - 'a'], (v >> (key - 'a')) & 1u ? "on" : "off");
    } else {
        char line[24];
        (void)fmt_snprintf(line, sizeof line, "pass-through  %02X\n", (unsigned)v);
        emit(c, line);
    }
}

/* ---- hardware test ---- */

/* Stock v2.95 hwtest labels OUT-2 and OUT-3 map to I/O OUT2 and OUT1, respectively. */
static const enum radioctrl_pin HWTEST_PINS[] = { RC_PIN_OUT0, RC_PIN_OUT2, RC_PIN_OUT1, RC_PIN_RTS0, RC_PIN_RADIO_PTT, RC_PIN_POWER_P130 };
static const char *const HWTEST_PIN_NAMES[] = { "out 1", "out 2", "out 3", "rts 0", "p3.26", "p1.30" };

static void hwtest_toggle(struct console_actions *c, uint8_t key)
{
    const struct platform_gpio_hal *g = &c->app->hw->gpio;
    const unsigned index = (unsigned)(key - '1');
    const bool level = !g->read(g->ctx, HWTEST_PINS[index]);

    g->write(g->ctx, HWTEST_PINS[index], level);
    reply_on(c, HWTEST_PIN_NAMES[index], level);
}

static int port_pin(const struct platform_gpio_hal *g, uint8_t port, uint8_t bit)
{
    return g->read_port_pin != NULL && g->read_port_pin(g->ctx, port, bit) ? 1 : 0;
}

/* Hwtest `7`, in OpenRRC's console layout (lowercase labels in one column). Pins as v2.95 hwtest key 7: in 0..2 = P2.10/11/13; CTS-0 = P4.28 on hardware revision > 2, else P2.9;
 * P3.25, P1.27, P1.30; USB-vcc = P0.20 on revision > 5, else P1.27; pwr = supply value / raw ADC 1;
 * hw = revision / raw ADC 5; CW-pot = raw ADC 0. */
static void hwtest_inputs(struct console_actions *c)
{
    const struct app *a = c->app;
    const struct platform_gpio_hal *g = &a->hw->gpio;
    const uint8_t port2 = a->hw->ext_io.read_port2_byte1 != NULL ? a->hw->ext_io.read_port2_byte1(a->hw->ext_io.ctx) : 0;
    const enum radio_modes_pin cts = a->hw_rev > 2 ? RADIO_MODES_PIN_P428 : RADIO_MODES_PIN_P209;
    const uint32_t supply = adc_read(&a->hw->adc, ADC_CHANNEL_SUPPLY);

    emitf(c, "in 0      %d\nin 1      %d\nin 2      %d\ncts 0     %d\n", (port2 & EXT_IO_FIO2PIN1_IN0) != 0 ? 1 : 0,
          (port2 & EXT_IO_FIO2PIN1_IN1) != 0 ? 1 : 0, (port2 & EXT_IO_FIO2PIN1_IN2) != 0 ? 1 : 0,
          g->read_extra != NULL && g->read_extra(g->ctx, cts) ? 1 : 0);
    emitf(c, "p3.25     %d   panel on, radio on, ear\np1.27     %d   icom mic rx\np1.30     %d   sip on\nusb vcc   %d\n",
          g->read(g->ctx, RC_PIN_SENSE_P325) ? 1 : 0, port_pin(g, 1, 27), g->read(g->ctx, RC_PIN_POWER_P130) ? 1 : 0,
          a->hw_rev > 5 ? port_pin(g, 0, 20) : port_pin(g, 1, 27));
    emitf(c, "supply    %d (adc %d)\nhw rev    %d (adc %d)\ncw pot    %d\n", (int)adc_supply_value(supply), (int)supply,
          a->hw_rev, (int)adc_read(&a->hw->adc, ADC_CHANNEL_HW_REV), (int)adc_read(&a->hw->adc, ADC_CHANNEL_CW_POT));
}

/* v2.95 echoes COM0 and COM2 while the menu is open ("COM0 echo", "COM2 echo"). */
static void hwtest_echo(struct console_actions *c)
{
    static const enum uart_id ports[] = { UART_ID_2, UART_ID_3 };

    for (unsigned i = 0; i < sizeof ports / sizeof ports[0]; ++i) {
        struct uart_port *u = &c->app->uart[ports[i]];
        int ch;

        while ((ch = uart_port_getc(u)) >= 0)
            (void)uart_port_put(u, (uint8_t)ch);
    }
}

static void led_pattern(struct console_actions *c, uint8_t key)
{
    static const uint16_t patterns[] = { STATUS_LED_PATTERN_OFF, STATUS_LED_PATTERN_ON, STATUS_LED_PATTERN_SLOW,
                                         STATUS_LED_PATTERN_NORMAL, STATUS_LED_PATTERN_FAST,
                                         STATUS_LED_PATTERN_SUPERFAST, STATUS_LED_PATTERN_FLASH };

    status_led_set(&c->app->led, STATUS_LED_ALL, patterns[key - '0']);
    emitf(c, "led  %s\n", LED_NAMES[key - '0']);
}

static void hwtest_enter(struct console_actions *c)
{
    struct app *a = c->app;

    a->hw_test_mode = true;
    status_led_set(&a->led, STATUS_LED_STATUS, STATUS_LED_PATTERN_NORMAL);
    status_led_set(&a->led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_FAST);
    status_led_set(&a->led, STATUS_LED_CALL, STATUS_LED_PATTERN_SUPERFAST);
}

/* ---- SIP ---- */

static void sip_notice_poll(struct console_actions *c)
{
    struct app *a = c->app;

    switch (sip_session_take_notice(&a->sip)) {
    case SIP_NOTICE_REMOTE_HANGUP:
    case SIP_NOTICE_CALL_REJECTED:
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_IDLE, AUDIO_PATH_SOURCE);
        break;
    case SIP_NOTICE_CONNECTED:
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_DUPLEX, 0);
        break;
    default:
        break;
    }
}

/* Tone patterns of the SIP indications: tone table index, one play length and the number of plays. */
enum {
    NOTICE_TONE_LOCAL = 1,
    NOTICE_TONE_INCOMING = 4, NOTICE_INCOMING_MS = 5000, NOTICE_INCOMING_PLAYS = 6,
    NOTICE_TONE_REJECTED = 5, NOTICE_REJECTED_MS = 500, NOTICE_REJECTED_PLAYS = 6,
    NOTICE_TONE_RINGING = 3, NOTICE_RINGING_MS = 5000, NOTICE_RINGING_PLAYS = 6,
    NOTICE_TONE_FAILED = 7, NOTICE_FAILED_MS = 0x5d2, NOTICE_FAILED_PLAYS = 3,
    DEBUG_SIP_STATUS = 2
};

void console_actions_sip_audio_notice(struct console_actions *c)
{
    struct app *a = c->app;
    enum sip_notice notice;

    if (num8_setting(a, SETTING_DIS_AT) != 0 || c->menu.state == CONSOLE_MENU_SIP)
        return;
    notice = sip_session_take_notice(&a->sip);
    if (a->debug_level >= DEBUG_SIP_STATUS && (uint8_t)notice != c->last_notice) {
        emitf(c, "sip status %d\n", (int)notice);
        c->last_notice = (uint8_t)notice;
    }
    switch (notice) {
    case SIP_NOTICE_INCOMING_CALL:
        audio_control_tone_play(&a->audio, NOTICE_TONE_LOCAL, NOTICE_TONE_INCOMING, NOTICE_INCOMING_MS, NOTICE_INCOMING_PLAYS);
        break;
    case SIP_NOTICE_REMOTE_HANGUP:
    case SIP_NOTICE_CONNECTED:
    case SIP_NOTICE_RADIO_INFO:
        audio_control_tone_stop(&a->audio, false);
        break;
    case SIP_NOTICE_CALL_REJECTED:
        audio_control_tone_play(&a->audio, NOTICE_TONE_LOCAL, NOTICE_TONE_REJECTED, NOTICE_REJECTED_MS, NOTICE_REJECTED_PLAYS);
        break;
    case SIP_NOTICE_REMOTE_RINGING:
        audio_control_tone_play(&a->audio, NOTICE_TONE_LOCAL, NOTICE_TONE_RINGING, NOTICE_RINGING_MS, NOTICE_RINGING_PLAYS);
        break;
    case SIP_NOTICE_FAILED:
        audio_control_tone_play(&a->audio, NOTICE_TONE_LOCAL, NOTICE_TONE_FAILED, NOTICE_FAILED_MS, NOTICE_FAILED_PLAYS);
        break;
    default:
        break;
    }
}

static void sip_action(struct console_actions *c, enum console_action action)
{
    struct app *a = c->app;

    switch (action) {
    case CONSOLE_ACTION_SIP_INVITE:
        sip_session_command(&a->sip, SIP_CMD_CALL, settings_get_string(&a->settings, SETTING_SIP_CONTACT));
        break;
    case CONSOLE_ACTION_SIP_OK:
        sip_session_command(&a->sip, SIP_CMD_ANSWER, NULL);
        break;
    case CONSOLE_ACTION_SIP_BYE:
        sip_session_command(&a->sip, SIP_CMD_HANGUP, NULL);
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_BOTH_OPEN, AUDIO_PATH_SOURCE);
        break;
    case CONSOLE_ACTION_SIP_REGISTER:
        sip_session_command(&a->sip, SIP_CMD_REGISTER, NULL);
        break;
    case CONSOLE_ACTION_SIP_INFO:
        sip_session_command(&a->sip, SIP_CMD_INFO, SIP_INFO_TEXT);
        break;
    default:
        sip_notice_poll(c);
        break;
    }
}

/* ---- sys ---- */

/* One prompt of a sys menu dialog: "\n<label> : ", then a line ended by CR or ESC (the setup editor's rules, ESC does not cancel); backspace
 * removes a character. Returns the length. */
static size_t read_line(struct console_actions *c, char *out, size_t cap)
{
    size_t n = 0;

    for (;;) {
        const int key = wait_key(c);

        if (key == CONSOLE_KEY_ENTER || key == CONSOLE_KEY_ESC)
            break;
        if (key == CONSOLE_KEY_BACKSPACE) {
            if (n != 0) {
                --n;
                emit(c, "\b \b");
            }
        } else if (key >= ' ' && key < 0x7f && n + 1 < cap) {
            out[n++] = (char)key;
            emit_put(c, (uint8_t)key);
        }
    }
    out[n] = '\0';
    emit(c, "\n");
    return n;
}

static size_t prompt_line(struct console_actions *c, const char *label, char *out, size_t cap)
{
    emit(c, "\n");
    emit(c, label);
    emit(c, " : ");
    return read_line(c, out, cap);
}

static void emit_line(void *ctx, const char *text) { emit(ctx, text); }

static void sys_network_info(struct console_actions *c)
{
    char text[NETWORK_REPORT_MAX];

    if (network_report_format(c->app, text, sizeof text))
        emit(c, text);
    if (c->app->eth_running)
        eth_diag_report(&c->app->eth, emit_line, c);
    else
        emitf(c, "eth     not started  status %u  mdio 0x%03x\n", (unsigned)c->app->eth.start_status,
              (unsigned)c->app->eth.mdio_fail);
}

/* Completion callback of the console STUN test, as in v2.95. */
static void stun_test_done(void *user, uint8_t id, unsigned nat_type, const uint8_t ip[4], uint16_t port)
{
    struct console_actions *c = user;
    char scratch[STUN_NAT_NAME_MAX];

    if (ip == NULL) {
        emit(c, "stun: no answer\n");
        return;
    }
    emitf(c, "stun: %s, id %d, %u.%u.%u.%u:%d\n", stun_nat_type_name(nat_type, scratch), id, ip[0], ip[1], ip[2], ip[3], port);
}

/* Queues one test of the SIP port; the answer is printed by the callback while the main loop runs. */
static void sys_stun_test(struct console_actions *c)
{
    char server[CONSOLE_ACTIONS_PROMPT_MAX + 1];
    int request;

    if (prompt_line(c, "STUN server (empty: " STUN_DEFAULT_SERVER ")", server, sizeof server) == 0)
        strcpy(server, STUN_DEFAULT_SERVER);
    request = stun_client_request(&c->app->stun.client, server, (uint16_t)settings_get_number(&c->app->settings, SETTING_SIP_PORT),
                                  stun_test_done, c);
    if (request < 0)
        emitf(c, "stun: request failed (%d)\n", request);
    else
        emitf(c, "stun: request %d sent\n", request);
}

static void sys_dns_query(struct console_actions *c)
{
    const struct platform_net_hal *net = &c->app->hw->net;

    if (prompt_line(c, "Host name", c->dns_host, sizeof c->dns_host) == 0)
        return;
    net->dns_request(net->ctx, c->dns_host);
    c->dns_wait_polls = CONSOLE_ACTIONS_DNS_WAIT_POLLS;
}

/* Every 10 ms while a query is pending: print the answer, or give up. */
static void dns_poll(struct console_actions *c)
{
    const struct platform_net_hal *net = &c->app->hw->net;
    uint8_t ip[4];

    if (c->dns_wait_polls == 0)
        return;
    if (net->dns_result(net->ctx, ip)) {
        c->dns_wait_polls = 0;
        emitf(c, "dns: %s  %u.%u.%u.%u\n", c->dns_host, ip[0], ip[1], ip[2], ip[3]);
    } else if (--c->dns_wait_polls == 0) {
        emitf(c, "dns: no answer for %s\n", c->dns_host);
    }
}

static void sys_udp_send(struct console_actions *c)
{
    char ip[CONSOLE_ACTIONS_PROMPT_MAX + 1], port[CONSOLE_ACTIONS_PROMPT_MAX + 1], times[CONSOLE_ACTIONS_PROMPT_MAX + 1];

    (void)prompt_line(c, "IP address", ip, sizeof ip);
    (void)prompt_line(c, "Port", port, sizeof port);
    (void)prompt_line(c, "Count", times, sizeof times);
    (void)udp_cmd_send_test(&c->app->udp_test.cmd, ip, port, times);
}

static void sys_udp_receive(struct console_actions *c)
{
    char port[CONSOLE_ACTIONS_PROMPT_MAX + 1];

    (void)prompt_line(c, "Port", port, sizeof port);
    (void)udp_cmd_listen(&c->app->udp_test.cmd, port);
}

/* Settings save of the live image. The identity flag set by the sys menu key & (or the USB identity write) makes this save write the backup record too. */
static void save_live_settings(struct console_actions *c)
{
    struct app *a = c->app;
    const struct platform_store_hal *store = &a->hw->store;
    const bool with_backup = a->identity_changed && store->settings_save_backup != NULL;

    settings_seal(&a->settings, false);
    a->identity_changed = false;
    if (!(with_backup ? store->settings_save_backup(store->ctx, &a->settings) : store->settings_save(store->ctx, &a->settings)))
        emit(c, SETUP_SAVE_FAILED);
}

static void setup_editor(struct console_actions *c, bool edit)
{
    struct app *a = c->app;
    const struct platform_system_hal *sys = &a->hw->system;
    const struct setup_editor_options opt = { edit, false };
    const struct setup_editor_io io = { c, emit_put, editor_get };

    sys->watchdog_start(sys->ctx, CONSOLE_ACTIONS_WDT_DIALOG_MS);
    setup_editor_run(&a->settings, &opt, &io);
    sys->watchdog_start(sys->ctx, APP_WATCHDOG_BOOT_MS);
    if (edit)
        save_live_settings(c);
}

/* Sys menu '&'. */
static void sys_mark(struct console_actions *c)
{
    emit(c, "*\n");
    c->app->identity_changed = true;
}

/* Sys menu '3': everything but the identity items becomes 0xff. */
static void sys_setup_clear(struct console_actions *c)
{
    emit(c, "clear all settings? (Y/N)\n");
    if (wait_key(c) != YES_KEY)
        return;
    settings_clear(&c->app->settings, 0xff);
    save_live_settings(c);
}

/* Sys menu '4': one request to the configured server now. */
static void sys_sntp(struct console_actions *c)
{
    app_sntp_request(&c->app->sntp, settings_sntp_server(&c->app->settings));
}

/* Sys menu '5': the clock, whether or not it was ever set. */
static void sys_rtc(struct console_actions *c)
{
    const struct platform_system_hal *sys = &c->app->hw->system;
    struct rtc_time t;

    if (sys->rtc_read == NULL) {
        emit(c, NOT_AVAILABLE);
        return;
    }
    (void)sys->rtc_read(sys->ctx, &t);
    emitf(c, "%04d-%02d-%02d %02d:%02d:%02d\n", t.year, t.month, t.day, t.hour, t.minute, t.second);
}

/* COM function setup (1, mode, terminator, rts/cts) for COM1: the app keeps the result in com_function[0] (what the mode handlers are configured from). */
static void com1_function_apply(struct console_actions *c)
{
    struct app *a = c->app;

    app_com_function_set(a, 1, (uint8_t)settings_get_number(&a->settings, SETTING_UART0_MODE),
                         (uint8_t)settings_get_number(&a->settings, SETTING_UART0_TERMINATOR),
                         (uint8_t)settings_get_number(&a->settings, SETTING_UART0_RTS_CTS));
}

/* Sys menu 'r': 0 -> 1, anything else -> 0. The setting is changed in RAM only (v2.95 does not save it). */
static void sys_com1_rts_cts(struct console_actions *c)
{
    struct settings *s = &c->app->settings;
    const uint32_t flag = settings_get_number(s, SETTING_UART0_RTS_CTS) == 0 ? 1 : 0;

    settings_set_number(s, SETTING_UART0_RTS_CTS, flag);
    reply_on(c, "com1 rts/cts", flag != 0);
    com1_function_apply(c);
}

/* Sys menu 'p': one key, '0'..'5' (v2.95 does not check the range: the store treats anything above 5 as 0). */
static void sys_profile(struct console_actions *c)
{
    struct app *a = c->app;
    const struct platform_store_hal *store = &a->hw->store;
    int key;

    emitf(c, "profile: 0 default, 1-%u extension\n", PROFILE_EXTENSIONS);
    key = wait_key(c);
    if (store->select_profile == NULL) {
        emit(c, NOT_AVAILABLE);
        return;
    }
    (void)store->select_profile(store->ctx, &a->settings, (uint8_t)(key - '0'));
}

enum { PROGRAM_MODE_PRESET = 0xff };   /* program_mode_prompt: the 't' answer */

/* Program mode prompt: the list "<n> - <name>" for every program mode, then the test preset. The answer is a mode number
 * of one or two digits (v2.95 reads one character, so modes 10 and above could not be chosen) or 't'; anything else, an empty
 * answer included, asks again. */
static uint8_t program_mode_prompt(struct console_actions *c)
{
    char scratch[16];
    char answer[3];

    for (;;) {
        emit(c, "\n");
        for (unsigned mode = 0; mode < PROGRAM_MODE_COUNT; ++mode) {
            emitf(c, "%s\n", app_program_mode_name((uint8_t)mode, scratch));
        }
        emit(c, "t - ft-8x7 test preset\nmode: ");
        const size_t n = read_line(c, answer, sizeof answer);
        if (n == 1 && (answer[0] == 't' || answer[0] == 'T'))
            return PROGRAM_MODE_PRESET;
        const bool digits = n != 0 && is_digit_char(answer[0]) && (n == 1 || is_digit_char(answer[1]));
        if (digits && parse_dec(answer) < PROGRAM_MODE_COUNT)
            return (uint8_t)parse_dec(answer);
    }
}

/* Asked when the unit's stored type is the other one. */
static bool confirm_unit(struct console_actions *c, unsigned unit)
{
    emit(c, unit == UNIT_CONTROL ? "\nis this unit a control? (Y/N)\n" : "\nis this unit a radio? (Y/N)\n");
    return wait_key(c) == YES_KEY;
}

/* The "FT-8x7 TEST" preset applied after the defaults (radio and control variants). */
static void defaults_test_preset(struct console_actions *c, unsigned unit)
{
    struct app *a = c->app;
    struct settings *s = &a->settings;

    emit(c, "test preset: program mode 3, com1 rts/cts on\n");
    if (unit == UNIT_CONTROL) {
        settings_set_number(s, SETTING_ENABLE, 0);
        app_keyer_apply_settings(a);
    } else {
        settings_set_number(s, SETTING_OUT2_MODE_RADIO, 0);
    }
    settings_set_number(s, SETTING_COM2_MODE, TEST_COM2_MODE);
    settings_set_number(s, SETTING_UART0_RTS_CTS, 1);
    settings_set_report_when_inactive(s, true);
    settings_set_number(s, SETTING_ETH_T, TEST_ETH_T);
    if (unit == UNIT_RADIO) {
        if ((settings_get_product_id(s) & PRODUCT_ID_STEREO_BIT) != 0)
            settings_set_number(s, SETTING_AUDIO_DUAL_RX, 1);
        if (settings_get_number(s, SETTING_AUDIO_DUAL_RX) != 0)
            emit(c, "stereo on\n");
        a->mixer.sw.stereo = settings_get_number(s, SETTING_AUDIO_DUAL_RX) != 0;
    }
    com1_function_apply(c);
    settings_set_usb_serial_fixed(s, false);
    save_live_settings(c);
}

/* Sys menu 'c' (unit 1, Control) and 'd' (unit 2, Radio): two confirmations at most, then the defaults of the typed program mode
 * written to the live image and the active profile. No restart (v2.95 runs on with the old state). */
static void sys_defaults(struct console_actions *c, unsigned unit)
{
    struct app *a = c->app;
    const struct platform_system_hal *sys = &a->hw->system;
    const struct platform_store_hal *store = &a->hw->store;
    const uint8_t stored_type = a->settings.raw[settings_off_device_type];
    bool preset;
    uint8_t mode;

    sys->watchdog_start(sys->ctx, CONSOLE_ACTIONS_WDT_DEFAULTS_MS);
    emit(c, unit == UNIT_CONTROL ? "set control defaults? (Y/N)\n" : "set radio defaults? (Y/N)\n");
    if (wait_key(c) == YES_KEY) {
        mode = program_mode_prompt(c);
        preset = mode == PROGRAM_MODE_PRESET;
        if (preset)
            mode = TEST_PROGRAM_MODE;
        const bool other_unit = unit == UNIT_CONTROL ? stored_type == 0 : stored_type == 1;

        if ((preset || !other_unit || confirm_unit(c, unit)) && store->defaults_to_live != NULL) {
            if (!store->defaults_to_live(store->ctx, &a->settings, (uint8_t)unit, mode))
                emit(c, SETUP_SAVE_FAILED);
            else if (preset)
                defaults_test_preset(c, unit);
        }
    }
    sys->watchdog_start(sys->ctx, APP_WATCHDOG_BOOT_MS);
}

static void watchdog_reset(struct console_actions *c)
{
    const struct platform_system_hal *sys = &c->app->hw->system;

    emit(c, "watchdog reset\n");
    sys->watchdog_start(sys->ctx, 1);
    for (;;)
        sys->idle(sys->ctx);
}

/* Reports are roughly 420 characters at most; TEXT_MAX * 4 provides ample headroom. */
static void print_report(struct console_actions *c, size_t (*report)(void *ctx, char *out, size_t cap))
{
    char text[TEXT_MAX * 4];
    size_t n;

    if (report == NULL) {
        emit(c, NOT_AVAILABLE);
        return;
    }
    n = report(c->io.ctx, text, sizeof text);
    text[n < sizeof text ? n : sizeof text - 1] = '\0';
    emit(c, text);
}

static void baudot_action(struct console_actions *c, enum console_action action, uint8_t key)
{
    struct app *a = c->app;

    switch (action) {
    case CONSOLE_ACTION_USB_LINE_STATUS_ON: baudot_set_line(&a->baudot, true); break;
    case CONSOLE_ACTION_USB_LINE_STATUS_OFF: baudot_set_line(&a->baudot, false); break;
    case CONSOLE_ACTION_USB_BAUDOT_ALL:
        for (int16_t code = 0; code < BAUDOT_CODES; ++code)
            (void)baudot_enqueue(&a->baudot, code);
        break;
    default:
        (void)baudot_enqueue(&a->baudot, (int16_t)(key & 0x1f));
        break;
    }
}

/* RTP receive statistics (struct rtp_stats) and the Ethernet receive drops, which show up in "lost" as if the network
 * had lost the packets. Every line fits 64 columns with any counter value. */
static void audio_rtp_stats(struct console_actions *c)
{
    struct app *a = c->app;
    struct rtp_stats st;
    char qmin[4] = "-";

    rtp_stats_snapshot(&a->rtp, &st);
    if (st.queue_min != RTP_QUEUE_MIN_UNSET)
        (void)fmt_snprintf(qmin, sizeof qmin, "%u", (unsigned)st.queue_min);

    emitf(c, "rx      packets %u  lost %u  late %u\n", (unsigned)st.rx_packets, (unsigned)st.rx_lost,
          (unsigned)st.rx_late);
    emitf(c, "rx      reorder %u  dup %u  overflow %u\n", (unsigned)st.rx_reordered, (unsigned)st.rx_dup,
          (unsigned)st.rx_overflow);
    emitf(c, "rx      resync %u  long gap %u\n", (unsigned)st.rx_resync, (unsigned)st.rx_long_gap);
    emitf(c, "play    underrun %u  replayed %u\n", (unsigned)st.rx_underrun, (unsigned)st.rx_main_stall);
    if (rtp_smooth_playout(&a->rtp))
        emitf(c, "play    gaps filled %u  noise %u\n", (unsigned)st.rx_gap_filled, (unsigned)st.rx_concealed);
    /* The target is the live playout delay (packets); the configured one is `start` on the queue line. */
    if (a->rtp.adapt)
        emitf(c, "adapt   target %u  dropped %u  repeated %u\n", (unsigned)a->rtp.target, (unsigned)st.rx_adapt_drop,
              (unsigned)st.rx_adapt_repeat);
    emitf(c, "eth rx  ring full %u  overrun %u  crc %u\n", (unsigned)a->eth.counters.rx_ring_full,
          (unsigned)a->eth.counters.rx_overrun, (unsigned)a->eth.counters.rx_crc);
    /* The step is named by its trace point (platform_hal.h APP_TRACE_*): 01xx loop steps, 02xx-06xx scheduler tasks. */
    emitf(c, "loop    pop gap max %u ms  step max %u ms at %04x\n", (unsigned)a->loop.pop_gap_max_ms,
          (unsigned)a->loop.step_max_ms, (unsigned)a->loop.step_max_where);
    emitf(c, "queue   now %u  min %s  max %u  start %u  depth %u\n", (unsigned)a->rtp.queue_len, qmin,
          (unsigned)st.queue_max, (unsigned)a->rtp.jitter_start, (unsigned)a->rtp.jitter_depth);
    if (st.delay_valid)
        emitf(c, "delay   %u ms  max %u ms\n", (unsigned)st.delay_cur_ms, (unsigned)st.delay_max_ms);
    else
        emit(c, "delay   -\n");
    if (st.rx_rate_khz != 0 && st.rx_frames != 0) {
        const uint32_t tenths = ((uint32_t)st.rx_frames * 10u + st.rx_rate_khz / 2u) / st.rx_rate_khz;
        emitf(c, "frame   %u @ %u kHz (%u.%u ms)\n", (unsigned)st.rx_frames, (unsigned)st.rx_rate_khz,
              (unsigned)(tenths / 10u), (unsigned)(tenths % 10u));
    } else {
        emit(c, "frame   -\n");
    }
}

static void audio_action(struct console_actions *c, enum console_action action, const char args[][CONSOLE_LINE_BUFFER], uint8_t key)
{
    struct app *a = c->app;

    switch (action) {
    case CONSOLE_ACTION_AUDIO_IDLE: audio_idle(c); break;
    case CONSOLE_ACTION_AUDIO_OPEN:
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_BOTH_OPEN, AUDIO_PATH_SOURCE);
        audio_control_set_bypass(&a->audio, false);
        break;
    case CONSOLE_ACTION_AUDIO_BYPASS: audio_control_set_bypass(&a->audio, true); break;
    case CONSOLE_ACTION_AUDIO_RTP:
        if (!audio_rtp_loopback(c))
            return;
        break;
    case CONSOLE_ACTION_AUDIO_TONE_1000_LOCAL: tone_note(c, 0, TONE_1000_HZ, TONE_1000_LEVEL_DB, TONE_1000_TIME_MS); break;
    case CONSOLE_ACTION_AUDIO_TONE_1000_REMOTE: tone_note(c, 1, TONE_1000_HZ, TONE_1000_LEVEL_DB, TONE_1000_TIME_MS); break;
    case CONSOLE_ACTION_AUDIO_TONE_LOCAL:
        tone_note(c, key == '7' ? 1u : 0u, (uint16_t)parse_dec(args[0]), (uint8_t)parse_dec(args[1]), (uint16_t)parse_dec(args[2]));
        break;
    case CONSOLE_ACTION_AUDIO_TONE_OFF: audio_control_tone_stop(&a->audio, false); break;
    case CONSOLE_ACTION_AUDIO_SHOW_LEVELS:
        a->mixer.sw.debug_levels = !a->mixer.sw.debug_levels;
        reply_on(c, "levels", a->mixer.sw.debug_levels);
        break;
    case CONSOLE_ACTION_AUDIO_RTP_STATS:
        audio_rtp_stats(c);
        break;
    case CONSOLE_ACTION_AUDIO_SMOOTH_PLAYOUT:
        a->options.smooth_playout = !a->options.smooth_playout;
        rtp_set_smooth_playout(&a->rtp, a->options.smooth_playout);
        /* Loss concealment and adaptive delay run on the smooth playout engine: say so when they keep it on. */
        if (!a->options.smooth_playout && (a->options.concealment || a->options.adaptive_delay))
            emit(c, "smooth RTP  off  (n or j keeps it on; s saves)\n");
        else
            emitf(c, "smooth RTP  %s  (next call; s saves)\n", a->options.smooth_playout ? "on" : "off");
        break;
    case CONSOLE_ACTION_AUDIO_CONCEALMENT:
        a->options.concealment = !a->options.concealment;
        rtp_set_concealment(&a->rtp, a->options.concealment);
        emitf(c, "loss concealment  %s  (next call; s saves)\n", a->options.concealment ? "on" : "off");
        break;
    case CONSOLE_ACTION_AUDIO_ADAPTIVE_DELAY:
        a->options.adaptive_delay = !a->options.adaptive_delay;
        rtp_set_adaptive_delay(&a->rtp, a->options.adaptive_delay);
        emitf(c, "adaptive delay  %s  (next call; s saves)\n", a->options.adaptive_delay ? "on" : "off");
        break;
    case CONSOLE_ACTION_AUDIO_OPTIONS_SAVE:
        emit(c, app_options_save(a) ? "options saved\n" : "options NOT saved (flash write failed or read-only build)\n");
        break;
    case CONSOLE_ACTION_AUDIO_RTP_STATS_RESET:
        /* The Ethernet counters are diagnostics only: clearing them here lines them up with the RTP statistics. */
        rtp_stats_reset(&a->rtp);
        a->eth.counters.rx_ring_full = 0;
        a->eth.counters.rx_overrun = 0;
        a->eth.counters.rx_crc = 0;
        loop_timing_reset(&a->loop);
        emit(c, "rtp stats reset\n");
        break;
    default:
        break;
    }
    if (action <= CONSOLE_ACTION_AUDIO_RTP) {
        c->audio_mode = (uint8_t)(action - CONSOLE_ACTION_AUDIO_IDLE);
        emitf(c, "audio path  %s\n", AUDIO_PATHS[c->audio_mode]);
    }
}

static void hwtest_action(struct console_actions *c, enum console_action action, uint8_t key)
{
    struct app *a = c->app;

    switch (action) {
    case CONSOLE_ACTION_HWTEST_TOGGLE_PIN: hwtest_toggle(c, key); break;
    case CONSOLE_ACTION_HWTEST_READ_INPUTS: hwtest_inputs(c); break;
    case CONSOLE_ACTION_HWTEST_AUDIO_NORMAL:
        emit(c, "audio normal\n");
        audio_control_tone_stop(&a->audio, false);
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_BOTH_OPEN, AUDIO_PATH_SOURCE);
        audio_control_set_bypass(&a->audio, false);
        break;
    case CONSOLE_ACTION_HWTEST_AUDIO_BYPASS:
        emit(c, "audio bypass\n");
        audio_control_tone_stop(&a->audio, false);
        (void)audio_control_set_path_state(&a->audio, AUDIO_PATH_BOTH_OPEN, AUDIO_PATH_SOURCE);
        audio_control_set_bypass(&a->audio, true);
        break;
    case CONSOLE_ACTION_HWTEST_TONE_SPEAKER: tone_note(c, 0, TONE_1000_HZ, TONE_1000_LEVEL_DB, TONE_1000_TIME_MS); break;
    case CONSOLE_ACTION_HWTEST_FLASH_CHECK:
        /* "flash %s [%04x]": the ID is read twice, once for the verdict and once for the number. */
        emitf(c, "flash %s [%04x]\n", spi_flash_read_id(&a->flash) == FLASH_ID_OK ? "ok" : "error", spi_flash_read_id(&a->flash));
        break;
    default: hwtest_echo(c); break;
    }
}

static int run(void *ctx, enum console_action action, uint8_t key, const char args[][CONSOLE_LINE_BUFFER])
{
    struct console_actions *c = ctx;
    struct app *a = c->app;

    switch (action) {
    case CONSOLE_ACTION_NONE: break;
    case CONSOLE_ACTION_MEMORY_REPORT: print_report(c, c->io.memory_report); break;
    case CONSOLE_ACTION_SYSTEM_REPORT: print_report(c, c->io.system_report); break;
    case CONSOLE_ACTION_HWTEST_ENTER: hwtest_enter(c); break;
    case CONSOLE_ACTION_HWTEST_LEAVE: a->hw_test_mode = false; break;
    case CONSOLE_ACTION_PROFILE_IS_FOREIGN: {
        bool valid = false;
        const uint8_t profile = a->hw->services.stored_profile(a->hw->services.ctx, &valid);

        return valid && profile != 0;
    }
    case CONSOLE_ACTION_AUDIO_IDLE: case CONSOLE_ACTION_AUDIO_OPEN: case CONSOLE_ACTION_AUDIO_BYPASS:
    case CONSOLE_ACTION_AUDIO_RTP: case CONSOLE_ACTION_AUDIO_TONE_1000_LOCAL: case CONSOLE_ACTION_AUDIO_TONE_1000_REMOTE:
    case CONSOLE_ACTION_AUDIO_TONE_LOCAL: case CONSOLE_ACTION_AUDIO_TONE_OFF: case CONSOLE_ACTION_AUDIO_SHOW_LEVELS:
    case CONSOLE_ACTION_AUDIO_RTP_STATS: case CONSOLE_ACTION_AUDIO_RTP_STATS_RESET:
    case CONSOLE_ACTION_AUDIO_SMOOTH_PLAYOUT: case CONSOLE_ACTION_AUDIO_OPTIONS_SAVE: case CONSOLE_ACTION_AUDIO_CONCEALMENT:
    case CONSOLE_ACTION_AUDIO_ADAPTIVE_DELAY:
        audio_action(c, action, args, key);
        break;
    case CONSOLE_ACTION_CODEC_INIT: audio_control_codec_init(&a->audio); break;
    case CONSOLE_ACTION_CODEC_REGISTER: codec_register(c, key, args); break;
    case CONSOLE_ACTION_CODEC_I2S_ON: (void)i2s_audio_start(&a->i2s); break;
    case CONSOLE_ACTION_CODEC_I2S_OFF: i2s_audio_stop(&a->i2s); break;
    case CONSOLE_ACTION_CODEC_DAC_ADJUST: codec_dialog(c, CODEC_DIALOG_DAC_GAIN); break;
    case CONSOLE_ACTION_CODEC_PGA_ADJUST: codec_dialog(c, CODEC_DIALOG_INPUT_PGA); break;
    case CONSOLE_ACTION_CODEC_READ_ALL: codec_dump(c); break;
    case CONSOLE_ACTION_DEBUG_LEVEL_UP: debug_level(c, true); break;
    case CONSOLE_ACTION_DEBUG_LEVEL_DOWN: debug_level(c, false); break;
    case CONSOLE_ACTION_DEBUG_COM_TRACE: case CONSOLE_ACTION_DEBUG_COM_ASCII: case CONSOLE_ACTION_DEBUG_TIMESTAMP:
    case CONSOLE_ACTION_DEBUG_DEBUG2: case CONSOLE_ACTION_DEBUG_ICOM_MIC: case CONSOLE_ACTION_DEBUG_MODE10:
    case CONSOLE_ACTION_DEBUG_WINKEYER:
        debug_toggle(c, action, key);
        break;
    case CONSOLE_ACTION_DEBUG_YAESU_RG_TEST: yaesu_rg_test(c); break;
    case CONSOLE_ACTION_FLASH_READ: case CONSOLE_ACTION_FLASH_ID: case CONSOLE_ACTION_FLASH_STATUS:
    case CONSOLE_ACTION_FLASH_WRITE_STATUS: case CONSOLE_ACTION_FLASH_ENABLE: case CONSOLE_ACTION_FLASH_DISABLE:
    case CONSOLE_ACTION_FLASH_ERASE_SECTOR: case CONSOLE_ACTION_FLASH_ERASE_BLOCK: case CONSOLE_ACTION_FLASH_ERASE_CHIP:
    case CONSOLE_ACTION_FLASH_DELETE_PROFILES:
        flash_action(c, action);
        break;
    case CONSOLE_ACTION_HWTEST_TOGGLE_PIN: case CONSOLE_ACTION_HWTEST_READ_INPUTS: case CONSOLE_ACTION_HWTEST_AUDIO_NORMAL:
    case CONSOLE_ACTION_HWTEST_AUDIO_BYPASS: case CONSOLE_ACTION_HWTEST_TONE_SPEAKER: case CONSOLE_ACTION_HWTEST_FLASH_CHECK:
    case CONSOLE_ACTION_HWTEST_COM_ECHO:
        hwtest_action(c, action, key);
        break;
    case CONSOLE_ACTION_LED_PATTERN: led_pattern(c, key); break;
    case CONSOLE_ACTION_POWER_SHOW:
    {
        /* Power `1`: pwr = supply value / raw ADC 1; ver = raw ADC 5 scaled to 3.30 V (raw * 330 / 1023) / raw;
         * CW speed = raw ADC 0. */
        const uint32_t supply = adc_read(&a->hw->adc, ADC_CHANNEL_SUPPLY);
        const uint32_t ver = adc_read(&a->hw->adc, ADC_CHANNEL_HW_REV);
        const uint32_t cv = adc_raw_to_centivolts(ver);
        emitf(c, "supply    %d (adc %d)\nhw ref    %d.%02d V (adc %d)\ncw speed  %d\n", (int)adc_supply_value(supply), (int)supply,
              (int)(cv / 100u), (int)(cv % 100u), (int)adc_read(&a->hw->adc, ADC_CHANNEL_HW_REV),
              (int)adc_read(&a->hw->adc, ADC_CHANNEL_CW_POT));
    }
        break;
    case CONSOLE_ACTION_RADIO_TOGGLE_PANEL:
        c->panel_radio_pin = !c->panel_radio_pin;
        if (a->hw->gpio.write != NULL)
            a->hw->gpio.write(a->hw->gpio.ctx, RC_PIN_RADIO_PTT, c->panel_radio_pin);
        reply_on(c, "panel/radio", c->panel_radio_pin);
        break;
    case CONSOLE_ACTION_RADIO_TEST_KEYER_ASCII: {
        static const uint8_t chars[] = { 'O', 'P', 'E', 'N', 'R', 'R', 'C' };

        for (size_t i = 0; i < sizeof chars; ++i) {
            const uint8_t msg[CWK_ASCII_MSG_LEN] = {
                0x08, CWK_ASCII_CHAR, ++c->keyer_test_seq, 0x1e, 0x00, 0x14, chars[i]
            };
            (void)cw_keyer_ascii_rx(&a->keyer, msg, sizeof msg);
        }
        break;
    }
    case CONSOLE_ACTION_RADIO_AUDIO_STREAM:
        app_audio_off_set(a, !app_audio_off_get(a));
        emitf(c, "audio stream  %s  (s saves)\n", app_audio_off_get(a) ? "off" : "on");
        break;
    case CONSOLE_ACTION_RADIO_LEAVE_ON:
        app_leave_radio_on_set(a, !app_leave_radio_on_get(a));
        emitf(c, "leave rig on  %s  (s saves)\n", app_leave_radio_on_get(a) ? "on" : "off");
        if (!app_leave_radio_on_offered(a))
            emit(c, "no effect with this unit's role and program mode\n");
        break;
    case CONSOLE_ACTION_RADIO_SIDETONE_SOURCE: {
        const uint8_t bit = key == 'k' ? OPENRRC_SIDETONE_KEY_INPUT
                          : key == 'p' ? OPENRRC_SIDETONE_PADDLE
                                       : OPENRRC_SIDETONE_WINKEYER;
        const char *name = key == 'k' ? "key input" : key == 'p' ? "paddle" : "winkeyer";
        const uint8_t v = (uint8_t)(app_sidetone_sources_get(a) ^ bit);
        app_sidetone_sources_set(a, v);
        emitf(c, "sidetone %s  %s  (s saves)\n", name, (v & bit) != 0 ? "on" : "off");
        break;
    }
    case CONSOLE_ACTION_RADIO_TS590_PASS_SHOW: ts590_pass_show(c); break;
    case CONSOLE_ACTION_RADIO_TS590_PASS_TOGGLE: case CONSOLE_ACTION_RADIO_TS590_PASS_ALL:
    case CONSOLE_ACTION_RADIO_TS590_PASS_NONE: case CONSOLE_ACTION_RADIO_TS590_PASS_SAVE:
        ts590_pass_action(c, action, key);
        break;
    case CONSOLE_ACTION_SIP_INVITE: case CONSOLE_ACTION_SIP_OK: case CONSOLE_ACTION_SIP_BYE:
    case CONSOLE_ACTION_SIP_REGISTER: case CONSOLE_ACTION_SIP_INFO: case CONSOLE_ACTION_SIP_NOTICE_POLL:
        sip_action(c, action);
        break;
    case CONSOLE_ACTION_SYS_SETUP_EDIT: setup_editor(c, true); break;
    case CONSOLE_ACTION_SYS_SETUP_VIEW: setup_editor(c, false); break;
    case CONSOLE_ACTION_SYS_MARK: sys_mark(c); break;
    case CONSOLE_ACTION_SYS_SETUP_CLEAR: sys_setup_clear(c); break;
    case CONSOLE_ACTION_SYS_SNTP: sys_sntp(c); break;
    case CONSOLE_ACTION_SYS_RTC: sys_rtc(c); break;
    case CONSOLE_ACTION_SYS_DEFAULTS_CONTROL: sys_defaults(c, UNIT_CONTROL); break;
    case CONSOLE_ACTION_SYS_DEFAULTS_RADIO: sys_defaults(c, UNIT_RADIO); break;
    case CONSOLE_ACTION_SYS_PROFILE: sys_profile(c); break;
    case CONSOLE_ACTION_SYS_COM1_RTSCTS: sys_com1_rts_cts(c); break;
    case CONSOLE_ACTION_SYS_WDT_RESET: watchdog_reset(c); break;
    case CONSOLE_ACTION_SYS_NETWORK_INFO: sys_network_info(c); break;
    case CONSOLE_ACTION_SYS_STUN_TEST: sys_stun_test(c); break;
    case CONSOLE_ACTION_SYS_DNS_QUERY: sys_dns_query(c); break;
    case CONSOLE_ACTION_SYS_UDP_SEND: sys_udp_send(c); break;
    case CONSOLE_ACTION_SYS_UDP_RECEIVE: sys_udp_receive(c); break;
    case CONSOLE_ACTION_AUDIO_QUALITY: {
        const int quality = key >= 'a' ? key - 'a' + 9 : key - '1';

        a->audio_quality = (uint8_t)quality;
        (void)audio_coding_select(&a->coding, quality);
        emitf(c, "audio quality  %s %s\n", QUALITY_RATES[quality / 3], QUALITY_CODINGS[quality % 3]);
        break;
    }
    case CONSOLE_ACTION_USB_INSTALL_CALLBACKS:
        if (a->hw->services.usb_cdc_register_ports != NULL)
            a->hw->services.usb_cdc_register_ports(a->hw->services.ctx);
        else
            emit(c, NOT_AVAILABLE);
        break;
    case CONSOLE_ACTION_USB_LINE_STATUS_ON: case CONSOLE_ACTION_USB_LINE_STATUS_OFF: case CONSOLE_ACTION_USB_BAUDOT_ALL:
    case CONSOLE_ACTION_USB_BAUDOT_CHAR:
        baudot_action(c, action, key);
        break;
    default:
        emit(c, NOT_AVAILABLE);
        break;
    }
    return 0;
}

/* ---- console_menu_hal ---- */

static void hal_print(void *ctx, const char *text) { emit(ctx, text); }
static void hal_echo(void *ctx, uint8_t ch) { emit_put(ctx, ch); }

static void hal_flush(void *ctx)
{
    struct console_actions *c = ctx;

    if (c->io.flush_input != NULL)
        c->io.flush_input(c->io.ctx);
}

static int hal_wait(void *ctx) { return wait_key(ctx); }

/* Copies at most `max` characters and the NUL. */
static char *copy_text(char *out, const char *text, size_t max)
{
    while (max-- != 0 && *text != '\0')
        *out++ = *text++;
    *out = '\0';
    return out;
}

/* The live values of the pages (enum console_state): toggles "on " / "off" so the columns stay put. */
static void hal_state(void *ctx, uint8_t slot, char *out)
{
    const struct console_actions *c = ctx;
    const struct app *a = c->app;
    const char *text = "";
    int on = -1;

    if (slot >= CONSOLE_STATE_COM_TRACE0 && slot <= CONSOLE_STATE_COM_TRACE3)
        on = com_debug_get_trace(&a->com_debug, slot - CONSOLE_STATE_COM_TRACE0);
    else if (slot >= CONSOLE_STATE_COM_ASCII0 && slot <= CONSOLE_STATE_COM_ASCII3)
        on = com_debug_get_ascii(&a->com_debug, slot - CONSOLE_STATE_COM_ASCII0);
    else if (slot >= CONSOLE_STATE_DEBUG2 && slot <= CONSOLE_STATE_MODE10)
        on = app_debug_flag_get(a, (enum app_debug_flag)(slot - CONSOLE_STATE_DEBUG2));
    else if (slot >= CONSOLE_STATE_TS590_PASS0 && slot < CONSOLE_STATE_TS590_PASS0 + 6)
        on = (app_ts590_pass_get(a) >> (slot - CONSOLE_STATE_TS590_PASS0)) & 1u;
    else if (slot == CONSOLE_STATE_CTRL_FILTER)
        on = (app_ts590_pass_get(a) & MODES_D_CTRL_FILTER) != 0;
    else if (slot >= CONSOLE_STATE_PIN0 && slot < CONSOLE_STATE_PIN0 + 6)
        on = a->hw->gpio.read != NULL && a->hw->gpio.read(a->hw->gpio.ctx, HWTEST_PINS[slot - CONSOLE_STATE_PIN0]);
    else
        switch (slot) {
        case CONSOLE_STATE_BUILD: text = c->io.build != NULL ? c->io.build : "-"; break;
        case CONSOLE_STATE_ROLE: text = settings_is_control_panel(&a->settings) ? "control" : "radio"; break;
        case CONSOLE_STATE_UNIT:   /* at most 16 characters: the header stays in 64 columns */
            text = settings_get_string(&a->settings, SETTING_UNIT_ID);
            text = text[0] != '\0' ? text : "-";
            break;
        case CONSOLE_STATE_DEBUG_LEVEL: out[0] = (char)('0' + a->debug_level); out[1] = '\0'; return;
        case CONSOLE_STATE_TIMESTAMP: on = com_debug_get_timestamp(&a->com_debug); break;
        case CONSOLE_STATE_WINKEYER: on = app_debug_flag_get(a, APP_DEBUG_WINKEYER); break;
        case CONSOLE_STATE_AUDIO_MODE: text = c->audio_mode < 4 ? AUDIO_PATHS[c->audio_mode] : "-"; break;
        case CONSOLE_STATE_LEVELS: on = a->mixer.sw.debug_levels; break;
        case CONSOLE_STATE_SMOOTH_PLAYOUT: on = a->options.smooth_playout; break;
        case CONSOLE_STATE_CONCEALMENT: on = a->options.concealment; break;
        case CONSOLE_STATE_ADAPTIVE_DELAY: on = a->options.adaptive_delay; break;
        case CONSOLE_STATE_QUALITY:
            if (a->audio_quality < 12) {
                char *end = copy_text(out, QUALITY_RATES[a->audio_quality / 3], 3);
                *end++ = ' ';
                (void)copy_text(end, QUALITY_CODINGS[a->audio_quality % 3], 5);
                return;
            }
            break;
        case CONSOLE_STATE_PANEL: on = c->panel_radio_pin; break;
        case CONSOLE_STATE_AUDIO_STREAM: on = !app_audio_off_get(a); break;
        case CONSOLE_STATE_LEAVE_ON: on = app_leave_radio_on_get(a); break;
        case CONSOLE_STATE_SIDETONE_KEY_INPUT: on = (app_sidetone_sources_get(a) & OPENRRC_SIDETONE_KEY_INPUT) != 0; break;
        case CONSOLE_STATE_SIDETONE_PADDLE: on = (app_sidetone_sources_get(a) & OPENRRC_SIDETONE_PADDLE) != 0; break;
        case CONSOLE_STATE_SIDETONE_WINKEYER: on = (app_sidetone_sources_get(a) & OPENRRC_SIDETONE_WINKEYER) != 0; break;
        case CONSOLE_STATE_RTS_CTS: on = settings_get_number(&a->settings, SETTING_UART0_RTS_CTS) != 0; break;
        default: break;
        }
    if (on >= 0)
        text = on ? "on " : "off";
    (void)copy_text(out, text, 16);
}

void console_actions_init(struct console_actions *c, struct app *app, struct audio_platform *audio, const struct console_io *io)
{
    const struct console_menu_hal hal = { c, hal_print, hal_echo, run, hal_flush, hal_wait, hal_state };

    memset(c, 0, sizeof *c);
    c->audio_mode = 0xff;
    c->app = app;
    c->audio = audio;
    c->io = *io;
    c->wait_budget_ms = CONSOLE_ACTIONS_LOG_WAIT_BURST_MS;
    console_menu_init(&c->menu, &hal);
}

void console_actions_attach(struct console_actions *c)
{
    c->attached = settings_get_number(&c->app->settings, SETTING_UART0_MODE) == 0;
}

void console_actions_set_attached(struct console_actions *c, bool attached)
{
    c->attached = attached;
}

void console_actions_poll(struct console_actions *c)
{
    if (!c->running) {
        c->running = true;   /* the scheduler runs: boot output is over, log lines are budgeted from here on */
        c->budget_stamp_ms = *(const volatile uint32_t *)&c->app->uptime_ms;
    }
    dns_poll(c);
    if (c->waiting)
        return;     /* a prompt below on the stack owns the input (see wait_key) */
    (void)console_menu_key(&c->menu, c->attached ? c->io.read_key(c->io.ctx) : CONSOLE_NO_KEY);
}

void console_actions_print(struct console_actions *c, const char *text)
{
    emit(c, text);
}

/* Bytes `text` takes on the wire: LF goes out as CR LF. */
static size_t wire_length(const char *text)
{
    size_t n = 0;

    for (; *text != '\0'; ++text)
        n += *text == '\n' ? 2u : 1u;
    return n;
}

/* The count of dropped lines, printed before the next line that gets out ("" when none were dropped). */
static void drop_note(const struct console_actions *c, char *note, size_t cap)
{
    note[0] = '\0';
    if (c->dropped != 0)
        (void)fmt_snprintf(note, cap, "(%u log lines dropped, console busy)\n", (unsigned)c->dropped);
}

/* Bytes the line and the note take, each with the line break and the prompt that console_actions_log adds around it. */
static size_t line_need(const char *text, const char *note)
{
    const size_t per_line = 4u + CONSOLE_ACTIONS_TRACE_PROMPT_ROOM;

    return wire_length(text) + per_line + (note[0] != '\0' ? wire_length(note) + per_line : 0u);
}

static void count_drop(struct console_actions *c)
{
    if (c->dropped != UINT16_MAX)
        ++c->dropped;
}

static void print_line(struct console_actions *c, const char *note, const char *text)
{
    c->dropped = 0;
    if (note[0] != '\0')
        console_actions_log(c, note);
    console_actions_log(c, text);
}

bool console_actions_trace(struct console_actions *c, const char *text, size_t room)
{
    char note[48];

    drop_note(c, note, sizeof note);
    if (c->writing != 0 || line_need(text, note) > room) {
        count_drop(c);
        return false;
    }
    print_line(c, note, text);
    return true;
}

static uint32_t uptime_now(const struct console_actions *c) { return *(const volatile uint32_t *)&c->app->uptime_ms; }

/* Adds a tenth of the uptime since the last refill, up to the burst. */
static void budget_refill(struct console_actions *c, uint32_t now)
{
    const uint32_t gain = (now - c->budget_stamp_ms) / CONSOLE_ACTIONS_LOG_WAIT_SHARE;

    c->budget_stamp_ms += gain * CONSOLE_ACTIONS_LOG_WAIT_SHARE;
    if (gain >= (uint32_t)(CONSOLE_ACTIONS_LOG_WAIT_BURST_MS - c->wait_budget_ms))
        c->wait_budget_ms = CONSOLE_ACTIONS_LOG_WAIT_BURST_MS;
    else
        c->wait_budget_ms += (int32_t)gain;
}

bool console_actions_log_line(struct console_actions *c, const char *text, size_t room)
{
    char note[48];

    if (!c->running) {
        console_actions_log(c, text);
        return true;
    }
    if (!c->attached)
        return false;
    drop_note(c, note, sizeof note);
    const uint32_t start = uptime_now(c);
    budget_refill(c, start);
    if (line_need(text, note) > room && c->wait_budget_ms <= 0) {
        count_drop(c);
        return false;
    }
    print_line(c, note, text);
    uint32_t spent = uptime_now(c) - start;
    if (spent > (uint32_t)CONSOLE_ACTIONS_LOG_WAIT_DEBT_MAX)
        spent = (uint32_t)CONSOLE_ACTIONS_LOG_WAIT_DEBT_MAX;
    c->wait_budget_ms -= (int32_t)spent;
    if (c->wait_budget_ms < -CONSOLE_ACTIONS_LOG_WAIT_DEBT_MAX)
        c->wait_budget_ms = -CONSOLE_ACTIONS_LOG_WAIT_DEBT_MAX;
    return true;
}

void console_actions_log(struct console_actions *c, const char *text)
{
    const size_t len = strlen(text);
    const bool prompt = console_menu_prompt_shown(&c->menu);

    if (prompt)
        emit(c, "\n");   /* a log line between keys: on its own line, then the prompt again */
    emit(c, text);
    if (len == 0 || text[len - 1] != '\n')
        emit(c, "\n");
    if (prompt)
        console_menu_prompt(&c->menu);
}
