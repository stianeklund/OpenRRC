/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console navigation, prompts and pages. */
#include "app/console_menu.h"

#include <stdio.h>
#include <string.h>

#include "test.h"

/* ---- fake platform ---- */

struct call {
    enum console_action action;
    uint8_t key;
    char args[CONSOLE_PROMPTS_MAX][CONSOLE_LINE_BUFFER];
};

static struct console_menu menu;
static char out[4096];
static struct call calls[64];
static unsigned n_calls;
static bool foreign_profile;
static unsigned waits, flushes;
static char echoed[64];

static void h_print(void *c, const char *t) { (void)c; strncat(out, t, sizeof out - strlen(out) - 1); }
static void h_echo(void *c, uint8_t ch)
{
    (void)c;
    size_t n = strlen(echoed);
    if (n + 1 < sizeof echoed) {
        echoed[n] = (char)ch;
        echoed[n + 1] = '\0';
    }
}
static int h_run(void *c, enum console_action a, uint8_t key, const char args[][CONSOLE_LINE_BUFFER])
{
    (void)c;
    if (n_calls < sizeof calls / sizeof calls[0]) {
        calls[n_calls].action = a;
        calls[n_calls].key = key;
        for (unsigned i = 0; i < CONSOLE_PROMPTS_MAX; ++i)
            memcpy(calls[n_calls].args[i], args[i], CONSOLE_LINE_BUFFER);
        ++n_calls;
    }
    return a == CONSOLE_ACTION_PROFILE_IS_FOREIGN && foreign_profile ? 1 : 0;
}
static void h_flush(void *c) { (void)c; ++flushes; }
static int h_wait(void *c) { (void)c; ++waits; return 'k'; }
static bool wide_states;   /* the widest text each slot can have */
static void h_state(void *c, uint8_t slot, char *o)
{
    (void)c;
    if (slot == CONSOLE_STATE_BUILD || slot == CONSOLE_STATE_UNIT)
        strcpy(o, !wide_states ? "abc1234" : slot == CONSOLE_STATE_BUILD ? "abcdef1-dirty" : "0123456789abcdef");
    else if (slot == CONSOLE_STATE_ROLE)
        strcpy(o, "control");
    else if (slot == CONSOLE_STATE_DEBUG_LEVEL)
        strcpy(o, "2");
    else if (slot == CONSOLE_STATE_AUDIO_MODE)
        strcpy(o, "bypass");
    else if (slot == CONSOLE_STATE_QUALITY)
        strcpy(o, "24k lin16");
    else
        strcpy(o, slot == CONSOLE_STATE_COM_TRACE1 ? "on " : "off");
}

static void setup(void)
{
    struct console_menu_hal hal = {NULL, h_print, h_echo, h_run, h_flush, h_wait, h_state};
    console_menu_init(&menu, &hal);
    out[0] = '\0';
    echoed[0] = '\0';
    n_calls = 0;
    foreign_profile = false;
    waits = flushes = 0;
}

static void press(int key) { (void)console_menu_key(&menu, key); }
static void press_str(const char *s) { for (; *s != '\0'; ++s) press((unsigned char)*s); }

/* the calls minus the bookkeeping actions */
static unsigned count_action(enum console_action a)
{
    unsigned n = 0;
    for (unsigned i = 0; i < n_calls; ++i)
        n += calls[i].action == a;
    return n;
}


/* ---- tests ---- */

static void test_pages_are_plain_ascii_in_64_columns(void)
{
    wide_states = true;
    for (unsigned id = 0; id < CONSOLE_MENU_COUNT; ++id) {
        setup();
        menu.state = (uint8_t)id;
        press('?');
        CHECK(strncmp(out, "?\n", 2) == 0);
        const char *line = out + 2;
        unsigned rules = 0;
        for (const char *end; (end = strchr(line, '\n')) != NULL; line = end + 1) {
            CHECK(end - line <= 64);
            if (end - line > 64)
                fprintf(stderr, "menu %u: %.*s\n", id, (int)(end - line), line);
            CHECK(end == line || end[-1] != ' ');           /* no trailing blanks */
            rules += strncmp(line, "----------------------------------------------------------------\n", 65) == 0;
            for (const char *q = line; q < end; ++q)
                CHECK(*q >= 0x20 && *q < 0x7f);
        }
        CHECK_EQ_INT(2, rules);
        CHECK(strstr(line, "openrrc") == line);            /* the prompt ends the page */
    }
    wide_states = false;
    CHECK(console_menu_table(CONSOLE_MENU_COUNT) == NULL);
}

