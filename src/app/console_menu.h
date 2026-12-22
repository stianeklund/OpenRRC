/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Table-driven debug console.
 *
 * The console is a two-level menu on the debug UART, Telnet and the USB HID terminal. Level 0 is the root; one key enters
 * one of twelve submenus. In a submenu each key runs one action. The same keys work everywhere: `q`, `x` or ESC go back,
 * `?` and Enter show the page again. An action answers in a line or two and the prompt follows ("openrrc/debug> "); the
 * page is not redrawn. OpenRRC layout (the console is internal, not an interface): plain ASCII, at most 64 columns, and
 * every toggle shows its current state on the page. Root key `k` is audio quality (v2.95: `q`, which now means back).
 *
 * This module owns the navigation, the echo, the pages and the prompt/line-editor flow. What an action does is a
 * callback (`enum console_action`); the state words on the pages come from another (`enum console_state`).
 *
 * Call console_menu_key() every 10 ms (scheduler slot 0) with the key read from the console input
 * or CONSOLE_NO_KEY. */
#ifndef RRC_APP_CONSOLE_MENU_H
#define RRC_APP_CONSOLE_MENU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    CONSOLE_NO_KEY = -1,
    CONSOLE_KEY_ESC = 0x1b,
    CONSOLE_KEY_BACKSPACE = 8,
    CONSOLE_KEY_ENTER = 0x0d,
    CONSOLE_MENU_COUNT = 13,
    CONSOLE_PROMPTS_MAX = 3,
    CONSOLE_LINE_MAX = 5,                /* longest prompt answer (the tone duration) */
    CONSOLE_LINE_BUFFER = CONSOLE_LINE_MAX + 1
};

enum console_menu_id {
    CONSOLE_MENU_ROOT = 0,
    CONSOLE_MENU_AUDIO = 1,
    CONSOLE_MENU_CODEC = 2,
    CONSOLE_MENU_DEBUG = 3,
    CONSOLE_MENU_FLASH = 4,
    CONSOLE_MENU_HWTEST = 5,
    CONSOLE_MENU_LED = 6,
    CONSOLE_MENU_POWER = 7,
    CONSOLE_MENU_RADIO = 8,
    CONSOLE_MENU_SIP = 9,
    CONSOLE_MENU_SYS = 10,
    CONSOLE_MENU_AUDIO_QUALITY = 11,
    CONSOLE_MENU_USB = 12
};

/* Everything a key can do. `key` is passed to the callback, so one action covers a key range
 * (for example the four codec registers, the seven LED patterns or the 26 baudot letters). */
