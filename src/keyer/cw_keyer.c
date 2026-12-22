/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cw_keyer.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <string.h>

enum {
    DIT_MS_NUMERATOR = 1200,
    WEIGHT_DIVISOR = 10,
    CHAR_SPACE_FIRST = 0x20,
    STRAIGHT_KEY_REQUEST = 4,          /* cp_contacts value for a straight key press */
    STRAIGHT_KEY_MAX_MS = 1000,
    PADDLE_DIT = 1,
    PADDLE_DAH = 2,
    SIDETONE_BURST_MS = 1000,          /* paddle sidetone is started long and cut at key-up */
    SIDETONE_RELEASE_BASE_MS = 5,
    TEXT_DASH_DITS = 3,
    TEXT_WORD_GAP_DITS = 6,
    ADC_FULL_SCALE = 0x3ff,
    SPEED_FIXED_MIN = 10,
    LOG_LINE_MAX = 96,
};

struct pattern_entry {
    uint8_t character;
    const char *elements;
};

/* Morse table (characters 0x20..0xff). */
static const struct pattern_entry patterns[] = {
    {0x21, "..--."},  {0x26, ".-..."},  {0x28, "-.--."},  {0x29, "-.--.-"}, {0x2b, ".-.-."},
    {0x2c, "--..--"}, {0x2d, "-....-"}, {0x2e, ".-.-.-"}, {0x2f, "-..-."},  {0x30, "-----"},
    {0x31, ".----"},  {0x32, "..---"},  {0x33, "...--"},  {0x34, "....-"},  {0x35, "....."},
    {0x36, "-...."},  {0x37, "--..."},  {0x38, "---.."},  {0x39, "----."},  {0x3a, "---..."},
    {0x3b, "-.-.-."}, {0x3d, "-...-"},  {0x3f, "..--.."}, {0x41, ".-"},     {0x42, "-..."},
    {0x43, "-.-."},   {0x44, "-.."},    {0x45, "."},      {0x46, "..-."},   {0x47, "--."},
    {0x48, "...."},   {0x49, ".."},     {0x4a, ".---"},   {0x4b, "-.-"},    {0x4c, ".-.."},
    {0x4d, "--"},     {0x4e, "-."},     {0x4f, "---"},    {0x50, ".--."},   {0x51, "--.-"},
    {0x52, ".-."},    {0x53, "..."},    {0x54, "-"},      {0x55, "..-"},    {0x56, "...-"},
    {0x57, ".--"},    {0x58, "-..-"},   {0x59, "-.--"},   {0x5a, "--.."},   {0x8a, "----"},
    {0xc4, ".-.-"},   {0xc5, ".--.-"},  {0xc9, "..-.."},  {0xd6, "---."},   {0xdc, "..--"},
};

const char *cw_keyer_pattern(uint8_t character)
{
    for (size_t i = 0; i < sizeof patterns / sizeof patterns[0]; ++i) {
        if (patterns[i].character == character) {
            return patterns[i].elements;
        }
    }
    return "";
}

uint8_t cw_keyer_dit_ms(unsigned wpm)
{
    if (wpm == 0) {
        return 0xffu;   /* a zero speed gives 0xff (the division result for a zero divisor, as a byte) */
    }
    return (uint8_t)((DIT_MS_NUMERATOR / wpm) & 0xffu);
}

void cwk_event_encode(const struct cwk_event *event, uint8_t out[CWK_EVENT_WIRE_LEN])
{
    out[0] = (uint8_t)(event->tick & 0xffu);
    out[1] = (uint8_t)((event->tick >> 8) & 0xffu);
    out[2] = (uint8_t)((event->tick >> 16) & 0xffu);
    out[3] = (uint8_t)((event->tick >> 24) & 0xffu);
    out[4] = event->key;
    out[5] = event->delay_ms;
    out[6] = event->dit_ms;
    out[7] = event->seq;
}