static void test_root_navigation(void)
{
    setup();
    press(' ');                                   /* Setup Manager wakes the console with a space */
    CHECK(strncmp(out, "\nOpenRRC abc1234  RRC-1258 MkII  control / abc1234\n----", 55) == 0);
    CHECK(strstr(out, "  s  sys                    a  audio\n") != NULL);
    CHECK(strstr(out, "k  audio quality\n") != NULL);
    CHECK(strstr(out, "\n link                      service\n") != NULL);              /* every TAB lands on column 27 */
    CHECK(strstr(out, "\n  r  radio                  f  flash\n                            h  hwtest\n") != NULL);
    CHECK(strstr(out, "\n q  back    ?  this page\nopenrrc> ") != NULL);
    CHECK(console_menu_prompt_shown(&menu));
    out[0] = '\0';
    press('z');                                   /* unknown key in the root: prompt only */
    CHECK_EQ_STR("z\nopenrrc> ", out);
    out[0] = '\0';
    press('a');
    CHECK_EQ_INT(CONSOLE_MENU_AUDIO, menu.state);
    CHECK(strncmp(out, "a\naudio ", 8) == 0);
    CHECK(strstr(out, "path bypass\n") != NULL);
    CHECK(strstr(out, "\n  3  rtp loopback           7  tone remote\n") != NULL);   /* TAB: second column at 27 */
    CHECK(strstr(out, "openrrc/audio> ") != NULL);
    out[0] = '\0';
    press('q');                                   /* back to the root: no page, the prompt says where */
    CHECK_EQ_INT(CONSOLE_MENU_ROOT, menu.state);
    CHECK_EQ_STR("q\nopenrrc> ", out);
    press('q');                                   /* q in the root stays there */
    CHECK_EQ_INT(CONSOLE_MENU_ROOT, menu.state);
    press('k');                                   /* audio quality */
    CHECK_EQ_INT(CONSOLE_MENU_AUDIO_QUALITY, menu.state);
    CHECK(strstr(out, "now 24k lin16\n") != NULL);
    press(CONSOLE_KEY_ESC);
    CHECK_EQ_INT(CONSOLE_MENU_ROOT, menu.state);
    press('x');
    CHECK_EQ_INT(CONSOLE_MENU_ROOT, menu.state);
    CHECK(flushes >= 4);
    /* v in the root: system report, then the prompt */
    out[0] = '\0';
    n_calls = 0;
    press('v');
    CHECK_EQ_STR("v\nopenrrc> ", out);
    CHECK_EQ_INT(CONSOLE_ACTION_SYSTEM_REPORT, calls[0].action);
}

static void test_menu_keys_answer_without_redrawing(void)
{
    setup();
    press('a');
    out[0] = '\0';
    n_calls = 0;
    press('8');
    CHECK_EQ_INT(1, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_TONE_OFF, calls[0].action);
    CHECK_EQ_INT('8', calls[0].key);
    CHECK_EQ_STR("8\nopenrrc/audio> ", out);                    /* echo, the action's answer, the prompt */
    out[0] = '\0';
    press('?');                                                  /* the page again */
    CHECK(strncmp(out, "?\naudio ", 8) == 0);
    CHECK_EQ_INT(1, n_calls);
    out[0] = '\0';
    press(CONSOLE_KEY_ENTER);                                    /* Enter too */
    CHECK(strncmp(out, "\naudio ", 7) == 0);
    out[0] = '\0';
    press('\n');                                                 /* the LF of CR LF does nothing */
    CHECK_EQ_STR("", out);
    press('q');

    /* key ranges deliver the key */
    press('l');
    n_calls = 0;
    press('3');
    CHECK_EQ_INT(CONSOLE_ACTION_LED_PATTERN, calls[0].action);
    CHECK_EQ_INT('3', calls[0].key);
    press('7');                                                  /* beyond the range */
    CHECK_EQ_INT(1, n_calls);
    press('q');
    press('k');                                                  /* root -> audio quality */
    press('c');
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_QUALITY, calls[n_calls - 1].action);
    CHECK_EQ_INT('c', calls[n_calls - 1].key);
    press('q');

    press('u');
    n_calls = 0;
    press('K');
    CHECK_EQ_INT(CONSOLE_ACTION_USB_BAUDOT_CHAR, calls[0].action);
    press('k');                                                  /* lower case is not a baudot letter */
    CHECK_EQ_INT(1, n_calls);
    press('a');
    CHECK_EQ_INT(CONSOLE_ACTION_USB_BAUDOT_ALL, calls[1].action);
    press('3');                                                  /* no action */
    CHECK_EQ_INT(2, n_calls);
}

