/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "winkeyer.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <string.h>

#define RING_MASK (WINKEYER_BUFFER_SIZE - 1u)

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
    ADMIN_CALIBRATE = 0x00, ADMIN_RESET = 0x01, ADMIN_HOST_OPEN = 0x02, ADMIN_HOST_CLOSE = 0x03, ADMIN_ECHO_TEST = 0x04,
    ADMIN_PADDLE_A2D = 0x05, ADMIN_SPEED_A2D = 0x06, ADMIN_GET_VALUES = 0x07,
    ADMIN_GET_CAL = 0x09, ADMIN_WK1_MODE = 0x0A, ADMIN_WK2_MODE = 0x0B, ADMIN_LOAD_EEPROM = 0x0D,
    ADMIN_STANDALONE_MSG = 0x0E, ADMIN_LOAD_X1MODE = 0x0F, ADMIN_EXT_REPLY = 0x10,
    ADMIN_RTTY_MODE = 0x13, ADMIN_LOAD_X2MODE = 0x16, ADMIN_SIDETONE_VOLUME = 0x19
};

enum {
    POINTER_RESET = 0, POINTER_OVERWRITE = 1, POINTER_APPEND = 2, POINTER_FILL_NULLS = 3
};

/* Total bytes of an admin command, sub-command included. Commands that carry parameters
 * (some only on later WinKeyer revisions) are read whole, so a host probing for them cannot
 * leave a parameter byte behind to be taken as a command or as text. */
#define ADMIN_PLAIN_LEN 2u
#define ADMIN_ONE_PARAM_LEN 3u    /* 00h 00h/04h/0Eh/0Fh/16h/19h: one more byte */
#define ADMIN_RTTY_LEN 4u         /* 00h 13h: two parameter bytes */
#define LOAD_EEPROM_LEN 256u      /* data bytes after 00h 0Dh, discarded */
#define SETUP_POT_LEN 4u
#define PTT_TIMING_LEN 3u
#define LOAD_DEFAULTS_LEN 16u     /* command + 15 parameters */
#define POINTER_PARAM_LEN 3u
#define MERGE_LEN 3u
#define MODE_CONTEST_SPACING_BIT 0x01u
#define MODE_ECHO_BIT 0x04u
#define X1MODE_LETTERSPACE_SHIFT 4u
#define SPEED_POT_RANGE_MASK 0x3Fu
#define DIT_MS_NUMERATOR 1200u    /* PARIS: dit = 1200 ms / wpm */

#define STATUS_BUSY 0x04u
#define STATUS_BREAKIN 0x02u

/* Host keying parameter limits and neutral values. */
#define WEIGHT_NONE 50u
#define WEIGHT_MIN 10u
#define WEIGHT_MAX 90u
#define RATIO_STANDARD 50u        /* 1:3 */
#define RATIO_MIN 33u
#define RATIO_MAX 66u
#define FARNSWORTH_MIN_WPM 10u
#define WPM_MIN 5u                /* WinKeyer's lowest speed */
#define MS_PER_TAIL_STEP 10u
#define DITS_PER_TAIL 3u          /* PTT tail delay: 3 dits + tail setting * 10 ms */
#define LETTERSPACE_PERCENT_STEP 2u
#define DITS_PER_DAH 3u           /* at the standard ratio */
#define TUNE_REFRESH_MS 250u      /* the radio site lets go of a key held 1 s without a new event */
#define TUNE_MAX_MS 60000u        /* OpenRRC's own limit: a host that never sends 0Bh 00h does not hold a carrier */
#define DITS_PER_LETTER_GAP 3u
#define DITS_PER_WORD_EXTRA 4u    /* a space after the letter gap: 7 dits in all */
#define CONTEST_DITS_PER_WORD_EXTRA 3u
/* Farnsworth spacing after the ARRL standard: the extra delay per word, in ms, is
 * 60000 / overall wpm - 37200 / character wpm, shared 3/19 to a letter gap and 7/19 to a word gap. */
#define FARNSWORTH_OVERALL_MS 60000u
#define FARNSWORTH_CHARACTER_MS 37200u
#define FARNSWORTH_SHARES 19u

/* Bytes a buffered command (18h..1Fh) occupies in the ring, command included. */
static const uint8_t buffered_command_len[8] = {2, 2, 2, 3, 2, 2, 1, 1};

/* ---- Morse table ----
 *
 * One byte per character: the elements from bit 0 up (0 = dit, 1 = dah), then a 1 that marks
 * the end. 0 means the character has no elements. */
enum { DI = 0, DA = 1 };
#define M1(a) (uint8_t)(0x02u | (a))
#define M2(a, b) (uint8_t)(0x04u | ((b) << 1) | (a))
#define M3(a, b, c) (uint8_t)(0x08u | ((c) << 2) | ((b) << 1) | (a))
#define M4(a, b, c, d) (uint8_t)(0x10u | ((d) << 3) | ((c) << 2) | ((b) << 1) | (a))
#define M5(a, b, c, d, e) (uint8_t)(0x20u | ((e) << 4) | ((d) << 3) | ((c) << 2) | ((b) << 1) | (a))
#define M6(a, b, c, d, e, f) \
    (uint8_t)(0x40u | ((f) << 5) | ((e) << 4) | ((d) << 3) | ((c) << 2) | ((b) << 1) | (a))
#define M7(a, b, c, d, e, f, g) \
    (uint8_t)(0x80u | ((g) << 6) | ((f) << 5) | ((e) << 4) | ((d) << 3) | ((c) << 2) | ((b) << 1) | (a))

#define TABLE_FIRST 0x20u
#define TABLE_END 0x60u
#define PAD_CHARACTER 0x7Cu       /* "|": half a dit of extra space */

