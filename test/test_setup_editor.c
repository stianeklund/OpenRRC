/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console setup editor/viewer. */
#include "app/setup_editor.h"

#include <stdio.h>
#include <string.h>

#include "fw_webfile_vectors.h"
#include "test.h"

struct answer {
    const char *prefix;   /* start of the prompt line, label text */
    const char *keys;     /* typed after the prompt; the line ends with ESC when they run out */
    bool used;
};

struct session {
    char out[65536];
    size_t out_len;
    struct answer answers[16];
    size_t answer_count;
    size_t line_start;       /* start of the prompt the keyboard is answering */
    const char *active;      /* keys of that prompt, NULL: none */
    size_t reads;
};

static void sess_put(void *ctx, uint8_t c)
{
    struct session *s = ctx;
    if (s->out_len + 1 < sizeof s->out) {
        s->out[s->out_len++] = (char)c;
        s->out[s->out_len] = '\0';
    }
}

/* The keyboard answers the prompt that is on the screen: the first unused answer whose prefix matches. */
static int sess_get(void *ctx)
{
    struct session *s = ctx;
    s->reads++;
    size_t start = s->out_len;
    while (start > 0 && s->out[start - 1] != '\n') {
        --start;
    }
    if (start != s->line_start || s->active == NULL) {
        s->line_start = start;
        s->active = "";
        for (size_t i = 0; i < s->answer_count; ++i) {
            if (!s->answers[i].used && strncmp(s->out + start, s->answers[i].prefix, strlen(s->answers[i].prefix)) == 0) {
                s->answers[i].used = true;
                s->active = s->answers[i].keys;
                break;
            }
        }
    }
    if (*s->active == '\0') {
        return -1;
    }
    return (unsigned char)*s->active++;
}

static struct session sess;
static struct settings img;

static void fresh(void)
{
    memset(&sess, 0, sizeof sess);
    struct settings_default_params p = {.unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&img, &p);
    settings_seal(&img, true);
}

static void answer(const char *prefix, const char *keys)
{
    sess.answers[sess.answer_count].prefix = prefix;
    sess.answers[sess.answer_count].keys = keys;
    sess.answers[sess.answer_count].used = false;
    sess.answer_count++;
}

static void run(bool edit, bool unlocked)
{
    struct setup_editor_io io = {&sess, sess_put, sess_get};
    struct setup_editor_options opt = {edit, unlocked};
    setup_editor_run(&img, &opt, &io);
}

static void test_labels_fit_their_column(void)
{
    /* OpenRRC wording, not v2.95: every label fills the same 23-column field, so the values line up */
    size_t seen = 0;
    for (size_t i = 0; i < setup_editor_row_count(); ++i) {
        struct setup_editor_row_info info;
        if (!setup_editor_row_info(i, &info)) {
            continue;
        }
        CHECK_EQ_INT(23, (int)strlen(info.label));
        CHECK(info.label[0] != ' ' && info.label[22] != '\0');
        for (const char *c = info.label; *c != '\0'; ++c) {
            CHECK(*c >= 0x20 && *c < 0x7f);
        }
        /* the typed text always fits the image */
        CHECK(info.offset + info.max_chars + 1u <= SETTINGS_IMAGE_SIZE);
        ++seen;
    }
    /* the two Wi-Fi rows are built in a loop (no row label) */
    CHECK_EQ_INT(FW_WF_EDITOR_LABEL_COUNT, seen);
    struct setup_editor_row_info first;
    CHECK(setup_editor_row_info(0, &first));
    CHECK_EQ_STR("Serial number          ", first.label);
}

static void test_view_output(void)
{
    fresh();
    run(false, false);
    CHECK_EQ_INT(0, sess.reads);
    /* sections in page order, each preceded by its own line break (LF expanded to CR LF) */
    const char *at = sess.out;
    /* OpenRRC wording, not v2.95 */
    static const char *const sections[] = {
        "\n----- IDENTITY ----------", "\n----- NETWORK -----------", "\n----- RADIO -------------",
        "\n----- SERIAL ------------", "\n----- ADVANCED ----------", "\n----- DYNAMIC DNS -------",
        "\n----- KEYER -------------", "\n----- I/O ---------------", "\n----- PING WATCHDOG -----",
        "\n----- WI-FI -------------", "\n----- USB ---------------",
        "\n-------------------------\n"};
    CHECK_EQ_INT(FW_WF_EDITOR_SECTION_COUNT, sizeof sections / sizeof sections[0]);
    for (size_t i = 0; i < sizeof sections / sizeof sections[0]; ++i) {
        char want[80];
        size_t k = 0;
        for (const char *c = sections[i]; *c != '\0'; ++c) {
            if (*c == '\n') {
                want[k++] = '\r';
            }
            want[k++] = *c;
        }
        want[k] = '\0';
        const char *f = strstr(at, want);
        CHECK(f != NULL);
        if (f == NULL) {
            return;
        }
        at = f + k;
    }
    CHECK(strstr(sess.out, "\r\nSerial number           : 1\r\n") != NULL);
    CHECK(strstr(sess.out, "\r\nIP address              : 192.168.0.228\r\n") != NULL);
    CHECK(strstr(sess.out, "\r\nCOM0 baud rate          : ") != NULL);
    CHECK(strstr(sess.out, "\r\n1: Name (SSID)          : ") != NULL);
    CHECK(strstr(sess.out, "\r\n8: Password (PSK)       : ") != NULL);
    /* keyer and ping rows are only listed when enabled */
    CHECK(strstr(sess.out, "Speed WPM (0, 10-40)") == NULL);
    CHECK(strstr(sess.out, "Failures before reboot") == NULL);
    fresh();
    img.raw[0x246] = 1;
    img.raw[0x294] = 1;
    run(false, false);
    CHECK(strstr(sess.out, "Speed knob max (5-99)") != NULL);
    CHECK(strstr(sess.out, "Failures before reboot") != NULL);
    /* hex rows format in lower case */
    fresh();
    img.raw[0x281] = 0xff;
    img.raw[0x27f] = 0xab;
    run(false, false);
    CHECK(strstr(sess.out, "\r\nCOM1 terminator (hex)   : ff\r\n") != NULL);
    CHECK(strstr(sess.out, "\r\nCOM2 terminator (hex)   : ab\r\n") != NULL);
}