static void test_tone_prompt_flow(void)
{
    setup();
    press('a');
    out[0] = '\0';
    press('7');
    CHECK_EQ_STR("7\n\nHz  : ", out);
    CHECK(console_menu_line_active(&menu));
    CHECK_EQ_INT(0, n_calls);
    press_str("100x");                                           /* echo through the callback */
    press(CONSOLE_KEY_BACKSPACE);
    press_str("0");
    press(CONSOLE_KEY_BACKSPACE);
    press_str("0");
    CHECK_EQ_STR("100x00", echoed);
    CHECK(strstr(out, "\b \b\b \b") != NULL);
    press('9');                                                  /* fifth character is beyond the 4 allowed */
    CHECK_EQ_STR("100x00", echoed);                              /* nothing more is echoed */
    press(CONSOLE_KEY_ENTER);
    CHECK(!console_menu_line_active(&menu));
    out[0] = '\0';
    press(CONSOLE_NO_KEY);                                       /* next poll opens the next prompt */
    CHECK_EQ_STR("dB  : ", out);
    press_str("12");
    press_str("3");                                              /* limited to 2 */
    press(CONSOLE_KEY_ENTER);
    out[0] = '\0';
    press(CONSOLE_NO_KEY);
    CHECK_EQ_STR("ms  : ", out);
    press_str("30000");
    press(CONSOLE_KEY_ENTER);
    out[0] = '\0';
    CHECK_EQ_INT(0, n_calls);
    press(CONSOLE_NO_KEY);                                       /* last poll runs the action, then the prompt */
    CHECK_EQ_INT(1, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_TONE_LOCAL, calls[0].action);
    CHECK_EQ_INT('7', calls[0].key);
    CHECK_EQ_STR("1000", calls[0].args[0]);
    CHECK_EQ_STR("12", calls[0].args[1]);
    CHECK_EQ_STR("30000", calls[0].args[2]);
    CHECK_EQ_STR("openrrc/audio> ", out);
}

static void test_prompt_continues_even_if_a_key_follows_at_once(void)
{
    setup();
    press('c');
    press('1');                                                  /* RegWrite: two prompts */
    CHECK(strstr(out, "\nreg [hex] : ") != NULL);
    press_str("1a");
    press(CONSOLE_KEY_ENTER);
    out[0] = '\0';
    press('5');                                                  /* typed on the next poll: goes into the second prompt */
    CHECK(strstr(out, "data [hex]: ") != NULL);
    CHECK(console_menu_line_active(&menu));
    press(CONSOLE_KEY_ENTER);
    press(CONSOLE_NO_KEY);
    CHECK_EQ_INT(CONSOLE_ACTION_CODEC_REGISTER, calls[n_calls - 1].action);
    CHECK_EQ_STR("1a", calls[n_calls - 1].args[0]);
    CHECK_EQ_STR("5", calls[n_calls - 1].args[1]);
}

static void test_sip_menu_and_fallbacks(void)
{
    setup();
    press('i');
    n_calls = 0;
    press(CONSOLE_NO_KEY);
    press(CONSOLE_NO_KEY);
    CHECK_EQ_INT(2, count_action(CONSOLE_ACTION_SIP_NOTICE_POLL));
    out[0] = '\0';
    press('1');
    CHECK_EQ_INT(CONSOLE_ACTION_SIP_INVITE, calls[n_calls - 1].action);
    CHECK_EQ_STR("1\nopenrrc/sip> ", out);
    out[0] = '\0';
    n_calls = 0;
    press('9');                                                  /* unknown: the poll runs, then the prompt */
    CHECK_EQ_INT(CONSOLE_ACTION_SIP_NOTICE_POLL, calls[0].action);
    CHECK_EQ_STR("9\nopenrrc/sip> ", out);
    press('q');
    n_calls = 0;
    press(CONSOLE_NO_KEY);
    CHECK_EQ_INT(0, n_calls);                                    /* the root has no idle work */
}