/* 0x20..0x5F. Deviation from v2.95: the WinKeyer prosign characters " $ ' < > @ [ \ ] are keyed
 * (v2.95 left them out). "!" and "&" keep the v2.95 patterns although WinKeyer leaves them
 * unmapped, and ":" and ";" keep their usual Morse. */
static const uint8_t morse_ascii[TABLE_END - TABLE_FIRST] = {
    ['!' - TABLE_FIRST] = M5(DI, DI, DA, DA, DI),
    ['"' - TABLE_FIRST] = M6(DI, DA, DI, DI, DA, DI),      /* RR */
    ['$' - TABLE_FIRST] = M7(DI, DI, DI, DA, DI, DI, DA),  /* SX */
    ['&' - TABLE_FIRST] = M5(DI, DA, DI, DI, DI),
    ['\'' - TABLE_FIRST] = M6(DI, DA, DA, DA, DA, DI),     /* WG */
    ['(' - TABLE_FIRST] = M5(DA, DI, DA, DA, DI),          /* KN */
    [')' - TABLE_FIRST] = M6(DA, DI, DA, DA, DI, DA),      /* KK */
    ['+' - TABLE_FIRST] = M5(DI, DA, DI, DA, DI),          /* AR */
    [',' - TABLE_FIRST] = M6(DA, DA, DI, DI, DA, DA),
    ['-' - TABLE_FIRST] = M6(DA, DI, DI, DI, DI, DA),      /* DU */
    ['.' - TABLE_FIRST] = M6(DI, DA, DI, DA, DI, DA),
    ['/' - TABLE_FIRST] = M5(DA, DI, DI, DA, DI),          /* DN */
    ['0' - TABLE_FIRST] = M5(DA, DA, DA, DA, DA),
    ['1' - TABLE_FIRST] = M5(DI, DA, DA, DA, DA),
    ['2' - TABLE_FIRST] = M5(DI, DI, DA, DA, DA),
    ['3' - TABLE_FIRST] = M5(DI, DI, DI, DA, DA),
    ['4' - TABLE_FIRST] = M5(DI, DI, DI, DI, DA),
    ['5' - TABLE_FIRST] = M5(DI, DI, DI, DI, DI),
    ['6' - TABLE_FIRST] = M5(DA, DI, DI, DI, DI),
    ['7' - TABLE_FIRST] = M5(DA, DA, DI, DI, DI),
    ['8' - TABLE_FIRST] = M5(DA, DA, DA, DI, DI),
    ['9' - TABLE_FIRST] = M5(DA, DA, DA, DA, DI),
    [':' - TABLE_FIRST] = M6(DA, DA, DA, DI, DI, DI),
    [';' - TABLE_FIRST] = M6(DA, DI, DA, DI, DA, DI),
    ['<' - TABLE_FIRST] = M5(DI, DA, DI, DA, DI),          /* AR */
    ['=' - TABLE_FIRST] = M5(DA, DI, DI, DI, DA),          /* BT */
    ['>' - TABLE_FIRST] = M6(DI, DI, DI, DA, DI, DA),      /* SK */
    ['?' - TABLE_FIRST] = M6(DI, DI, DA, DA, DI, DI),
    ['@' - TABLE_FIRST] = M6(DI, DA, DA, DI, DA, DI),      /* AC */
    ['A' - TABLE_FIRST] = M2(DI, DA),
    ['B' - TABLE_FIRST] = M4(DA, DI, DI, DI),
    ['C' - TABLE_FIRST] = M4(DA, DI, DA, DI),
    ['D' - TABLE_FIRST] = M3(DA, DI, DI),
    ['E' - TABLE_FIRST] = M1(DI),
    ['F' - TABLE_FIRST] = M4(DI, DI, DA, DI),
    ['G' - TABLE_FIRST] = M3(DA, DA, DI),
    ['H' - TABLE_FIRST] = M4(DI, DI, DI, DI),
    ['I' - TABLE_FIRST] = M2(DI, DI),
    ['J' - TABLE_FIRST] = M4(DI, DA, DA, DA),
    ['K' - TABLE_FIRST] = M3(DA, DI, DA),
    ['L' - TABLE_FIRST] = M4(DI, DA, DI, DI),
    ['M' - TABLE_FIRST] = M2(DA, DA),
    ['N' - TABLE_FIRST] = M2(DA, DI),
    ['O' - TABLE_FIRST] = M3(DA, DA, DA),
    ['P' - TABLE_FIRST] = M4(DI, DA, DA, DI),
    ['Q' - TABLE_FIRST] = M4(DA, DA, DI, DA),
    ['R' - TABLE_FIRST] = M3(DI, DA, DI),
    ['S' - TABLE_FIRST] = M3(DI, DI, DI),
    ['T' - TABLE_FIRST] = M1(DA),
    ['U' - TABLE_FIRST] = M3(DI, DI, DA),
    ['V' - TABLE_FIRST] = M4(DI, DI, DI, DA),
    ['W' - TABLE_FIRST] = M3(DI, DA, DA),
    ['X' - TABLE_FIRST] = M4(DA, DI, DI, DA),
    ['Y' - TABLE_FIRST] = M4(DA, DI, DA, DA),
    ['Z' - TABLE_FIRST] = M4(DA, DA, DI, DI),
    ['[' - TABLE_FIRST] = M5(DI, DA, DI, DI, DI),          /* AS */
    ['\\' - TABLE_FIRST] = M5(DA, DI, DI, DA, DI),         /* DN */
    [']' - TABLE_FIRST] = M5(DA, DI, DA, DA, DI),          /* KN */
};

/* Characters above the ASCII range that v2.95 keys (CH, Ä, Å, É, Ö, Ü). */
static const struct {
    uint8_t character;
    uint8_t code;
} morse_extra[] = {
    {0x8A, M4(DA, DA, DA, DA)}, {0xC4, M4(DI, DA, DI, DA)}, {0xC5, M5(DI, DA, DA, DI, DA)},
    {0xC9, M5(DI, DI, DA, DI, DI)}, {0xD6, M4(DA, DA, DA, DI)}, {0xDC, M4(DI, DI, DA, DA)},
};