enum console_action {
    CONSOLE_ACTION_NONE = 0,
    /* root */
    CONSOLE_ACTION_SYSTEM_REPORT,           /* 'v': the system report */
    CONSOLE_ACTION_MEMORY_REPORT,           /* sys '0': the memory map */
    CONSOLE_ACTION_HWTEST_ENTER,            /* leaving the root into hwtest: test flag on, LED patterns */
    CONSOLE_ACTION_HWTEST_LEAVE,            /* any exit from the menus clears the hardware-test flag */
    CONSOLE_ACTION_PROFILE_IS_FOREIGN,      /* entering sys: returns nonzero when a non-default profile is active */
    /* audio */
    CONSOLE_ACTION_AUDIO_IDLE, CONSOLE_ACTION_AUDIO_OPEN, CONSOLE_ACTION_AUDIO_BYPASS, CONSOLE_ACTION_AUDIO_RTP,
    CONSOLE_ACTION_AUDIO_TONE_1000_LOCAL, CONSOLE_ACTION_AUDIO_TONE_1000_REMOTE,
    CONSOLE_ACTION_AUDIO_TONE_LOCAL,        /* args: frequency, level (dB), time (ms); key '6' local / '7' remote */
    CONSOLE_ACTION_AUDIO_TONE_OFF, CONSOLE_ACTION_AUDIO_SHOW_LEVELS,
    CONSOLE_ACTION_AUDIO_RTP_STATS, CONSOLE_ACTION_AUDIO_RTP_STATS_RESET,
    CONSOLE_ACTION_AUDIO_SMOOTH_PLAYOUT, CONSOLE_ACTION_AUDIO_OPTIONS_SAVE, CONSOLE_ACTION_AUDIO_CONCEALMENT,
    CONSOLE_ACTION_AUDIO_ADAPTIVE_DELAY,
    /* codec */
    CONSOLE_ACTION_CODEC_INIT,
    CONSOLE_ACTION_CODEC_REGISTER,          /* key '1' write, '2' set bits, '3' clear bits, '4' read; args: reg, data (hex) */
    CONSOLE_ACTION_CODEC_I2S_ON, CONSOLE_ACTION_CODEC_I2S_OFF, CONSOLE_ACTION_CODEC_DAC_ADJUST,
    CONSOLE_ACTION_CODEC_PGA_ADJUST, CONSOLE_ACTION_CODEC_READ_ALL,
    /* debug */
    CONSOLE_ACTION_DEBUG_LEVEL_UP, CONSOLE_ACTION_DEBUG_LEVEL_DOWN,
    CONSOLE_ACTION_DEBUG_COM_TRACE,         /* key '0'..'3': toggle hex trace of COMx */
    CONSOLE_ACTION_DEBUG_COM_ASCII,         /* key '4'..'7': toggle ASCII trace of COM0..3 */
    CONSOLE_ACTION_DEBUG_DEBUG2, CONSOLE_ACTION_DEBUG_ICOM_MIC, CONSOLE_ACTION_DEBUG_MODE10,
    CONSOLE_ACTION_DEBUG_TIMESTAMP, CONSOLE_ACTION_DEBUG_WINKEYER, CONSOLE_ACTION_DEBUG_YAESU_RG_TEST,
    /* flash */
    CONSOLE_ACTION_FLASH_READ, CONSOLE_ACTION_FLASH_ID, CONSOLE_ACTION_FLASH_STATUS,
    CONSOLE_ACTION_FLASH_WRITE_STATUS, CONSOLE_ACTION_FLASH_ENABLE, CONSOLE_ACTION_FLASH_DISABLE,
    CONSOLE_ACTION_FLASH_ERASE_SECTOR, CONSOLE_ACTION_FLASH_ERASE_BLOCK, CONSOLE_ACTION_FLASH_ERASE_CHIP,

