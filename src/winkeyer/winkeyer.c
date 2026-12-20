/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "winkeyer.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <string.h>

#define RING_MASK (WINKEYER_BUFFER_SIZE - 1u)
#define ELEMENT_NONE ""

/* Command bytes of the WinKeyer protocol, as this firmware handles them. */
enum {
    CMD_ADMIN = 0x00, CMD_SIDETONE = 0x01, CMD_SET_WPM = 0x02, CMD_WEIGHTING = 0x03,
    CMD_PTT_TIMING = 0x04, CMD_SETUP_POT = 0x05, CMD_PAUSE = 0x06, CMD_GET_POT = 0x07,
    CMD_BACKSPACE = 0x08, CMD_PIN_CONFIG = 0x09, CMD_CLEAR_BUFFER = 0x0A,
    CMD_KEY_IMMEDIATE = 0x0B, CMD_HSCW_SPEED = 0x0C, CMD_FARNSWORTH = 0x0D,
    CMD_SET_MODE = 0x0E, CMD_LOAD_DEFAULTS = 0x0F, CMD_FIRST_EXTENSION = 0x10,
    CMD_KEY_COMP = 0x11, CMD_PADDLE_SWITCHPOINT = 0x12, CMD_NOP = 0x13,
    CMD_SOFT_PADDLE = 0x14, CMD_GET_STATUS = 0x15, CMD_POINTER = 0x16, CMD_DIT_DAH_RATIO = 0x17,
    CMD_PTT = 0x18, CMD_KEY_BUFFERED = 0x19, CMD_WAIT = 0x1A, CMD_MERGE = 0x1B,
    CMD_BUFFERED_SPEED = 0x1C, CMD_HSCW_BUFFERED = 0x1D, CMD_CANCEL_BUFFERED_SPEED = 0x1E,
    CMD_BUFFERED_NOP = 0x1F,
    FIRST_CHARACTER = 0x20
};

enum {
    ADMIN_CALIBRATE = 0x00, ADMIN_HOST_OPEN = 0x02, ADMIN_ECHO_TEST = 0x04,
    ADMIN_PADDLE_A2D = 0x05, ADMIN_SPEED_A2D = 0x06, ADMIN_GET_VALUES = 0x07,
    ADMIN_GET_CAL = 0x09, ADMIN_WK1_MODE = 0x0A, ADMIN_WK2_MODE = 0x0B,
    ADMIN_STANDALONE_MSG = 0x0E, ADMIN_LOAD_DEFAULTS = 0x0F, ADMIN_EXT_REPLY = 0x10
};

enum {
    POINTER_RESET = 0, POINTER_OVERWRITE = 1, POINTER_APPEND = 2, POINTER_FILL_NULLS = 3
};

#define ADMIN_DUMMY_LEN 3u        /* 00h 00h/0Eh/0Fh swallow exactly one more byte */
#define ECHO_TEST_LEN 3u
#define SETUP_POT_LEN 4u
#define PTT_TIMING_LEN 3u
#define LOAD_DEFAULTS_LEN 16u     /* command + 15 parameters */
#define POINTER_PARAM_LEN 3u
#define MERGE_LEN 3u
#define MODE_ECHO_BIT 0x04u
#define SPEED_POT_RANGE_MASK 0x3Fu
#define DIT_MS_NUMERATOR 1200u    /* PARIS: dit = 1200 ms / wpm */

/* Bytes a buffered command (18h..1Fh) occupies in the ring, command included. */
static const uint8_t buffered_command_len[8] = {2, 2, 2, 3, 2, 2, 1, 1};