static uint8_t morse_code(uint8_t character)
{
    if (character >= TABLE_FIRST && character < TABLE_END) {
        return morse_ascii[character - TABLE_FIRST];
    }
    for (size_t i = 0; i < sizeof morse_extra / sizeof morse_extra[0]; ++i) {
        if (morse_extra[i].character == character) {
            return morse_extra[i].code;
        }
    }
    return 0;
}

/* Elements of a packed code as text; returns their number. */
static size_t code_text(uint8_t code, char out[WINKEYER_PATTERN_MAX])
{
    size_t n = 0;
    for (; code > 1u; code >>= 1) {
        out[n++] = (code & 1u) != 0 ? '-' : '.';
    }
    out[n] = '\0';
    return n;
}

size_t winkeyer_pattern(uint8_t character, char out[WINKEYER_PATTERN_MAX])
{
    return code_text(morse_code(character), out);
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

/* Deviation from v2.95, which only ever sent C0h/C4h/C6h and answered 15h with C0h:
 * the status byte carries the WAIT, BUSY, BREAKIN and XOFF bits of the WK2 status. BUSY
 * keeps the v2.95 timing (set at the first element, cleared once the buffer has drained). */
static uint8_t status_byte(const struct winkeyer *wk)
{
    uint8_t status = WINKEYER_STATUS_IDLE;

    if (wk->wait_seconds != 0) {
        status |= WINKEYER_STATUS_WAIT;
    }
    if (wk->busy_reported) {
        status |= STATUS_BUSY;
    }
    if (wk->paddle_lock) {
        status |= STATUS_BUSY | STATUS_BREAKIN;
    }
    if (wk->ring_count > WINKEYER_XOFF_LEVEL) {
        status |= WINKEYER_STATUS_XOFF;
    }
    return status;
}

/* Unsolicited status: sent whenever a bit changes. */
static void report_status(struct winkeyer *wk)
{
    const uint8_t status = status_byte(wk);

    if (status != wk->last_status) {
        wk->last_status = status;
        host_send_byte(wk, status);
    }
}

/* Idle status is owed once the buffer has drained and no 1Ah wait is running. */
static void report_idle_if_done(struct winkeyer *wk)
{
    if (wk->busy_reported && wk->ring_count == 0 && wk->wait_seconds == 0) {
        wk->busy_reported = false;
        report_status(wk);
    }
}

static void report_busy(struct winkeyer *wk)
{
    wk->busy_reported = true;
    report_status(wk);
}

/* ---- echo ----
 *
 * Deviation from v2.95, which echoed a letter as its last element started: as on a WinKeyer, a letter is echoed
 * once it has been sent (at the key-up of its last element), a space or "|" once its time is over. Spaces and "|"
 * are echoed as v2.95 does; the WK2 manual leaves word spaces out, but the WK3 manual dropped that exception. */

static void flush_echo(struct winkeyer *wk)
{
    if (wk->echo_in_ms != 0) {
        wk->echo_in_ms = 0;
        host_send_byte(wk, wk->echo_char);
    }
}

/* A host reads a byte with the top bit set as a status (11xxxxxx) or speed pot (10xxxxxx) byte, so the characters
 * above 7Fh that v2.95 keys (Ä, Ö, ...) are not echoed. Deviation from v2.95, which echoed them: Ä (C4h) read as busy. */
static bool echoable(uint8_t character)
{
    return (character & WINKEYER_SPEED_POT_BASE) == 0;
}

/* Echo `character` in `delay_ms`; 0 sends it now. */
static void schedule_echo(struct winkeyer *wk, uint8_t character, uint16_t delay_ms)
{
    flush_echo(wk);
    if (!echoable(character)) {
        return;
    }
    if (delay_ms == 0) {
        host_send_byte(wk, character);
        return;
    }
    wk->echo_char = character;
    wk->echo_in_ms = delay_ms;
}

static void send_key_event(struct winkeyer *wk, uint32_t timestamp, bool down, uint8_t dit_ms);
static unsigned current_wpm(const struct winkeyer *wk);
static void hold_ptt(struct winkeyer *wk, uint32_t until_ms, uint8_t dit);
static void print_text(const struct winkeyer *wk, bool always, const char *fmt, ...);

/* ---- 0Bh key immediate (tune) ----
 *
 * v2.95 ignored 0Bh. The key goes down at once and stays down until 0Bh 00h, a buffer clear, a paddle break-in, the
 * host closing or reopening the interface, the keyer or the call ending, or TUNE_MAX_MS. The radio site releases a key
 * that gets no new event for a second, so the key-down is repeated every TUNE_REFRESH_MS: when the control unit or
 * the link fails, the radio lets go by itself. Events are never stamped before one already sent (the key-up of an
 * element in progress is stamped ahead), so the radio plays them in order. The local sidetone (pitch not 0) sounds for
 * as long as the key is held. */

static uint32_t tune_stamp(const struct winkeyer *wk)
{
    return (int32_t)(wk->last_event_ms - wk->now_ms) > 0 ? wk->last_event_ms : wk->now_ms;
}

static uint8_t tune_dit(const struct winkeyer *wk)
{
    return winkeyer_dit_ms(current_wpm(wk));
}

static void tune_start(struct winkeyer *wk)
{
    const char *refused = NULL;

    if (wk->tune) {
        return;
    }
    if (!wk->config.control_panel) {
        refused = "not a control unit";
    } else if (!wk->config.keyer_enabled) {
        refused = "the keyer is off";
    } else if (wk->paddle_lock) {
        refused = "the paddle is in use";
    } else if (!wk->hal.call_active(wk->hal.ctx)) {
        refused = "no call to the radio";
    }
    if (refused != NULL) {
        print_text(wk, true, "winkeyer: tune refused, %s\n", refused);
        return;
    }
    wk->tune = true;
    wk->tune_refresh_ms = wk->now_ms + TUNE_REFRESH_MS;
    wk->tune_end_ms = wk->now_ms + TUNE_MAX_MS;
    wk->ptt_on = true;
    /* Deviation from v2.95: WinKeyer local sidetone is also gated by sidetone_on (OpenRRC option). */
    wk->tune_sidetone = wk->config.sidetone_hz != 0 && wk->config.sidetone_on;
    if (wk->tune_sidetone) {
        wk->hal.sidetone(wk->hal.ctx, wk->config.sidetone_hz, wk->config.sidetone_volume, (uint16_t)TUNE_MAX_MS);
    }
    send_key_event(wk, tune_stamp(wk), true, tune_dit(wk));
    print_text(wk, false, "winkeyer: tune on\n");
}

static void tune_stop(struct winkeyer *wk)
{
    if (!wk->tune) {
        return;
    }
    wk->tune = false;
    if (wk->tune_sidetone && wk->hal.sidetone_stop != NULL) {
        wk->hal.sidetone_stop(wk->hal.ctx);
    }
    wk->tune_sidetone = false;
    const uint32_t at = tune_stamp(wk);
    send_key_event(wk, at, false, tune_dit(wk));
    hold_ptt(wk, at, tune_dit(wk));
    print_text(wk, false, "winkeyer: tune off\n");
}

/* Every tick while tuning: repeat the key-down, or let go at the limit. */
static void tune_tick(struct winkeyer *wk)
{
    if ((int32_t)(wk->now_ms - wk->tune_end_ms) >= 0) {
        tune_stop(wk);
    } else if ((int32_t)(wk->now_ms - wk->tune_refresh_ms) >= 0) {
        wk->tune_refresh_ms = wk->now_ms + TUNE_REFRESH_MS;
        send_key_event(wk, tune_stamp(wk), true, tune_dit(wk));
    }
}

/* Clear buffer and paddle break-in abort the message: the rest of the character in progress (not echoed), a merge,
 * a running wait and a buffered speed (its 1Eh cancel was in the cleared buffer). The element on the air ends as
 * stamped: its key-up event has already gone to the radio. Deviation from v2.95, which kept the remaining elements
 * and keyed them in place of the next character queued, and kept the buffered speed. */
static void abort_sending(struct winkeyer *wk)
{
    tune_stop(wk);
    wk->elements = 0;
    wk->merge_pending = false;
    wk->echo_in_ms = 0;
    wk->wait_seconds = 0;
    wk->buffered_wpm = 0;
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
            break;
        }
        --wk->ring_count;
        head = ring_next(head);
        last = wk->ring[head];
        --n;
    } while (n != 0);
    wk->ring_head = head;
    report_status(wk);
    return last;
}