    CONSOLE_ACTION_FLASH_DELETE_PROFILES,
    /* hwtest */
    CONSOLE_ACTION_HWTEST_TOGGLE_PIN,       /* key '1'..'6': OUT-1, OUT-2, OUT-3, RTS-0, P3.26, P1.30 */
    CONSOLE_ACTION_HWTEST_READ_INPUTS, CONSOLE_ACTION_HWTEST_AUDIO_NORMAL, CONSOLE_ACTION_HWTEST_AUDIO_BYPASS,
    CONSOLE_ACTION_HWTEST_TONE_SPEAKER, CONSOLE_ACTION_HWTEST_FLASH_CHECK,
    CONSOLE_ACTION_HWTEST_COM_ECHO,         /* fallback: runs on every key and idle poll in this menu */
    /* led */
    CONSOLE_ACTION_LED_PATTERN,             /* key '0'..'6': off, on, slow, normal, fast, superfast, flash */
    /* power */
    CONSOLE_ACTION_POWER_SHOW,
    /* radio */
    CONSOLE_ACTION_RADIO_TOGGLE_PANEL, CONSOLE_ACTION_RADIO_TEST_KEYER_ASCII,
    CONSOLE_ACTION_RADIO_AUDIO_STREAM,      /* OpenRRC option: audio stream on/off (the s key saves it) */
    CONSOLE_ACTION_RADIO_LEAVE_ON,          /* OpenRRC option: leave the radio on when a call ends (s saves) */
    CONSOLE_ACTION_RADIO_SIDETONE_SOURCE,   /* OpenRRC option: key 'k' key input, 'p' paddle, 'w' WinKeyer (s saves) */
    /* radio, OpenRRC option of program mode 20: CAT filter and pass-through groups (radio/modes_d.h) */
    CONSOLE_ACTION_RADIO_TS590_PASS_SHOW,
    CONSOLE_ACTION_RADIO_TS590_PASS_TOGGLE, /* key 'a'..'g': bit 0..6 (g: the filter) */
    CONSOLE_ACTION_RADIO_TS590_PASS_ALL, CONSOLE_ACTION_RADIO_TS590_PASS_NONE, CONSOLE_ACTION_RADIO_TS590_PASS_SAVE,
    /* sip */
    CONSOLE_ACTION_SIP_INVITE, CONSOLE_ACTION_SIP_OK, CONSOLE_ACTION_SIP_BYE, CONSOLE_ACTION_SIP_REGISTER,
    CONSOLE_ACTION_SIP_INFO, CONSOLE_ACTION_SIP_NOTICE_POLL,   /* fallback */
    /* sys (the callbacks read their own arguments: they block on the console, with long
     * watchdog timeouts) */
    CONSOLE_ACTION_SYS_MARK, CONSOLE_ACTION_SYS_SETUP_EDIT, CONSOLE_ACTION_SYS_SETUP_VIEW,
    CONSOLE_ACTION_SYS_SETUP_CLEAR, CONSOLE_ACTION_SYS_SNTP, CONSOLE_ACTION_SYS_RTC,
    CONSOLE_ACTION_SYS_WDT_RESET, CONSOLE_ACTION_SYS_DNS_QUERY, CONSOLE_ACTION_SYS_NETWORK_INFO,
    CONSOLE_ACTION_SYS_STUN_TEST, CONSOLE_ACTION_SYS_UDP_SEND, CONSOLE_ACTION_SYS_UDP_RECEIVE,
    CONSOLE_ACTION_SYS_DEFAULTS_CONTROL, CONSOLE_ACTION_SYS_DEFAULTS_RADIO, CONSOLE_ACTION_SYS_PROFILE,
    CONSOLE_ACTION_SYS_COM1_RTSCTS,
    /* audio quality */
    CONSOLE_ACTION_AUDIO_QUALITY,           /* key '1'..'9','a'..'c' -> coding 0..11 */
    /* usb */
    CONSOLE_ACTION_USB_INSTALL_CALLBACKS, CONSOLE_ACTION_USB_LINE_STATUS_ON, CONSOLE_ACTION_USB_LINE_STATUS_OFF,
    CONSOLE_ACTION_USB_BAUDOT_ALL, CONSOLE_ACTION_USB_BAUDOT_CHAR,   /* key 'A'..'Z': baudot code key & 0x1f */
    CONSOLE_ACTION_COUNT
};

/* The live values a page shows. A page template holds 0x80 | slot where the value goes; the state hook writes it
 * (toggles as "on " / "off", so the columns stay put). */
enum console_state {
    CONSOLE_STATE_RULE = 0,                  /* handled here: a rule of 64 '-' */
    CONSOLE_STATE_FOOTER,                    /* handled here: the key help line */
    CONSOLE_STATE_BUILD, CONSOLE_STATE_ROLE, CONSOLE_STATE_UNIT,
    CONSOLE_STATE_DEBUG_LEVEL,
    CONSOLE_STATE_COM_TRACE0, CONSOLE_STATE_COM_TRACE1, CONSOLE_STATE_COM_TRACE2, CONSOLE_STATE_COM_TRACE3,
    CONSOLE_STATE_COM_ASCII0, CONSOLE_STATE_COM_ASCII1, CONSOLE_STATE_COM_ASCII2, CONSOLE_STATE_COM_ASCII3,
    CONSOLE_STATE_DEBUG2, CONSOLE_STATE_ICOM_MIC, CONSOLE_STATE_MODE10,   /* in the order of enum app_debug_flag */
    CONSOLE_STATE_TIMESTAMP, CONSOLE_STATE_WINKEYER,
    CONSOLE_STATE_AUDIO_MODE,                /* name of the path set from the console, "-" before the first */
    CONSOLE_STATE_LEVELS,
    CONSOLE_STATE_QUALITY,                   /* name of the coding in effect */
    CONSOLE_STATE_PANEL,
    CONSOLE_STATE_TS590_PASS0,               /* .. +5: groups a..f */
    CONSOLE_STATE_RTS_CTS = CONSOLE_STATE_TS590_PASS0 + 6,
    CONSOLE_STATE_PIN0,                      /* .. +5: hwtest outputs 1..6 */
    CONSOLE_STATE_CTRL_FILTER = CONSOLE_STATE_PIN0 + 6,   /* program mode 20 option: CAT filtered like mode 18 */
    CONSOLE_STATE_AUDIO_STREAM,              /* OpenRRC option: on = the RTP audio stream runs */
    CONSOLE_STATE_SMOOTH_PLAYOUT,
    CONSOLE_STATE_CONCEALMENT,
    CONSOLE_STATE_ADAPTIVE_DELAY,
    CONSOLE_STATE_SIDETONE_KEY_INPUT,        /* OpenRRC option: local sidetone for straight key / external keyer / USB DTR */
    CONSOLE_STATE_SIDETONE_PADDLE,           /* OpenRRC option: local sidetone for the built-in iambic paddle keyer */
    CONSOLE_STATE_SIDETONE_WINKEYER,         /* OpenRRC option: local sidetone for WinKeyer text and Tune */
    CONSOLE_STATE_LEAVE_ON,                  /* OpenRRC option: on = the end of a call leaves the radio on */
    CONSOLE_STATE_COUNT
};