static void test_hwtest_flag_and_echo_poll(void)
{
    setup();
    press('h');
    CHECK_EQ_INT(CONSOLE_ACTION_HWTEST_ENTER, calls[0].action);
    n_calls = 0;
    press(CONSOLE_NO_KEY);
    CHECK_EQ_INT(CONSOLE_ACTION_HWTEST_COM_ECHO, calls[0].action);
    press('3');
    CHECK_EQ_INT(CONSOLE_ACTION_HWTEST_TOGGLE_PIN, calls[n_calls - 1].action);
    n_calls = 0;
    press('q');
    CHECK_EQ_INT(CONSOLE_ACTION_HWTEST_LEAVE, calls[0].action);
    CHECK_EQ_INT(CONSOLE_MENU_ROOT, menu.state);
    n_calls = 0;
    press('x');                                                  /* clears the flag from the root too */
    CHECK_EQ_INT(CONSOLE_ACTION_HWTEST_LEAVE, calls[0].action);
    n_calls = 0;
    press('v');
    CHECK_EQ_INT(0, count_action(CONSOLE_ACTION_HWTEST_LEAVE));
}

static void test_sys_warning_for_foreign_profile(void)
{
    setup();
    press('s');
    CHECK_EQ_INT(0, waits);
    CHECK(strstr(out, "note: a profile") == NULL);
    press('q');
    out[0] = '\0';
    foreign_profile = true;
    press('s');
    CHECK_EQ_INT(1, waits);
    CHECK(strstr(out, "note: a profile other than the default is active, press a key\n") != NULL);
    CHECK(strstr(out, "\nsys\n") != NULL);
    CHECK(strstr(out, "note: a profile") < strstr(out, "\nsys\n"));
    CHECK_EQ_INT(CONSOLE_MENU_SYS, menu.state);
    n_calls = 0;
    press('A');                                                  /* upper case aliases */
    CHECK_EQ_INT(CONSOLE_ACTION_SYS_UDP_SEND, calls[0].action);
    press('p');
    CHECK_EQ_INT(CONSOLE_ACTION_SYS_PROFILE, calls[1].action);
    press('0');
    CHECK_EQ_INT(CONSOLE_ACTION_MEMORY_REPORT, calls[2].action);
}

static void test_non_printable_keys_are_not_echoed(void)
{
    setup();
    press(0x01);
    CHECK_EQ_STR("", out);
    press(0x7f);
    CHECK_EQ_STR("", out);
}

static void test_audio_rtp_stats_keys(void)
{
    setup();
    press('a');
    n_calls = 0;
    press('r');
    CHECK_EQ_INT(1, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_RTP_STATS, calls[0].action);
    press('R');   /* either case shows the statistics: caps lock must not clear them */
    CHECK_EQ_INT(2, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_RTP_STATS, calls[1].action);
    press('c');
    CHECK_EQ_INT(3, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_RTP_STATS_RESET, calls[2].action);
    press('C');
    CHECK_EQ_INT(4, n_calls);
    CHECK_EQ_INT(CONSOLE_ACTION_AUDIO_RTP_STATS_RESET, calls[3].action);
}

int main(void)
{
    RUN(test_pages_are_plain_ascii_in_64_columns);
    RUN(test_root_navigation);
    RUN(test_menu_keys_answer_without_redrawing);
    RUN(test_tone_prompt_flow);
    RUN(test_prompt_continues_even_if_a_key_follows_at_once);
    RUN(test_sip_menu_and_fallbacks);
    RUN(test_hwtest_flag_and_echo_poll);
    RUN(test_sys_warning_for_foreign_profile);
    RUN(test_non_printable_keys_are_not_echoed);
    RUN(test_audio_rtp_stats_keys);
    return test_report("console_menu");
}