/* Insert `byte` at tail+1, shifting the queued bytes behind it up by one (into the free slot after the queue: the
 * caller checked that the ring is not full). Outside the queue the byte is only stored there. */
static void ring_insert(struct winkeyer *wk, uint8_t byte)
{
    const uint8_t position = ring_next(wk->ring_tail);
    const uint8_t offset = (uint8_t)((position - wk->ring_head) & RING_MASK);

    if (offset < wk->ring_count) {
        for (unsigned i = wk->ring_count; i > offset; --i) {
            wk->ring[(wk->ring_head + i) & RING_MASK] = wk->ring[(wk->ring_head + i - 1u) & RING_MASK];
        }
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
    report_status(wk);
    return true;
}

static void ring_clear(struct winkeyer *wk)
{
    wk->ring_head = 0;
    wk->ring_tail = 0;
    wk->ring_count = 0;
}

/* ---- host keying parameters ---- */

static void reset_keying(struct winkeyer *wk)
{
    memset(&wk->keying, 0, sizeof wk->keying);
    wk->keying.weight = WEIGHT_NONE;
}

static uint8_t clamp_u8(uint8_t value, uint8_t min, uint8_t max)
{
    return value < min ? min : (value > max ? max : value);
}

/* 0 is taken as "not set" for both: a host that leaves a field of the load defaults block at
 * zero gets neutral keying, not the extreme end of the range. */
static void set_weight(struct winkeyer *wk, uint8_t weight)
{
    wk->keying.weight = weight == 0 ? WEIGHT_NONE : clamp_u8(weight, WEIGHT_MIN, WEIGHT_MAX);
}

static void set_ratio(struct winkeyer *wk, uint8_t ratio)
{
    wk->keying.ratio = ratio == 0 ? 0 : clamp_u8(ratio, RATIO_MIN, RATIO_MAX);
}

static void set_farnsworth(struct winkeyer *wk, uint8_t wpm)
{
    wk->keying.farnsworth_wpm = wpm < FARNSWORTH_MIN_WPM ? 0 : wpm;
}

static void set_mode(struct winkeyer *wk, uint8_t mode)
{
    wk->echo = (mode & MODE_ECHO_BIT) != 0;
    wk->keying.contest_spacing = (mode & MODE_CONTEST_SPACING_BIT) != 0;
    print_text(wk, false, "winkeyer: echo %u, contest spacing %u\n", wk->echo ? 1u : 0u,
               wk->keying.contest_spacing ? 1u : 0u);
}

/* X1MODE: only the letterspace is used here. K1EL's manuals disagree on where a WK2 takes it: the WK2 v23 manual's
 * EEPROM map of the register and the WK3 manual's table for WK2 mode give bits 7..4; the WK2 v23 command table gives
 * bits 3..0, and its revision notes call the parameter a value 0..15. The upper nibble is read; no host program in
 * use is known to send a letterspace. */
static void set_x1mode(struct winkeyer *wk, uint8_t x1mode)
{
    wk->keying.letterspace = (uint8_t)(x1mode >> X1MODE_LETTERSPACE_SHIFT);
}

/* 0Fh: the 15 values in WK2 order. Sidetone, lead-in, pot range, paddle switchpoint and pin
 * configuration stay with the unit's own keyer settings and the radio site. The 15th value is ignored: the WK2 manual
 * calls it "don't care", and hosts fill it with anything (FFh would stretch every letter space by 30 %). Only a WK3
 * reads X1MODE there, and this engine reports a WK2; admin 00h 0Fh still loads X1MODE. */
static void load_defaults(struct winkeyer *wk)
{
    const uint8_t *value = &wk->cmd[1];

    set_mode(wk, value[0]);
    wk->host_wpm = value[1];
    set_weight(wk, value[3]);
    wk->keying.ptt_tail = value[5];
    wk->pot_min_wpm = value[6];
    wk->keying.first_ext_ms = value[8];
    wk->keying.key_comp_ms = value[9];
    set_farnsworth(wk, value[10]);
    set_ratio(wk, value[12]);
    wk->buffered_wpm = 0;
}

/* ---- host command parser ---- */

static void cmd_done(struct winkeyer *wk)
{
    wk->cmd_len = 0;
}

/* A buffered command goes into the ring whole or not at all. Otherwise a command cut short by a nearly full
 * ring would take the next text byte as its parameter. */
static void push_command_bytes(struct winkeyer *wk)
{
    if (wk->paddle_lock) {
        print_text(wk, false, "winkeyer: command %02xh blocked while the paddle is in use\n", (unsigned)wk->cmd[0]);
    } else if (wk->ring_count + wk->cmd_len > WINKEYER_BUFFER_SIZE) {
        print_text(wk, true, "winkeyer: buffer full, command %02xh dropped\n", (unsigned)wk->cmd[0]);
    } else {
        for (uint8_t i = 0; i < wk->cmd_len; ++i) {
            (void)ring_push(wk, wk->cmd[i]);
        }
    }
    cmd_done(wk);
}

static void handle_clear_buffer(struct winkeyer *wk);

/* Host close: the host's speed, pause and echo end with its session, so the unit's own speed source applies again.
 * Deviation from v2.95, which kept them (a fixed host speed outlived the program that set it). */
static void end_host_session(struct winkeyer *wk)
{
    tune_stop(wk);
    reset_keying(wk);
    wk->host_wpm = 0;
    wk->buffered_wpm = 0;
    wk->paused = false;
    wk->echo = false;
    wk->echo_in_ms = 0;
}

static uint8_t admin_length(uint8_t sub)
{
    switch (sub) {
    case ADMIN_CALIBRATE:
    case ADMIN_ECHO_TEST:
    case ADMIN_STANDALONE_MSG:
    case ADMIN_LOAD_X1MODE:
    case ADMIN_LOAD_X2MODE:
    case ADMIN_SIDETONE_VOLUME:
        return ADMIN_ONE_PARAM_LEN;
    case ADMIN_RTTY_MODE:
        return ADMIN_RTTY_LEN;
    default:
        return ADMIN_PLAIN_LEN;
    }
}

static void handle_admin(struct winkeyer *wk)
{
    static const uint8_t revision = WINKEYER_REVISION;
    static const uint8_t zero_reply[WINKEYER_GET_VALUES_LEN] = {0};

    if (wk->cmd_len < admin_length(wk->cmd[1])) {
        return;
    }
    switch (wk->cmd[1]) {
    case ADMIN_HOST_OPEN:
        tune_stop(wk);
        reset_keying(wk);
        host_send(wk, &revision, 1);
        break;
    case ADMIN_HOST_CLOSE:
        end_host_session(wk);
        break;
    case ADMIN_RESET:
        /* A WinKeyer restarts to its power-up state; here the session ends and the buffer is cleared (v2.95 did
         * nothing). */
        end_host_session(wk);
        handle_clear_buffer(wk);
        return;
    case ADMIN_ECHO_TEST:
        host_send_byte(wk, wk->cmd[2]);
        break;
    case ADMIN_PADDLE_A2D:
    case ADMIN_SPEED_A2D:
    case ADMIN_GET_CAL:
    case ADMIN_EXT_REPLY:
        host_send(wk, zero_reply, 1);
        break;
    case ADMIN_GET_VALUES:
        /* v2.95's 15 zero bytes, kept: a WK2 returns its 15 setup values, but WK3 dropped the command (it returns
         * 0), so no host program can rely on them. */
        host_send(wk, zero_reply, WINKEYER_GET_VALUES_LEN);
        break;
    case ADMIN_WK1_MODE:
    case ADMIN_WK2_MODE:
        wk->buffered_wpm = 0;
        break;
    case ADMIN_LOAD_X1MODE:
        set_x1mode(wk, wk->cmd[2]);
        break;
    case ADMIN_LOAD_EEPROM:
        wk->skip_bytes = LOAD_EEPROM_LEN;
        break;
    default:   /* calibrate, standalone message, WK3 registers, unknown: read, no effect. Dump EEPROM (0Ch) sends
                * nothing, as in v2.95: there is no WinKeyer EEPROM (standalone messages and settings) to dump. */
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
        --wk->ring_count;   /* at least one byte stays: no idle status is due */
        wk->ring_tail = (uint8_t)((wk->ring_tail - 1u) & RING_MASK);
        report_status(wk);
    }
    cmd_done(wk);
}

static void handle_clear_buffer(struct winkeyer *wk)
{
    ring_clear(wk);
    abort_sending(wk);
    wk->insert_mode = false;
    wk->paused = false;
    cmd_done(wk);
    report_idle_if_done(wk);
    report_status(wk);
}

/* Command with `len` bytes in total (command + parameters). */
static bool need_bytes(const struct winkeyer *wk, uint8_t len)
{
    return wk->cmd_len >= len;
}

/* Immediate commands with one parameter byte. */
static void handle_one_param(struct winkeyer *wk)
{
    const uint8_t value = wk->cmd[1];

    switch (wk->cmd[0]) {
    case CMD_SET_WPM:
        wk->host_wpm = value;
        wk->buffered_wpm = 0;
        break;
    case CMD_PAUSE:
        wk->paused = value != 0;
        break;
    case CMD_FIRST_EXTENSION:
        wk->keying.first_ext_ms = value;
        break;
    /* Weighting, Farnsworth, compensation, ratio and mode end a buffered speed change. */
    case CMD_WEIGHTING:
        set_weight(wk, value);
        wk->buffered_wpm = 0;
        break;
    case CMD_FARNSWORTH:
        set_farnsworth(wk, value);
        wk->buffered_wpm = 0;
        break;
    case CMD_KEY_COMP:
        wk->keying.key_comp_ms = value;
        wk->buffered_wpm = 0;
        break;
    case CMD_DIT_DAH_RATIO:
        set_ratio(wk, value);
        wk->buffered_wpm = 0;
        break;
    case CMD_SET_MODE:
        set_mode(wk, value);
        wk->buffered_wpm = 0;
        break;
    case CMD_KEY_IMMEDIATE:
        if (value != 0) {
            tune_start(wk);
        } else {
            tune_stop(wk);
        }
        break;
    default:   /* sidetone, pin config, HSCW, paddle switchpoint, soft paddle */
        break;
    }
    cmd_done(wk);
}

void winkeyer_rx_byte(struct winkeyer *wk, uint8_t byte)
{
    if (wk->skip_bytes != 0) {
        --wk->skip_bytes;
        return;
    }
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
    case CMD_SET_WPM:
    case CMD_WEIGHTING:
    case CMD_PAUSE:
    case CMD_PIN_CONFIG:
    case CMD_KEY_IMMEDIATE:
    case CMD_HSCW_SPEED:
    case CMD_FARNSWORTH:
    case CMD_SET_MODE:
    case CMD_FIRST_EXTENSION:
    case CMD_KEY_COMP:
    case CMD_PADDLE_SWITCHPOINT:
    case CMD_SOFT_PADDLE:
    case CMD_DIT_DAH_RATIO:
        if (need_bytes(wk, 2)) {
            handle_one_param(wk);
        }
        return;
    case CMD_PTT_TIMING:
        if (need_bytes(wk, PTT_TIMING_LEN)) {
            wk->keying.ptt_tail = wk->cmd[2];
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
    case CMD_LOAD_DEFAULTS:
        if (need_bytes(wk, LOAD_DEFAULTS_LEN)) {
            load_defaults(wk);
            cmd_done(wk);
        }
        return;
    case CMD_NOP:
        cmd_done(wk);
        return;
    case CMD_GET_STATUS:
        wk->last_status = status_byte(wk);
        host_send_byte(wk, wk->last_status);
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
        /* Deviation from v2.95, which queued (and keyed) text during a paddle break-in: as on a WinKeyer, only
         * immediate commands are taken while the paddle has the key. */
        if (wk->paddle_lock) {
            print_text(wk, false, "winkeyer: text %02x ignored while the paddle is in use\n", (unsigned)wk->cmd[0]);
        } else if (!ring_push(wk, wk->cmd[0]) && wk->echo && echoable(wk->cmd[0])) {
            host_send_byte(wk, wk->cmd[0]);   /* v2.95: a dropped letter is echoed at once */
        }
        cmd_done(wk);
        return;
    }
}

/* ---- keyer ---- */

static void send_key_event(struct winkeyer *wk, uint32_t timestamp, bool down, uint8_t dit_ms)
{
    struct winkeyer_key_event event;
    if ((int32_t)(timestamp - wk->last_event_ms) > 0) {
        wk->last_event_ms = timestamp;
    }
    ++wk->event_sequence;
    event.timestamp_ms = timestamp;
    event.key_down = down;
    event.key_param = wk->config.key_param;
    event.dit_ms = dit_ms;
    event.sequence = wk->event_sequence;
    wk->hal.key_event(wk->hal.ctx, &event);
}

/* Last element of the head character started (or it has none): drop it from the buffer, add `gap` ms of space and
 * echo it in `echo_ms`, when it has been sent. */
static void finish_character(struct winkeyer *wk, uint16_t gap, uint16_t echo_ms)
{
    print_text(wk, false, "\n");
    wk->merge_pending = false;
    wk->countdown_ms = (uint16_t)(wk->countdown_ms + gap);
    if (wk->echo) {
        schedule_echo(wk, wk->ring[wk->ring_head], echo_ms);
    }
    (void)ring_consume(wk, 1);
    if (wk->ring_count == 0) {
        wk->ring_head = 0;
        wk->ring_tail = 0;
    }
    if (wk->countdown_ms == 0) {
        report_idle_if_done(wk);   /* the tick only reports idle when a countdown ends */
    }
}

/* Not in a call: queued text is discarded at one byte per tick, as if sent. A character the call ended in the
 * middle of is abandoned. Deviation from v2.95, which never sent the idle status in this state: idle follows once
 * the buffer has drained, as after keyed text. */
static void drain_without_call(struct winkeyer *wk)
{
    const uint8_t head = wk->ring[wk->ring_head];
    uint8_t length = 1;

    wk->elements = 0;
    if (head >= CMD_PTT && head <= CMD_BUFFERED_NOP) {
        length = buffered_command_len[head - CMD_PTT];
    } else if (head >= FIRST_CHARACTER) {
        report_busy(wk);
    }
    if (wk->echo && head >= FIRST_CHARACTER) {
        schedule_echo(wk, head, 0);
    }
    (void)ring_consume(wk, length);
    report_idle_if_done(wk);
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

/* Deviation from v2.95, which keyed any speed: below 5 wpm, WinKeyer's lowest, the dit no longer fits the key
 * event's byte (v2.95 sent it truncated, so 4 wpm keyed at 27) and 0 wpm had no dit at all; such speeds key at 5. */
static unsigned current_wpm(const struct winkeyer *wk)
{
    unsigned wpm;

    if (wk->buffered_wpm != 0) {
        wpm = wk->buffered_wpm;
    } else if (wk->host_wpm != 0) {
        wpm = wk->host_wpm;
    } else {
        wpm = (uint8_t)wk->hal.speed_wpm(wk->hal.ctx);
    }
    return wpm < WPM_MIN ? WPM_MIN : wpm;
}

/* Durations for the next element, from the speed and the host's keying parameters. */
struct timing {
    uint8_t dit;          /* element dit, also the dit sent with the key events */
    uint16_t dah;
    int adjust;           /* weighting + compensation: added to each element, taken from the space after it */
    uint16_t letter_gap;  /* space after the last element of a character */
    uint16_t word_extra;  /* space a space character adds after the letter gap */
};

static void element_timing(const struct winkeyer *wk, struct timing *t)
{
    const struct winkeyer_keying *k = &wk->keying;
    const unsigned wpm = current_wpm(wk);
    const bool farnsworth = k->farnsworth_wpm > wpm;
    const uint8_t dit = winkeyer_dit_ms(farnsworth ? k->farnsworth_wpm : wpm);
    unsigned letter_gap;
    unsigned word_extra;

    if (k->ratio != 0) {
        t->dah = (uint16_t)((DITS_PER_DAH * dit * k->ratio) / RATIO_STANDARD);
    } else {
        t->dah = (uint16_t)(((unsigned)dit * wk->config.dah_ratio_x10) / 10u);
    }
    if (farnsworth) {
        const unsigned extra = FARNSWORTH_OVERALL_MS / wpm - FARNSWORTH_CHARACTER_MS / k->farnsworth_wpm;
        letter_gap = DITS_PER_LETTER_GAP * extra / FARNSWORTH_SHARES;
        word_extra = (k->contest_spacing ? CONTEST_DITS_PER_WORD_EXTRA : DITS_PER_WORD_EXTRA) * extra /
                     FARNSWORTH_SHARES;
    } else {
        /* Without a host ratio the letter gap is a dah long, as in v2.95 (3 dits at the default 3:1). */
        letter_gap = k->ratio != 0 ? DITS_PER_LETTER_GAP * dit : t->dah;
        /* Deviation from v2.95, whose space added a dah (6 dits per word space in all): a space
         * adds 4 dits (7 in all), 3 with contest spacing, as a WinKeyer does. */
        word_extra = (k->contest_spacing ? CONTEST_DITS_PER_WORD_EXTRA : DITS_PER_WORD_EXTRA) * dit;
    }
    /* The neutral values skip their division: the LPC2387 divides in software. */
    if (k->letterspace != 0) {
        letter_gap += letter_gap * LETTERSPACE_PERCENT_STEP * k->letterspace / 100u;
    }

    t->dit = dit;
    t->letter_gap = (uint16_t)letter_gap;
    t->word_extra = (uint16_t)word_extra;
    t->adjust = (int)k->key_comp_ms;
    if (k->weight != WEIGHT_NONE) {
        t->adjust += (int)dit * ((int)k->weight - (int)WEIGHT_NONE) / (int)WEIGHT_NONE;
    }
}

/* ---- PTT tail and first extension ----
 *
 * The first extension lengthens the first element sent after the transmitter has dropped, which a WinKeyer judges
 * by its PTT tail: PTT is held between the letters and words of a message, during space and "|" characters, and
 * falls once the tail delay (3 dits + tail setting * 10 ms) has passed after the last key-up, or after a trailing
 * space, with nothing being sent: nothing queued, or the queue stalled by a 1Ah wait or a 06h pause. Deviation from
 * the earlier rule here (the first element after any key-up longer than a letter gap plus the tail): a word space
 * inside a message no longer counts as a new transmission. */

static uint32_t tail_delay_ms(const struct winkeyer *wk, uint8_t dit)
{
    return (uint32_t)DITS_PER_TAIL * dit + (uint32_t)wk->keying.ptt_tail * MS_PER_TAIL_STEP;
}

/* The transmitter is (still) on until `until_ms`, then for the tail delay. */
static void hold_ptt(struct winkeyer *wk, uint32_t until_ms, uint8_t dit)
{
    wk->ptt_on = true;
    wk->ptt_drop_ms = until_ms + tail_delay_ms(wk, dit);
}

/* Every tick: the PTT falls once the tail delay is over with nothing being sent. */
static void ptt_tail_tick(struct winkeyer *wk)
{
    const bool stalled = wk->ring_count == 0 || wk->wait_seconds != 0 || wk->paused;

    if (wk->ptt_on && stalled && (int32_t)(wk->now_ms - wk->ptt_drop_ms) > 0) {
        wk->ptt_on = false;
    }
}

static void send_element(struct winkeyer *wk, const struct timing *t)
{
    const bool is_dah = (wk->elements & 1u) != 0;
    const uint16_t base = is_dah ? t->dah : t->dit;
    unsigned extension = 0;
    int on;
    int off;

    print_text(wk, false, "%c", is_dah ? '-' : '.');
    if (wk->first_element && wk->keying.first_ext_ms != 0 && !wk->ptt_on) {
        extension = wk->keying.first_ext_ms;   /* the first element only: the space after it is not shortened */
    }
    on = (int)base + t->adjust + (int)extension;
    wk->first_element = false;
    wk->elements >>= 1;

    /* Weighting and compensation move time from the space into the element; the element period stays. */
    off = (int)((wk->elements > 1u || wk->merge_pending) ? t->dit : t->letter_gap) - t->adjust;
    if (on < 1 && base != 0) {
        on = 1;
    }
    if (on < 0) {
        on = 0;
    }
    if (off < 0) {
        off = 0;
    }

    report_busy(wk);
    wk->countdown_ms = (uint16_t)(on + off);
    /* Deviation from v2.95: WinKeyer local sidetone is also gated by sidetone_on (OpenRRC option). */
    if (wk->config.sidetone_hz != 0 && wk->config.sidetone_on) {
        wk->hal.sidetone(wk->hal.ctx, wk->config.sidetone_hz, wk->config.sidetone_volume, (uint16_t)on);
    }
    send_key_event(wk, wk->now_ms, true, t->dit);
    send_key_event(wk, wk->now_ms + (uint32_t)on, false, t->dit);
    hold_ptt(wk, wk->now_ms + (uint32_t)on, t->dit);

    if (wk->elements <= 1u) {
        finish_character(wk, 0, (uint16_t)on);
    }
}

static void send_head_character(struct winkeyer *wk, uint8_t character)
{
    struct timing t;

    element_timing(wk, &t);
    if (wk->elements <= 1u) {
        char text[WINKEYER_PATTERN_MAX];

        if (character == ' ' || character == PAD_CHARACTER) {
            /* Deviation from v2.95, which gave "|" a full letter gap: half a dit of extra space. */
            const uint16_t gap = character == ' ' ? t.word_extra : (uint16_t)((t.dit + 1u) / 2u);

            if (wk->ptt_on) {
                hold_ptt(wk, wk->now_ms + gap, t.dit);
            }
            finish_character(wk, gap, gap);
            return;
        }
        wk->elements = morse_code(character);
        if (wk->config.debug) {
            (void)code_text(wk->elements, text);
            print_text(wk, false, "winkeyer: '%c' is %s\n", (char)character, text);
        }
        if (wk->elements <= 1u) {
            /* Deviation from v2.95, which added a letter gap: a byte without Morse takes no time. */
            finish_character(wk, 0, 0);
            return;
        }
        wk->first_element = true;
    }
    send_element(wk, &t);
}

void winkeyer_tick_ms(struct winkeyer *wk)
{
    if (!wk->config.control_panel || !wk->config.keyer_enabled) {
        tune_stop(wk);
        return;
    }

    const uint8_t wpm = (uint8_t)wk->hal.speed_wpm(wk->hal.ctx);
    if (wk->reported_wpm != wpm) {
        wk->reported_wpm = wpm;
        send_speed_pot(wk, wpm);
    }
    ++wk->now_ms;

    if (wk->echo_in_ms != 0 && --wk->echo_in_ms == 0) {
        host_send_byte(wk, wk->echo_char);   /* before any idle status this tick */
    }
    if (wk->tune) {
        if (!wk->hal.call_active(wk->hal.ctx)) {
            tune_stop(wk);
        } else {
            tune_tick(wk);
        }
        if (wk->tune) {
            hold_ptt(wk, wk->now_ms, tune_dit(wk));
            return;   /* sending waits while the key is held */
        }
    }
    ptt_tail_tick(wk);

    if (wk->countdown_ms != 0) {
        --wk->countdown_ms;
        if (wk->countdown_ms != 0) {
            return;
        }
        report_idle_if_done(wk);
    }
    if (wk->ring_count == 0) {
        wk->elements = 0;
        return;
    }
    if (wk->wait_seconds != 0) {
        return;
    }
    if (wk->paused && wk->elements <= 1u) {
        return;   /* 06h: the character in progress is finished, nothing new starts */
    }
    if (!wk->hal.call_active(wk->hal.ctx)) {
        drain_without_call(wk);
        return;
    }

    const uint8_t head = wk->ring[wk->ring_head];
    if (head < FIRST_CHARACTER) {
        run_buffered_command(wk, head);
        /* Deviation from v2.95, which only sent idle when a countdown ended: a message that ends with a buffered
         * command (PTT, speed, NOP...) left the host's status at busy. */
        report_idle_if_done(wk);
        return;
    }
    send_head_character(wk, head);
}

void winkeyer_tick_second(struct winkeyer *wk)
{
    if (wk->wait_seconds != 0) {
        --wk->wait_seconds;
        report_idle_if_done(wk);   /* a wait at the end of the message */
        report_status(wk);
    }
}

void winkeyer_paddle(struct winkeyer *wk, bool active)
{
    static const uint8_t released[2] = {WINKEYER_STATUS_BUSY, WINKEYER_STATUS_IDLE};

    /* The paddle keyer calls this at the start of every element it sends. Only the start of a break-in acts: v2.95
     * re-sent C6h on every element, and reset the command parser, so a paddled element that fell between a host
     * command and its parameter made the parameter a command (02h 0Fh became load defaults, taking 15 bytes). The
     * parser is left alone now: a buffered command completed during break-in is refused as it completes. */
    if (!wk->config.keyer_enabled || active == wk->paddle_lock) {
        return;
    }
    if (!active) {
        wk->paddle_lock = false;
        host_send(wk, released, sizeof released);
        wk->last_status = WINKEYER_STATUS_IDLE;
        report_status(wk);
        hold_ptt(wk, wk->now_ms, winkeyer_dit_ms(current_wpm(wk)));   /* the paddle had the transmitter on */
        return;
    }
    ring_clear(wk);
    abort_sending(wk);
    wk->busy_reported = false;
    wk->insert_mode = false;
    wk->paddle_lock = true;
    wk->last_status = WINKEYER_STATUS_BREAKIN_BUSY;
    host_send_byte(wk, WINKEYER_STATUS_BREAKIN_BUSY);
}

void winkeyer_init(struct winkeyer *wk, const struct winkeyer_config *config,
                   const struct winkeyer_hal *hal)
{
    memset(wk, 0, sizeof *wk);
    wk->config = *config;
    wk->hal = *hal;
    wk->last_status = WINKEYER_STATUS_IDLE;
    reset_keying(wk);
}