/* Layout bytes of a page template: TAB pads to the second column, VT to the right part of a page title. */
enum { CONSOLE_PAGE_COL2 = 27, CONSOLE_PAGE_TITLE_RIGHT = 44 };

enum { CONSOLE_STATE_MAX = 34 };             /* longest state text with its NUL (a unit ID) */

struct console_prompt {
    const char *text;
    uint8_t max_len;           /* accepted characters, at most CONSOLE_LINE_MAX */
};

/* One key (or key range) of a menu. */
struct console_item {
    uint8_t key_lo, key_hi;
    int8_t enter;                      /* >= 0: switch to that menu (root only) */
    uint8_t action;                    /* enum console_action */
    uint8_t prompt_count;
    const struct console_prompt *prompts;
};

struct console_menu_def {
    const char *name;                  /* in the prompt: "openrrc/<name>> " (root: "openrrc> ") */
    const char *banner;                /* page template: printed on entry, Enter and '?' */
    const struct console_item *items;
    size_t item_count;
    uint8_t fallback;                  /* action for keys without an item and for idle polls, or NONE */
};

/* The built-in table (the keys of the v2.95 console, OpenRRC pages). */
const struct console_menu_def *console_menu_table(unsigned menu);

struct console_menu_hal {
    void *ctx;
    /* Print text; the platform expands LF to CR LF (see console_fmt.h). */
    void (*print)(void *ctx, const char *text);
    void (*echo_char)(void *ctx, uint8_t c);              /* line editor echo of one character */
    /* Run an action. `args` holds the answers of the prompts (empty strings if there are none).
     * The return value matters for CONSOLE_ACTION_PROFILE_IS_FOREIGN only. */
    int (*run)(void *ctx, enum console_action action, uint8_t key, const char args[][CONSOLE_LINE_BUFFER]);
    void (*flush_input)(void *ctx);                       /* may be NULL */
    int (*wait_key)(void *ctx);                           /* blocking key read; may be NULL */
    /* Writes the text of one enum console_state slot (at most CONSOLE_STATE_MAX with the NUL). May be NULL: "". */
    void (*state)(void *ctx, uint8_t slot, char *out);
};

struct console_menu {
    struct console_menu_hal hal;
    uint8_t state;                       /* current menu */
    /* prompt flow */
    const struct console_item *pending;  /* item whose prompts are being collected */
    uint8_t pending_key;
    uint8_t prompt_index;                /* prompt being answered */
    bool line_active;                    /* line editor open */
    bool prompt_shown;                   /* the prompt ends the output: a log line must start on a new line */
    uint8_t line_len;
    uint8_t line_max;
    char args[CONSOLE_PROMPTS_MAX][CONSOLE_LINE_BUFFER];
};

void console_menu_init(struct console_menu *m, const struct console_menu_hal *hal);

/* One poll step. Returns true if the key was consumed by the line editor. */
bool console_menu_key(struct console_menu *m, int key);

bool console_menu_line_active(const struct console_menu *m);

/* For text that arrives between keys (log lines): console_menu_prompt_shown() is true while the prompt ends the output
 * (the caller starts a new line first), and console_menu_prompt() prints the prompt again after the text. */
bool console_menu_prompt_shown(const struct console_menu *m);
void console_menu_prompt(struct console_menu *m);

#endif