static void test_edit_number_and_string(void)
{
    fresh();
    img.raw[0x1fd] = 'A';
    img.raw[0x1fe] = 0;
    img.raw[0x1a] = 0;
    answer("Unit ID (banner", "Hello\r");    /* typed after the old text */
    answer("DHCP", "\b1\r");                  /* backspace removes the old digit */
    answer("Ethernet type", "123456");             /* only 2 characters fit */
    answer("IP address ", "\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b10.1.2.3\r");
    answer("COM1 terminator", "\b\b0d\r");
    answer("UDP command port", "\b\b\b\b\b70000\r");   /* 70000 wraps in 16 bits */
    run(true, false);
    CHECK_EQ_STR("AHello", (const char *)&img.raw[0x1fd]);
    CHECK_EQ_INT(1, img.raw[0x1a]);
    CHECK_EQ_INT(51, img.raw[0x1b]); /* shown "5", only one more character fits */
    CHECK_EQ_INT(10, img.raw[0x0e]);
    CHECK_EQ_INT(3, img.raw[0x11]);
    CHECK_EQ_INT(0x0d, img.raw[0x281]);
    CHECK_EQ_INT(70000 & 0xffff, img.raw[0x147] | (img.raw[0x148] << 8));
}

static void test_identity_gating(void)
{
    /* valid checksum and not unlocked: the serial row is shown but takes no key, the next prompt gets it */
    fresh();
    uint8_t serial[4];
    memcpy(serial, &img.raw[4], 4);
    answer("Serial number", "9999\r");
    answer("Unit ID", "X\r");
    run(true, false);
    CHECK(memcmp(serial, &img.raw[4], 4) == 0);
    CHECK_EQ_STR("X", (const char *)&img.raw[0x1fd]);
    CHECK_EQ_INT(0, sess.answers[0].used);

    /* unlocked: the serial can be typed; above 0x830 the MAC follows from it and stays read-only */
    fresh();
    img.raw[4] = img.raw[5] = img.raw[6] = img.raw[7] = 0;
    settings_seal(&img, true);
    answer("Serial number", "\b3000\r");
    answer("MAC address", "\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b11:22:33:44:55:66\r");
    run(true, true);
    CHECK_EQ_INT(3000, img.raw[4] | (img.raw[5] << 8) | (img.raw[6] << 16));
    CHECK_EQ_INT(0x00, img.raw[8]);
    CHECK_EQ_INT(0x1e, img.raw[9]);
    CHECK_EQ_INT(0xfd, img.raw[10]);
    uint32_t v = 3000u + 0x176a0u;
    CHECK_EQ_INT((v >> 16) & 0xff, img.raw[11]);
    CHECK_EQ_INT((v >> 8) & 0xff, img.raw[12]);
    CHECK_EQ_INT(v & 0xff, img.raw[13]);
    CHECK_EQ_INT(0, sess.answers[1].used);
}

static void test_mac_editable_only_for_old_serials(void)
{
    fresh();
    img.raw[4] = 0x00;   /* serial 0x100 <= 0x577: the MAC is typed by hand */
    img.raw[5] = 0x01;
    img.raw[6] = img.raw[7] = 0;
    memset(&img.raw[8], 0, 6);
    settings_seal(&img, true);
    img.raw[settings_off_mac_crc] ^= 0xff;   /* checksum bad: unlocked for editing */
    answer("MAC address", "\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b00:50:c2:aa:bb:cc\r");
    run(true, false);
    CHECK_EQ_INT(0x50, img.raw[9]);
    CHECK_EQ_INT(0xcc, img.raw[13]);

    /* an incomplete address changes nothing */
    fresh();
    img.raw[4] = 0x00;
    img.raw[5] = 0x01;
    img.raw[6] = img.raw[7] = 0;
    settings_seal(&img, true);
    img.raw[settings_off_mac_crc] ^= 0xff;
    uint8_t mac[6];
    memcpy(mac, &img.raw[8], 6);
    answer("MAC address", "\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b\b00:50:c2\r");
    run(true, false);
    CHECK(memcmp(mac, &img.raw[8], 6) == 0);
}