static const struct {
    uint8_t character;
    const char *elements;
} patterns[] = {
    {'!', "..--."}, {'&', ".-..."}, {'(', "-.--."}, {')', "-.--.-"}, {'+', ".-.-."},
    {',', "--..--"}, {'-', "-....-"}, {'.', ".-.-.-"}, {'/', "-..-."}, {'0', "-----"},
    {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"}, {'5', "....."},
    {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."}, {':', "---..."},
    {';', "-.-.-."}, {'=', "-...-"}, {'?', "..--.."}, {'A', ".-"}, {'B', "-..."},
    {'C', "-.-."}, {'D', "-.."}, {'E', "."}, {'F', "..-."}, {'G', "--."},
    {'H', "...."}, {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."},
    {'M', "--"}, {'N', "-."}, {'O', "---"}, {'P', ".--."}, {'Q', "--.-"},
    {'R', ".-."}, {'S', "..."}, {'T', "-"}, {'U', "..-"}, {'V', "...-"},
    {'W', ".--"}, {'X', "-..-"}, {'Y', "-.--"}, {'Z', "--.."},
    {0x8A, "----"}, {0xC4, ".-.-"}, {0xC5, ".--.-"}, {0xC9, "..-.."}, {0xD6, "---."},
    {0xDC, "..--"},
};

const char *winkeyer_pattern(uint8_t character)
{
    for (size_t i = 0; i < sizeof patterns / sizeof patterns[0]; ++i) {
        if (patterns[i].character == character) {
            return patterns[i].elements;
        }
    }
    return ELEMENT_NONE;
}

uint8_t winkeyer_dit_ms(unsigned wpm)
{
    if (wpm == 0) {
        return 0;
    }
    return (uint8_t)((DIT_MS_NUMERATOR / wpm) & 0xFFu);
}

/* ---- output to the host ---- */

static void host_send(struct winkeyer *wk, const uint8_t *data, size_t len)
{
    for (unsigned port = 1; port <= WINKEYER_PORT_COUNT; ++port) {
        if (wk->hal.port_is_winkeyer(wk->hal.ctx, port)) {
            wk->hal.serial_write(wk->hal.ctx, port, data, len);
        }
    }
}

static void host_send_byte(struct winkeyer *wk, uint8_t byte)
{
    host_send(wk, &byte, 1);
}

static void send_speed_pot(struct winkeyer *wk, unsigned wpm)
{
    uint8_t byte = WINKEYER_SPEED_POT_BASE;
    if (wpm >= wk->pot_min_wpm) {
        byte = (uint8_t)(((wpm - wk->pot_min_wpm) & SPEED_POT_RANGE_MASK) | WINKEYER_SPEED_POT_BASE);
    }
    host_send_byte(wk, byte);
}

/* Idle status is owed once the buffer has drained. */
static void report_idle_if_done(struct winkeyer *wk)
{
    if (wk->busy_reported && wk->ring_count == 0) {
        host_send_byte(wk, WINKEYER_STATUS_IDLE);
        wk->busy_reported = false;
    }
}

static void report_busy(struct winkeyer *wk)
{
    if (!wk->busy_reported) {
        host_send_byte(wk, WINKEYER_STATUS_BUSY);
        wk->busy_reported = true;
    }
}

/* ---- ring buffer ---- */

static uint8_t ring_next(uint8_t index)
{
    return (uint8_t)((index + 1u) & RING_MASK);
}

/* Drop `n` (>= 1) bytes from the head. Returns the byte now at the head, which
 * may be stale when the ring ran empty. */
static uint8_t ring_consume(struct winkeyer *wk, uint8_t n)
{
    uint8_t head = wk->ring_head;
    uint8_t last = 0;
    do {
        if (wk->ring_count == 0) {
            wk->ring_head = head;
            return last;
        }
        --wk->ring_count;
        head = ring_next(head);
        last = wk->ring[head];
        --n;
    } while (n != 0);
    wk->ring_head = head;
    return last;
}

/* Insert `byte` at tail+1, shifting the queued bytes behind it up by one. */
static void ring_insert(struct winkeyer *wk, uint8_t byte)
{
    const uint8_t position = ring_next(wk->ring_tail);
    uint8_t shifted[WINKEYER_BUFFER_SIZE + 1u];
    size_t shifted_len = 0;
    uint8_t index = wk->ring_head;

    for (uint8_t i = 0; i < wk->ring_count; ++i) {
        if (index == position) {
            shifted[shifted_len++] = ' ';
        }
        shifted[shifted_len++] = wk->ring[index];
        index = ring_next(index);
    }
    index = wk->ring_head;
    for (size_t i = 0; i < shifted_len; ++i) {
        wk->ring[index] = shifted[i];
        index = ring_next(index);
    }
    wk->ring[position] = byte;
    wk->ring_tail = position;
}

enum { PRINT_MAX = 80 };

/* Print to the system log: always (`always`) or only while the console's winkeyer-debug toggle is on. */
static void print_text(const struct winkeyer *wk, bool always, const char *fmt, ...)
{
    char text[PRINT_MAX];
    va_list ap;

    if (wk->hal.print == NULL || (!always && !wk->config.debug)) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    wk->hal.print(wk->hal.ctx, text);
}

/* Queue one byte. False (and the byte is dropped) when the ring is full. */
static bool ring_push(struct winkeyer *wk, uint8_t byte)
{
    if (wk->ring_count >= WINKEYER_BUFFER_SIZE) {
        print_text(wk, true, "winkeyer: buffer full, byte dropped\n");
        if (wk->echo) {
            host_send_byte(wk, byte);
        }
        return false;
    }
    if (wk->insert_mode) {
        ring_insert(wk, byte);
    } else {
        wk->ring[wk->ring_tail] = byte;
        wk->ring_tail = ring_next(wk->ring_tail);
    }
    ++wk->ring_count;
    print_text(wk, false, "winkeyer: queued %02x\n", (unsigned)byte);
    return true;
}

static void ring_clear(struct winkeyer *wk)
{
    wk->ring_head = 0;
    wk->ring_tail = 0;
    wk->ring_count = 0;
}

/* ---- host command parser ---- */

static void cmd_done(struct winkeyer *wk)
{
    wk->cmd_len = 0;
}

static void push_command_bytes(struct winkeyer *wk)
{
    if (!wk->paddle_lock) {
        for (uint8_t i = 0; i < wk->cmd_len; ++i) {
            (void)ring_push(wk, wk->cmd[i]);
        }
    } else {
        print_text(wk, false, "winkeyer: command %02xh blocked while the paddle is in use\n", (unsigned)wk->cmd[0]);
    }
    cmd_done(wk);
}

static void handle_admin(struct winkeyer *wk)
{
    static const uint8_t revision = WINKEYER_REVISION;
    static const uint8_t zero_reply[WINKEYER_GET_VALUES_LEN] = {0};

    switch (wk->cmd[1]) {
    case ADMIN_CALIBRATE:
    case ADMIN_STANDALONE_MSG:
    case ADMIN_LOAD_DEFAULTS:
        if (wk->cmd_len >= ADMIN_DUMMY_LEN) {
            cmd_done(wk);
        }
        return;
    case ADMIN_HOST_OPEN:
        host_send(wk, &revision, 1);
        break;
    case ADMIN_ECHO_TEST:
        if (wk->cmd_len < ECHO_TEST_LEN) {
            return;
        }
        host_send_byte(wk, wk->cmd[2]);
        break;
    case ADMIN_PADDLE_A2D:
    case ADMIN_SPEED_A2D:
    case ADMIN_GET_CAL:
    case ADMIN_EXT_REPLY:
        host_send(wk, zero_reply, 1);
        break;
    case ADMIN_GET_VALUES:
        host_send(wk, zero_reply, WINKEYER_GET_VALUES_LEN);
        break;
    case ADMIN_WK1_MODE:
    case ADMIN_WK2_MODE:
        wk->buffered_wpm = 0;
        break;
    default:
        break;
    }
    cmd_done(wk);
}

static void handle_pointer(struct winkeyer *wk)
{
    switch (wk->cmd[1]) {
    case POINTER_RESET:
        wk->ring_tail = 0;
        wk->insert_mode = false;
        break;
    case POINTER_OVERWRITE:
    case POINTER_APPEND:
        if (wk->cmd_len < POINTER_PARAM_LEN) {
            return;
        }
        if (wk->cmd[2] < WINKEYER_BUFFER_SIZE) {
            wk->ring_tail = wk->cmd[2];
            wk->insert_mode = (wk->cmd[1] == POINTER_OVERWRITE);
        }
        break;
    case POINTER_FILL_NULLS:
        if (wk->cmd_len < POINTER_PARAM_LEN) {
            return;
        }
        {
            unsigned room = WINKEYER_BUFFER_SIZE - wk->ring_tail;
            unsigned n = wk->cmd[2] < room ? wk->cmd[2] : room;
            uint8_t index = wk->ring_tail;
            for (unsigned i = 0; i < n; ++i) {
                wk->ring[index++] = 0;
            }
        }
        break;
    default:
        break;
    }
    cmd_done(wk);
}

static void handle_backspace(struct winkeyer *wk)
{
    if (wk->ring_count > 1) {
        --wk->ring_count;
        wk->ring_tail = (uint8_t)((wk->ring_tail - 1u) & RING_MASK);
        report_idle_if_done(wk);
    }
    cmd_done(wk);
}

static void handle_clear_buffer(struct winkeyer *wk)
{
    ring_clear(wk);
    wk->insert_mode = false;
    cmd_done(wk);
    report_idle_if_done(wk);
}

/* Command with `len` bytes in total (command + parameters), no effect here. */
static bool need_bytes(const struct winkeyer *wk, uint8_t len)
{
    return wk->cmd_len >= len;
}

void winkeyer_rx_byte(struct winkeyer *wk, uint8_t byte)
{
    if (wk->cmd_len >= WINKEYER_CMD_MAX) {
        wk->cmd_len = 0;
    }
    wk->cmd[wk->cmd_len++] = byte;

    switch (wk->cmd[0]) {
    case CMD_ADMIN:
        if (wk->cmd_len > 1) {
            handle_admin(wk);
        }
        return;
    case CMD_SIDETONE:
    case CMD_PAUSE:
    case CMD_PIN_CONFIG:
    case CMD_KEY_IMMEDIATE:
    case CMD_HSCW_SPEED:
    case CMD_FIRST_EXTENSION:
    case CMD_PADDLE_SWITCHPOINT:
    case CMD_SOFT_PADDLE:
        if (need_bytes(wk, 2)) {
            cmd_done(wk);
        }
        return;
    case CMD_SET_WPM:
        if (need_bytes(wk, 2)) {
            wk->host_wpm = wk->cmd[1];
            wk->buffered_wpm = 0;
            cmd_done(wk);
        }
        return;
    case CMD_WEIGHTING:
    case CMD_FARNSWORTH:
    case CMD_KEY_COMP:
    case CMD_DIT_DAH_RATIO:
        if (need_bytes(wk, 2)) {
            wk->buffered_wpm = 0;
            cmd_done(wk);
        }
        return;
    case CMD_PTT_TIMING:
        if (need_bytes(wk, PTT_TIMING_LEN)) {
            cmd_done(wk);
        }
        return;
    case CMD_SETUP_POT:
        if (need_bytes(wk, SETUP_POT_LEN)) {
            wk->pot_min_wpm = wk->cmd[1];
            cmd_done(wk);
        }
        return;
    case CMD_GET_POT:
        send_speed_pot(wk, wk->hal.speed_wpm(wk->hal.ctx));
        cmd_done(wk);
        return;
    case CMD_BACKSPACE:
        handle_backspace(wk);
        return;
    case CMD_CLEAR_BUFFER:
        handle_clear_buffer(wk);
        return;
    case CMD_SET_MODE:
        if (need_bytes(wk, 2)) {
            wk->echo = (wk->cmd[1] & MODE_ECHO_BIT) != 0;
            wk->buffered_wpm = 0;
            print_text(wk, false, "winkeyer: echo %u\n", wk->echo ? 1u : 0u);
            cmd_done(wk);
        }
        return;
    case CMD_LOAD_DEFAULTS:
        if (need_bytes(wk, LOAD_DEFAULTS_LEN)) {
            cmd_done(wk);
        }
        return;
    case CMD_NOP:
        cmd_done(wk);
        return;
    case CMD_GET_STATUS:
        host_send_byte(wk, WINKEYER_STATUS_IDLE);
        cmd_done(wk);
        return;
    case CMD_POINTER:
        if (wk->cmd_len > 1) {
            handle_pointer(wk);
        }
        return;
    case CMD_PTT:
    case CMD_KEY_BUFFERED:
    case CMD_WAIT:
    case CMD_BUFFERED_SPEED:
    case CMD_HSCW_BUFFERED:
        if (need_bytes(wk, 2)) {
            push_command_bytes(wk);
        }
        return;
    case CMD_MERGE:
        if (need_bytes(wk, MERGE_LEN)) {
            push_command_bytes(wk);
        }
        return;
    case CMD_CANCEL_BUFFERED_SPEED:
    case CMD_BUFFERED_NOP:
        push_command_bytes(wk);
        return;
    default:
        (void)ring_push(wk, wk->cmd[0]);
        cmd_done(wk);
        return;
    }
}

/* ---- keyer ---- */

static void send_key_event(struct winkeyer *wk, uint32_t timestamp, bool down, uint8_t dit_ms)
{
    struct winkeyer_key_event event;
    ++wk->event_sequence;
    event.timestamp_ms = timestamp;
    event.key_down = down;
    event.key_param = wk->config.key_param;
    event.dit_ms = dit_ms;
    event.sequence = wk->event_sequence;
    wk->hal.key_event(wk->hal.ctx, &event);
}

static uint16_t dah_ms(const struct winkeyer *wk, uint8_t dit_ms)
{
    return (uint16_t)(((unsigned)dit_ms * wk->config.dah_ratio_x10) / 10u);
}

/* Character fully sent (or it has no elements): echo it, drop it and add the gap. */
static void finish_character(struct winkeyer *wk, uint8_t dit_ms)
{
    uint16_t gap = dit_ms;

    print_text(wk, false, "\n");
    if (wk->merge_pending) {
        wk->merge_pending = false;
    } else {
        gap = dah_ms(wk, dit_ms);
    }
    wk->countdown_ms = (uint16_t)(wk->countdown_ms + gap);
    if (wk->echo) {
        host_send_byte(wk, wk->ring[wk->ring_head]);
    }
    (void)ring_consume(wk, 1);
    if (wk->ring_count == 0) {
        wk->ring_head = 0;
        wk->ring_tail = 0;
    }
}

/* Not in a call: queued text is discarded at one byte per tick, as if sent. */
static void drain_without_call(struct winkeyer *wk)
{
    const uint8_t head = wk->ring[wk->ring_head];
    uint8_t length = 1;
    if (head >= CMD_PTT && head <= CMD_BUFFERED_NOP) {
        length = buffered_command_len[head - CMD_PTT];
    } else if (head >= FIRST_CHARACTER) {
        report_busy(wk);
    }
    if (wk->echo && head >= FIRST_CHARACTER) {
        host_send_byte(wk, head);
    }
    (void)ring_consume(wk, length);
}

static void run_buffered_command(struct winkeyer *wk, uint8_t command)
{
    switch (command) {
    case CMD_PTT:
    case CMD_KEY_BUFFERED:
    case CMD_HSCW_BUFFERED:
        print_text(wk, false, "winkeyer: command %02xh skipped\n", (unsigned)command);
        (void)ring_consume(wk, 1);   /* skip the parameter; the command is dropped below */
        break;
    case CMD_WAIT:
        wk->wait_seconds = ring_consume(wk, 1);
        print_text(wk, false, "winkeyer: wait %d s\n", (int)wk->wait_seconds);
        break;
    case CMD_MERGE:
        wk->merge_pending = true;
        print_text(wk, false, "winkeyer: merge the next two characters\n");
        break;
    case CMD_BUFFERED_SPEED:
        wk->buffered_wpm = ring_consume(wk, 1);
        print_text(wk, false, "winkeyer: buffered speed %d wpm\n", (int)wk->buffered_wpm);
        break;
    case CMD_CANCEL_BUFFERED_SPEED:
        wk->buffered_wpm = 0;
        print_text(wk, false, "winkeyer: buffered speed cancelled\n");
        break;
    case CMD_BUFFERED_NOP:
        print_text(wk, false, "winkeyer: buffered no-op\n");
        break;
    default:   /* anything below 18h that got into the ring */
        print_text(wk, true, "winkeyer: unknown buffered command %d\n", (int)command);
        break;
    }
    (void)ring_consume(wk, 1);
}

static uint8_t current_dit_ms(const struct winkeyer *wk)
{
    if (wk->buffered_wpm != 0) {
        return winkeyer_dit_ms(wk->buffered_wpm);
    }
    if (wk->host_wpm != 0) {
        return winkeyer_dit_ms(wk->host_wpm);
    }
    return winkeyer_dit_ms((uint8_t)wk->hal.speed_wpm(wk->hal.ctx));
}

static void send_element(struct winkeyer *wk, uint8_t dit_ms)
{
    const bool is_dit = (*wk->pattern == '.');

    print_text(wk, false, "%c", *wk->pattern);
    const uint16_t duration = is_dit ? dit_ms : dah_ms(wk, dit_ms);

    report_busy(wk);
    wk->countdown_ms = duration;
    if (wk->config.sidetone_hz != 0) {
        wk->hal.sidetone(wk->hal.ctx, wk->config.sidetone_hz, wk->config.sidetone_volume, duration);
    }
    ++wk->pattern;
    send_key_event(wk, wk->now_ms, true, dit_ms);
    send_key_event(wk, wk->now_ms + duration, false, dit_ms);

    if (*wk->pattern != '\0') {
        wk->countdown_ms = (uint16_t)(wk->countdown_ms + dit_ms);
        return;
    }
    finish_character(wk, dit_ms);
}

static void send_head_character(struct winkeyer *wk, uint8_t character)
{
    const uint8_t dit_ms = current_dit_ms(wk);

    if (*wk->pattern == '\0') {
        wk->pattern = winkeyer_pattern(character);
        print_text(wk, false, "winkeyer: '%c' is %s\n", (char)character, wk->pattern);
        if (*wk->pattern == '\0') {
            finish_character(wk, dit_ms);
            return;
        }
    }
    send_element(wk, dit_ms);
}

void winkeyer_tick_ms(struct winkeyer *wk)
{
    if (!wk->config.control_panel || !wk->config.keyer_enabled) {
        return;
    }

    const uint8_t wpm = (uint8_t)wk->hal.speed_wpm(wk->hal.ctx);
    if (wk->reported_wpm != wpm) {
        wk->reported_wpm = wpm;
        send_speed_pot(wk, wpm);
    }
    ++wk->now_ms;

    if (wk->countdown_ms != 0) {
        --wk->countdown_ms;
        if (wk->countdown_ms != 0) {
            return;
        }
        report_idle_if_done(wk);
    }
    if (wk->ring_count == 0) {
        wk->pattern = ELEMENT_NONE;
        return;
    }
    if (wk->wait_seconds != 0) {
        return;
    }
    if (!wk->hal.call_active(wk->hal.ctx)) {
        drain_without_call(wk);
        return;
    }

    const uint8_t head = wk->ring[wk->ring_head];
    if (head < FIRST_CHARACTER) {
        run_buffered_command(wk, head);
        return;
    }
    send_head_character(wk, head);
}

void winkeyer_tick_second(struct winkeyer *wk)
{
    if (wk->wait_seconds != 0) {
        --wk->wait_seconds;
    }
}

void winkeyer_paddle(struct winkeyer *wk, bool active)
{
    static const uint8_t released[2] = {WINKEYER_STATUS_BUSY, WINKEYER_STATUS_IDLE};

    if (!wk->config.keyer_enabled) {
        return;
    }
    if (!active) {
        wk->paddle_lock = false;
        host_send(wk, released, sizeof released);
        return;
    }
    ring_clear(wk);
    wk->cmd_len = 0;
    wk->busy_reported = false;
    wk->insert_mode = false;
    wk->paddle_lock = true;
    host_send_byte(wk, WINKEYER_STATUS_BREAKIN_BUSY);
}

void winkeyer_init(struct winkeyer *wk, const struct winkeyer_config *config,
                   const struct winkeyer_hal *hal)
{
    memset(wk, 0, sizeof *wk);
    wk->config = *config;
    wk->hal = *hal;
    wk->pattern = ELEMENT_NONE;
}