void cwk_event_decode(const uint8_t in[CWK_EVENT_WIRE_LEN], struct cwk_event *event)
{
    event->tick = (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
                  ((uint32_t)in[3] << 24);
    event->key = in[4];
    event->delay_ms = in[5];
    event->dit_ms = in[6];
    event->seq = in[7];
}

/* ---- logging ---- */

static void say(const struct cw_keyer *ck, unsigned level, const char *fmt, ...)
{
    if (ck->hal.log == NULL || ck->cfg.debug_level < level) {
        return;
    }
    char line[LOG_LINE_MAX];
    va_list args;
    va_start(args, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    ck->hal.log(ck->hal.ctx, LOG_TAG_MIN(LOG_KEYER, level), line);
}

/* ---- outputs ---- */

static void outputs_for_mode(const struct cw_keyer *ck, uint8_t mode, bool level)
{
    for (unsigned out = 0; out < CWK_OUTPUT_COUNT; ++out) {
        if (ck->cfg.out_mode[out] == mode && ck->hal.output_set != NULL) {
            ck->hal.output_set(ck->hal.ctx, out, level);
        }
    }
}

/* PTT side: lines in "Keyer-PTT" mode and, if enabled, the radio PTT. v2.95 rewrites the
 * lines every millisecond while events are queued; here the HAL is called on changes only,
 * except for the explicit "off" of a configuration change or purge (`force`). */
static void ptt_output(struct cw_keyer *ck, bool on, bool force)
{
    if (!force && ck->ptt_on == on) {
        return;
    }
    ck->ptt_on = on;
    outputs_for_mode(ck, CWK_OUT_KEYER_PTT, on);
    if (ck->cfg.ptt_as_ptt && ck->hal.keyer_ptt != NULL) {
        ck->hal.keyer_ptt(ck->hal.ctx, on);
    }
}

/* Key side. At a radio site that last received type 10 events the hold-off counter follows the
 * key: 0xff while down, `hold` (event bits 7..1) once up. */
static void key_output(struct cw_keyer *ck, bool down, uint8_t hold)
{
    if (!ck->cfg.control_panel && ck->event_flag) {
        ck->rx_hold = down ? 0xffu : hold;
    }
    outputs_for_mode(ck, CWK_OUT_KEYER, down);
}

/* ---- inputs ---- */

/* Bit 0 = dit contact, bit 1 = dah contact. `mode` 0 or 1 (sampled for a new element) turns a
 * squeeze into a dah; 2 (memory while sending) returns both. */
static uint8_t read_paddles(const struct cw_keyer *ck, unsigned mode)
{
    const bool reverse = ck->cfg.paddle_reverse;
    unsigned contacts = 0;
    if (ck->in.paddle_tip_closed) {
        contacts = reverse ? PADDLE_DAH : PADDLE_DIT;
    }
    if (ck->in.paddle_ring_closed) {
        contacts |= reverse ? PADDLE_DIT : PADDLE_DAH;
    }
    if (mode <= 1 && contacts == (PADDLE_DIT | PADDLE_DAH)) {
        return PADDLE_DAH;
    }
    return (uint8_t)contacts;
}

static bool straight_key(const struct cw_keyer *ck)
{
    return (ck->in.straight_key_closed && ck->cfg.in0_mode == CWK_IN0_STRAIGHT_KEY) ||
           ck->in.usb_dtr_cw;
}

/* ---- speed ---- */

unsigned cw_keyer_speed_wpm(const struct cw_keyer *ck)
{
    if (ck->cfg.control_panel && ck->in.k3_mini_strap) {
        return ck->remote_wpm;
    }
    if (ck->cfg.speed_wpm >= SPEED_FIXED_MIN) {
        return ck->cfg.speed_wpm;
    }
    const int span = (int)ck->cfg.speed_pot_max - (int)ck->cfg.speed_pot_min;
    const int drop = (span * (int)ck->in.speed_pot) / ADC_FULL_SCALE;
    return (unsigned)(((int)ck->cfg.speed_pot_max - drop) & 0xff);
}

static uint8_t current_dit_ms(const struct cw_keyer *ck)
{
    return cw_keyer_dit_ms(cw_keyer_speed_wpm(ck));
}

/* dit * weight / 10: dah length (weight 30) or character gap. Not truncated to a byte. At least 1 ms: the element counter
 * runs down to 0, so a weight of 0 would hold the key for 65 s. */
static uint16_t weighted_ms(uint8_t dit, uint8_t weight)
{
    const unsigned ms = ((unsigned)dit * weight) / WEIGHT_DIVISOR;

    return (uint16_t)(ms != 0 ? ms : 1u);
}

/* ---- configuration and simple accessors ---- */

void cw_keyer_init(struct cw_keyer *ck, const struct cw_keyer_config *cfg,
                        const struct cw_keyer_hal *hal)
{
    memset(ck, 0, sizeof *ck);
    ck->cfg = *cfg;
    ck->hal = *hal;
    ck->pattern_next = "";
}

void cw_keyer_set_config(struct cw_keyer *ck, const struct cw_keyer_config *cfg)
{
    key_output(ck, false, 0);
    ptt_output(ck, false, true);
    ck->cfg = *cfg;
    ck->event_count = 0;
    say(ck, 0, "keyer: enable %u, speed %u wpm, iambic %u", (unsigned)cfg->enable,
        (unsigned)cfg->speed_wpm, (unsigned)cfg->iambic);
}

void cw_keyer_abort(struct cw_keyer *ck)
{
    if (ck->cfg.control_panel)
        return;
    ck->ascii_count = 0;
    ck->event_count = 0;
    ck->done_pending = false;
    ck->key_down = false;
    ck->last_play_tick = 0;
    ck->resync_pending = true;
    ck->ptt_tail = 0;
    ck->ptt_on = false;
    key_output(ck, false, 0);
    ck->rx_hold = 0;
    outputs_for_mode(ck, CWK_OUT_KEYER_PTT, false);
}

void cw_keyer_set_remote_wpm(struct cw_keyer *ck, uint8_t wpm)
{
    ck->remote_wpm = wpm;
    say(ck, 0, "keyer: K3/mini speed %u wpm", (unsigned)wpm);
}

bool cw_keyer_enabled(const struct cw_keyer *ck)
{
    return ck->cfg.enable;
}

bool cw_keyer_rx_hold(const struct cw_keyer *ck)
{
    return ck->rx_hold != 0;
}

/* ---- event queue ---- */

static bool event_insert(struct cw_keyer *ck, const struct cwk_event *event)
{
    if (ck->event_count >= CWK_EVENT_QUEUE_MAX) {
        return false;
    }
    /* Ascending by tick; an event equal to queued ones goes behind them. */
    size_t pos = ck->event_count;
    for (size_t i = 0; i < ck->event_count; ++i) {
        if (ck->events[i].tick > event->tick) {
            pos = i;
            break;
        }
    }
    memmove(&ck->events[pos + 1], &ck->events[pos],
            (size_t)(ck->event_count - pos) * sizeof ck->events[0]);
    ck->events[pos] = *event;
    ++ck->event_count;
    return true;
}

static void event_pop(struct cw_keyer *ck)
{
    --ck->event_count;
    memmove(&ck->events[0], &ck->events[1], (size_t)ck->event_count * sizeof ck->events[0]);
}

bool cw_keyer_event_rx(struct cw_keyer *ck, const uint8_t *body, size_t len, bool type10)
{
    if (len < CWK_EVENT_WIRE_LEN) {
        return false;
    }
    struct cwk_event event;
    cwk_event_decode(body, &event);
    ck->event_flag = type10;
    return event_insert(ck, &event);
}

/* ---- radio site: acknowledgements and character queue ---- */

static void send_ack(struct cw_keyer *ck, enum cwk_ack_kind kind, uint8_t seq, uint8_t ch)
{
    const uint8_t msg[CWK_ACK_LEN] = {(uint8_t)kind, seq,
                                     (uint8_t)(CWK_ASCII_QUEUE_MAX - ck->ascii_count), ch};
    if (ck->hal.send_ack != NULL) {
        ck->hal.send_ack(ck->hal.ctx, msg, sizeof msg);
    }
    say(ck, 1, "keyer: ack type %u, seq %u, free %u, char %02x", (unsigned)kind,
        (unsigned)seq, (unsigned)msg[2], (unsigned)ch);
}

static void ascii_purge(struct cw_keyer *ck, uint8_t seq, uint8_t ch)
{
    ck->ascii_count = 0;
    ck->event_count = 0;
    ck->gen_tick = 0;
    ptt_output(ck, false, true);
    key_output(ck, false, 0);
    if (ck->done_pending) {
        ck->done_pending = false;
        send_ack(ck, CWK_ACK_DONE, ck->done_seq, ck->done_char);
    }
    send_ack(ck, CWK_ACK_PURGED, seq, ch);
    say(ck, 0, "keyer: text buffers cleared");
}

static bool ascii_seq_queued(const struct cw_keyer *ck, uint8_t seq)
{
    for (unsigned i = 0; i < ck->ascii_count; ++i) {
        if (ck->ascii[i].seq == seq) {
            return true;
        }
    }
    return false;
}

static void ascii_enqueue(struct cw_keyer *ck, const uint8_t *msg)
{
    const uint8_t subtype = msg[1];
    const uint8_t seq = msg[2];
    const uint8_t ch = msg[6];

    if (ck->ascii_count >= CWK_ASCII_QUEUE_MAX) {
        say(ck, 0, "keyer: text queue full");
        return;
    }
    if (ch < CHAR_SPACE_FIRST) {
        send_ack(ck, CWK_ACK_REJECTED, seq, ch);
        say(ck, 0, "keyer: control character %02xh ignored", (unsigned)ch);
        return;
    }
    if (ch != CHAR_SPACE_FIRST && cw_keyer_pattern(ch)[0] == '\0') {
        send_ack(ck, CWK_ACK_REJECTED, seq, ch);
        say(ck, 0, "keyer: no morse code for %02xh", (unsigned)ch);
        return;
    }
    if (ascii_seq_queued(ck, seq)) {
        send_ack(ck, CWK_ACK_REJECTED, seq, ch);
        say(ck, 0, "keyer: seq %u already queued, skipped", (unsigned)seq);
        return;
    }

    struct cwk_ascii_entry *entry = &ck->ascii[ck->ascii_count];
    entry->seq = seq;
    entry->character = ch;
    entry->word_end = subtype == CWK_ASCII_CHAR_WORD_END;
    ck->ascii_delay_ms = msg[4] != 0 ? msg[4] : 1;
    ck->ascii_weight = msg[3];
    ck->ascii_wpm = msg[5];
    ++ck->ascii_count;
    send_ack(ck, CWK_ACK_QUEUED, seq, ch);
    say(ck, 1, "keyer: queued %c, seq %u, index %u", (char)ch, (unsigned)seq,
        (unsigned)ck->ascii_count);
}

bool cw_keyer_ascii_rx(struct cw_keyer *ck, const uint8_t *msg, size_t len)
{
    if (ck->cfg.control_panel || len < CWK_ASCII_MSG_LEN) {
        return false;
    }
    ck->event_flag = false;
    switch (msg[1]) {
    case CWK_ASCII_PURGE:
        ascii_purge(ck, msg[2], msg[6]);
        break;
    case CWK_ASCII_CHAR:
    case CWK_ASCII_CHAR_WORD_END:
        ascii_enqueue(ck, msg);
        break;
    default:
        say(ck, 0, "keyer: unknown message subtype %u", (unsigned)msg[1]);
        break;
    }
    return true;
}

/* ---- radio site: character to timed events ---- */

static void generate_event(struct cw_keyer *ck, uint32_t tick, bool key_down, uint8_t dit)
{
    const struct cwk_event event = {
        .tick = tick,
        .key = key_down ? 1u : 0u,
        .delay_ms = ck->ascii_delay_ms,
        .dit_ms = dit,
        .seq = ck->gen_seq,
    };
    ++ck->gen_seq;
    (void)event_insert(ck, &event);
}

/* Turn the head character into key-down/key-up events on the generator clock, then pop it. The
 * event queue is empty on entry, so nothing is dropped (at most 13 events per character). */
static void ascii_generate_head(struct cw_keyer *ck)
{
    const struct cwk_ascii_entry head = ck->ascii[0];
    const uint8_t dit = cw_keyer_dit_ms(ck->ascii_wpm);

    if (head.character == CHAR_SPACE_FIRST) {
        say(ck, 1, "keyer: sending ' ' as a character gap");
    } else {
        const char *elements = cw_keyer_pattern(head.character);
        say(ck, 1, "keyer: sending %c as %s", (char)head.character, elements);
        for (const char *e = elements; *e != '\0'; ++e) {
            if (*e != '.' && *e != '-') {
                continue;   /* not reachable with the fixed table */
            }
            const uint32_t length = *e == '.' ? dit : weighted_ms(dit, ck->ascii_weight);
            generate_event(ck, ck->gen_tick, true, dit);
            ck->gen_tick += length;
            if (e[1] != '\0') {
                generate_event(ck, ck->gen_tick, false, dit);
                ck->gen_tick += dit;
            }
        }
    }

    /* Key up at the end of the last element, and a second key-up marker one character gap later
     * that keeps the queue non-empty until the gap has passed. The last character of a word
     * (subtype 7) uses a one dit gap, every other character a dah-length gap. */
    const uint32_t gap = head.word_end ? dit : weighted_ms(dit, ck->ascii_weight);
    generate_event(ck, ck->gen_tick, false, dit);
    ck->gen_tick += gap;
    generate_event(ck, ck->gen_tick, false, dit);

    ck->done_pending = true;
    ck->done_seq = head.seq;
    ck->done_char = head.character;
    --ck->ascii_count;
    memmove(&ck->ascii[0], &ck->ascii[1], (size_t)ck->ascii_count * sizeof ck->ascii[0]);
}

/* ---- radio site: replay ---- */

static void rs_tick(struct cw_keyer *ck)
{
    if (ck->ascii_count != 0 && ck->event_count == 0) {
        ascii_generate_head(ck);
    }
    if (ck->rx_hold != 0) {
        --ck->rx_hold;
    }

    ++ck->play_tick;
    if (ck->last_play_tick != 0 &&
        ck->play_tick - ck->last_play_tick > CWK_KEY_STUCK_TIMEOUT_MS) {
        ck->key_down = false;
        key_output(ck, false, 0);
        ck->last_play_tick = 0;
    }

    if (ck->event_count == 0) {
        ck->resync_pending = !ck->key_down;
        if (!ck->resync_pending || ck->ptt_tail == 0) {
            return;
        }
        --ck->ptt_tail;
        if (ck->ptt_tail == 0) {
            ptt_output(ck, false, false);
        }
        return;
    }

    ptt_output(ck, true, false);
    const struct cwk_event *head = &ck->events[0];
    ck->ptt_tail = (uint16_t)((unsigned)head->dit_ms * 3u + ck->cfg.ptt_tail_ms);

    if (ck->resync_pending) {
        ck->resync_pending = false;
        const bool aligned =
            (ck->play_tick - ck->last_play_tick <= (uint32_t)head->dit_ms * 5u) &&
            ck->play_tick <= head->tick &&
            head->tick <= ck->play_tick + (uint32_t)head->delay_ms * 2u;
        if (!aligned) {
            ck->play_tick = head->tick - head->delay_ms;
            ck->expected_seq = head->seq;
            say(ck, 2, "keyer: resync, tick %u, last %u, event %u, delay %u",
                (unsigned)ck->play_tick, (unsigned)ck->last_play_tick, (unsigned)head->tick,
                (unsigned)head->delay_ms);
        }
    }

    /* Deviation from v2.95, which waits for any tick with the PTT held: an event far ahead of the clock (the panel restarted
     * or switched keyers) aligns the clock again, as the first event after a pause does. */
    if (head->tick > ck->play_tick && head->tick - ck->play_tick > CWK_EVENT_AHEAD_MAX_MS) {
        ck->play_tick = head->tick - head->delay_ms;
        say(ck, 0, "keyer: event too far ahead, clock set to %u", (unsigned)ck->play_tick);
    }
    if (head->tick > ck->play_tick && head->delay_ms != 0) {
        return;   /* not due yet */
    }

    ck->last_play_tick = ck->play_tick;
    ck->key_down = (head->key & 1u) != 0;
    key_output(ck, ck->key_down, (uint8_t)(head->key >> 1));
    if (head->seq != ck->expected_seq) {
        say(ck, 0, "keyer: got seq %d, expected %d", (int)head->seq, (int)ck->expected_seq);
    }
    ck->expected_seq = (uint8_t)(head->seq + 1u);
    event_pop(ck);

    if (ck->done_pending && ck->event_count == 0) {
        ck->done_pending = false;
        send_ack(ck, CWK_ACK_DONE, ck->done_seq, ck->done_char);
    }
}

/* ---- control panel: key event out ---- */

static void cp_send_key_event(struct cw_keyer *ck)
{
    const struct cwk_event event = {
        .tick = ck->cp_tick,
        .key = ck->cp_key ? 1u : 0u,
        .delay_ms = ck->cp_key_param,
        .dit_ms = ck->cp_dit_ms,
        .seq = ck->cp_seq,
    };
    if (ck->hal.send_key_event != NULL) {
        ck->hal.send_key_event(ck->hal.ctx, &event);
    }
}

static void paddle_hook(const struct cw_keyer *ck, bool active)
{
    if (ck->hal.paddle_hook != NULL) {
        ck->hal.paddle_hook(ck->hal.ctx, active);
    }
}

/* ---- control panel: Morse text player ---- */

void cw_keyer_play_text(struct cw_keyer *ck, const char *text)
{
    ck->event_flag = false;
    strncpy(ck->text, text, CWK_TEXT_MAX);
    ck->text[CWK_TEXT_MAX] = '\0';
    ck->text_pos = 0;
    ck->pattern_next = "";
    ck->text_count = 0;
    ck->text_active = true;
    say(ck, 0, "keyer: morse text \"%s\"", ck->text);
}

bool cw_keyer_text_active(const struct cw_keyer *ck)
{
    return ck->text_active;
}

void cw_keyer_text_stop(struct cw_keyer *ck)
{
    ck->text_active = false;
}

static void text_tick(struct cw_keyer *ck)
{
    if (ck->text_count != 0) {
        --ck->text_count;
        return;
    }
    const uint8_t dit = current_dit_ms(ck);
    if (*ck->pattern_next != '\0') {
        const bool dot = *ck->pattern_next == '.';
        const uint16_t on_ms = dot ? dit : (uint16_t)(dit * TEXT_DASH_DITS);
        const uint8_t db = ck->cfg.audio_tone_db != 0 ? ck->cfg.audio_tone_db : ck->cfg.sidetone_db;
        ck->text_count = (uint16_t)(dit << (dot ? 1 : 2));
        if (ck->hal.sidetone_start != NULL) {
            ck->hal.sidetone_start(ck->hal.ctx, ck->cfg.sidetone_hz, db, on_ms);
        }
        ++ck->pattern_next;
        return;
    }
    const uint8_t ch = (uint8_t)ck->text[ck->text_pos];
    if (ch == 0) {
        ck->text_active = false;
        return;
    }
    ck->pattern_next = cw_keyer_pattern(ch);
    ck->text_count = (uint16_t)(*ck->pattern_next != '\0' ? dit << 1 : dit * TEXT_WORD_GAP_DITS);
    say(ck, 0, "keyer: '%c' is %s", (char)ch, ck->pattern_next);
    ++ck->text_pos;
}

/* ---- control panel: paddle keyer ---- */

static void cp_start_element(struct cw_keyer *ck)
{
    paddle_hook(ck, true);
    const uint8_t dit = current_dit_ms(ck);
    const bool is_straight_key = ck->cp_contacts == STRAIGHT_KEY_REQUEST;
    ck->cp_dit_ms = dit;
    if (is_straight_key) {
        ck->cp_count = STRAIGHT_KEY_MAX_MS;
    } else if (ck->cp_contacts == PADDLE_DAH) {
        ck->cp_count = weighted_ms(dit, ck->cfg.weight);
    } else {
        ck->cp_count = dit;
    }
    ck->cp_state = CWK_CP_ELEMENT;
    /* Deviation from v2.95, which plays local sidetone for both key input and paddle whenever sidetone_hz != 0. */
    const bool sidetone_on = ck->cfg.sidetone_hz != 0 &&
                             (is_straight_key ? ck->cfg.sidetone_key_input : ck->cfg.sidetone_paddle);
    ck->cp_sidetone_on = sidetone_on;
    if (sidetone_on && ck->hal.sidetone_start != NULL) {
        ck->hal.sidetone_start(ck->hal.ctx, ck->cfg.sidetone_hz, ck->cfg.sidetone_db,
                               SIDETONE_BURST_MS);
    }
    key_output(ck, true, 0);
    ck->cp_key = true;
    ++ck->cp_seq;
    cp_send_key_event(ck);
    ck->cp_opposite = (uint8_t)(ck->cp_contacts ^ 3u);
    ck->cp_contacts = 0;
}

static void cp_end_element(struct cw_keyer *ck)
{
    /* Deviation from v2.95: release only when this element started a local sidetone burst. */
    if (ck->cp_sidetone_on && ck->hal.sidetone_release != NULL) {
        ck->hal.sidetone_release(ck->hal.ctx,
                                 (uint16_t)(ck->cfg.lf_delay_ms + SIDETONE_RELEASE_BASE_MS));
    }
    ck->cp_sidetone_on = false;
    key_output(ck, false, 0);
    ++ck->cp_seq;
    ck->cp_key = false;
    cp_send_key_event(ck);
}

static void cp_idle(struct cw_keyer *ck)
{
    if (ck->cp_count != 0) {
        --ck->cp_count;
        if (ck->cp_count == 0) {
            paddle_hook(ck, false);
        }
    }
    if (straight_key(ck)) {
        ck->cp_contacts = STRAIGHT_KEY_REQUEST;
    } else if (ck->cp_contacts == 0) {
        ck->cp_contacts = read_paddles(ck, 1);
        if (ck->cp_contacts == 0) {
            ck->cp_key_param = (uint8_t)ck->cfg.key_delay_ms;
            return;
        }
    }
    cp_start_element(ck);
}

static void cp_element(struct cw_keyer *ck)
{
    if ((ck->cp_opposite & STRAIGHT_KEY_REQUEST) != 0) {
        if (ck->cp_count != 0) {
            --ck->cp_count;
        }
        if (straight_key(ck) && ck->cp_count != 0) {
            return;
        }
        /* The idle state counts this down and then ends the break-in (paddle hook off), as after a paddled element.
         * It was 0 here, so after a straight key or USB DTR element the hook stayed on: the WinKeyer engine kept
         * refusing host text and tune until the next paddled element. */
        ck->cp_count = (uint16_t)(ck->cp_dit_ms << 1);
        ck->cp_state = CWK_CP_IDLE;
    } else {
        if (ck->cfg.iambic >= CWK_IAMBIC_MODE_B) {
            ck->cp_contacts |= (uint8_t)(read_paddles(ck, 2) & ck->cp_opposite);
        }
        const uint16_t left = (uint16_t)(ck->cp_count - 1u);
        if (left != 0) {
            ck->cp_count = left;
            return;
        }
        ck->cp_count = (uint16_t)(ck->cp_dit_ms - 1);
        ck->cp_state = CWK_CP_GAP;
    }
    cp_end_element(ck);
}

static void cp_gap(struct cw_keyer *ck)
{
    if (ck->cfg.iambic >= CWK_IAMBIC_MODE_B) {
        ck->cp_contacts |= (uint8_t)(read_paddles(ck, 2) & ck->cp_opposite);
    }
    --ck->cp_count;
    if (ck->cp_count != 0) {
        return;
    }
    if (ck->cfg.iambic != CWK_IAMBIC_SQUEEZE) {
        ck->cp_contacts |= read_paddles(ck, 2);
    }
    ck->cp_state = CWK_CP_IDLE;
    if ((ck->cp_contacts & ck->cp_opposite) != 0) {
        ck->cp_contacts &= ck->cp_opposite;
    } else if (ck->cp_contacts == 0 && ck->cfg.iambic == CWK_IAMBIC_MODE_B_AUTO_SPACE) {
        ck->cp_state = CWK_CP_CHAR_SPACE;
    }
    ck->cp_count = (uint16_t)(ck->cp_dit_ms << 1);
}

static void cp_char_space(struct cw_keyer *ck)
{
    if (ck->cp_contacts == 0) {
        ck->cp_contacts = read_paddles(ck, 1);
    }
    --ck->cp_count;
    if (ck->cp_count == 0) {
        ck->cp_state = CWK_CP_IDLE;
        paddle_hook(ck, false);
    }
}

static void cp_tick(struct cw_keyer *ck)
{
    if (ck->text_active) {
        text_tick(ck);
        return;
    }
    if (!ck->cfg.enable) {
        return;
    }
    ++ck->cp_tick;
    switch (ck->cp_state) {
    case CWK_CP_IDLE:
        cp_idle(ck);
        break;
    case CWK_CP_ELEMENT:
        cp_element(ck);
        break;
    case CWK_CP_GAP:
        cp_gap(ck);
        break;
    case CWK_CP_CHAR_SPACE:
        cp_char_space(ck);
        break;
    default:
        break;
    }
    ck->key_active = ck->cp_state == CWK_CP_ELEMENT;
}

void cw_keyer_tick_1ms(struct cw_keyer *ck)
{
    if (ck->cfg.control_panel) {
        cp_tick(ck);
    } else {
        rs_tick(ck);
    }
}