static void test_framing_is_asked_again(void)
{
    /* COM0 data bits must be 5..8, stop bits 1..2, parity 0..4: other answers are asked again */
    fresh();
    img.raw[0x13f] = 8;
    img.raw[0x140] = 1;
    img.raw[0x141] = 0;
    answer("COM0 data bits", "\b9\r");
    answer("COM0 data bits", "\b3\r");
    answer("COM0 data bits", "\b6\r");
    answer("COM0 stop bits", "\b3\r");
    answer("COM0 stop bits", "\b2\r");
    answer("COM0 parity", "\b5\r");
    answer("COM0 parity", "\b4\r");
    run(true, false);
    CHECK_EQ_INT(6, img.raw[0x13f]);
    CHECK_EQ_INT(2, img.raw[0x140]);
    CHECK_EQ_INT(4, img.raw[0x141]);
    CHECK(strstr(sess.out, "COM0 data bits (5-8)    : 9") != NULL);
    CHECK(strstr(sess.out, "COM0 data bits (5-8)    : 3") != NULL);
    CHECK(strstr(sess.out, "COM0 data bits (5-8)    : 8") != NULL);
    /* the parity hint is printed before every attempt */
    const char *hint = "\r\nCOM0 parity: 0 none, 1 odd, 2 even, 3 mark (1), 4 space (0)";
    const char *h1 = strstr(sess.out, hint);
    CHECK(h1 != NULL);
    CHECK(h1 != NULL && strstr(h1 + 1, hint) != NULL);
    /* view mode never asks again, whatever is stored */
    fresh();
    img.raw[0x13f] = 9;
    run(false, false);
    CHECK_EQ_INT(9, img.raw[0x13f]);
}

static void test_value_conversions(void)
{
    /* view mode writes the values back unchanged, except that the input gain is limited to 63 */
    fresh();
    img.raw[0x13b] = 200;
    struct settings before = img;
    run(false, false);
    CHECK_EQ_INT(0x3f, img.raw[0x13b]);
    before.raw[0x13b] = 0x3f;
    for (size_t i = 0; i < SETTINGS_IMAGE_SIZE; ++i) {
        if (i >= 0x156 && i < 0x1fa) {
            continue;   /* the DDNS servers are refreshed */
        }
        if (img.raw[i] != before.raw[i]) {
            fprintf(stderr, "byte %zx changed %02x -> %02x\n", i, before.raw[i], img.raw[i]);
        }
        CHECK_EQ_INT(before.raw[i], img.raw[i]);
    }
    /* typed numbers: atoi semantics, hex for the terminators, a negative number wraps */
    fresh();
    answer("Codec input gain", "\b\b99\r");
    answer("Audio quality", "\b\b-3\r");
    run(true, false);
    CHECK_EQ_INT(0x3f, img.raw[0x13b]);
    CHECK_EQ_INT(0xfd, img.raw[0x13c]);
}

static void test_ping_and_keyer_gate_on_the_typed_value(void)
{
    fresh();
    img.raw[0x246] = 0;
    answer("Keyer on (0-1)", "\b1\r");   /* the keyer rows appear because of the new value */
    run(true, false);
    CHECK_EQ_INT(1, img.raw[0x246]);
    CHECK(strstr(sess.out, "Speed WPM (0, 10-40)") != NULL);
}

static void test_text_fields_stay_inside_their_width(void)
{
    /* a field without a NUL in its width is cut at the width, never read or written beyond it */
    fresh();
    memset(&img.raw[0xb8], 'x', 0x21);
    img.raw[0xd9] = 'Z';   /* byte after the field */
    run(false, false);
    CHECK_EQ_INT('Z', img.raw[0xd9]);
    CHECK_EQ_INT(0, img.raw[0xb8 + 32]);
    /* typing is limited to the width as well */
    fresh();
    img.raw[0xd9] = 'Z';
    answer("SIP contact", "0123456789012345678901234567890123456789\r");
    run(true, false);
    CHECK_EQ_INT('Z', img.raw[0xd9]);
    CHECK_EQ_INT(32, strlen((const char *)&img.raw[0xb8]));
}

int main(void)
{
    RUN(test_labels_fit_their_column);
    RUN(test_view_output);
    RUN(test_edit_number_and_string);
    RUN(test_identity_gating);
    RUN(test_mac_editable_only_for_old_serials);
    RUN(test_framing_is_asked_again);
    RUN(test_value_conversions);
    RUN(test_ping_and_keyer_gate_on_the_typed_value);
    RUN(test_text_fields_stay_inside_their_width);
    return test_report("setup_editor");
}
