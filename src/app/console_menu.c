/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Table-driven debug console (the keys follow v2.95; the pages are OpenRRC's own). */
#include "app/console_menu.h"

#include <string.h>

/* ---- prompts ---- */

static const struct console_prompt TONE_PROMPTS[] = {{"\nHz  : ", 4}, {"dB  : ", 2}, {"ms  : ", 5}};
static const struct console_prompt REG_PROMPTS[] = {{"\nreg [hex] : ", 3}, {"data [hex]: ", 3}};

/* ---- pages (OpenRRC layout: plain ASCII, at most 64 columns) ----
 * 0x80 | slot = enum console_state; TAB pads to CONSOLE_PAGE_COL2, VT to CONSOLE_PAGE_TITLE_RIGHT. */

_Static_assert(CONSOLE_STATE_AUDIO_MODE == 0x13 && CONSOLE_STATE_PANEL == 0x16 && CONSOLE_STATE_RTS_CTS == 0x1d &&
                   CONSOLE_STATE_CTRL_FILTER == 0x24 && CONSOLE_STATE_AUDIO_STREAM == 0x25 && CONSOLE_STATE_SMOOTH_PLAYOUT == 0x26 &&
                   CONSOLE_STATE_CONCEALMENT == 0x27 && CONSOLE_STATE_ADAPTIVE_DELAY == 0x28 &&
                   CONSOLE_STATE_SIDETONE_KEY_INPUT == 0x29 && CONSOLE_STATE_SIDETONE_PADDLE == 0x2a &&
                   CONSOLE_STATE_SIDETONE_WINKEYER == 0x2b && CONSOLE_STATE_LEAVE_ON == 0x2c,
               "page templates hold these slot numbers (generated layout)");

static const char PAGE_ROOT[] =
    "OpenRRC " "\x82" "  RRC-1258 MkII  " "\x83" " / " "\x84" "\n"
    "\x80" "\n"
    " system\taudio\n"
    "  s  sys\t a  audio\n"
    "  p  power\t c  codec\n"
    "  l  led\t k  audio quality\n"
    "  u  usb\n"
    "  v  report\n"
    " link\tservice\n"
    "  i  sip\t d  debug\n"
    "  r  radio\t f  flash\n"
    "\t h  hwtest\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_AUDIO[] =
    "audio\vpath " "\x93" "\n"
    "\x80" "\n"
    " path\ttest tone\n"
    "  0  idle\t 4  1000 Hz local\n"
    "  1  open\t 5  1000 Hz remote\n"
    "  2  bypass  in > out\t 6  tone local\n"
    "  3  rtp loopback\t 7  tone remote\n"
    "\t 8  tone off\n"
    "  g  levels  " "\x94" "\t r  rtp stats\n"
    "  p  smooth RTP  " "\xa6" "\t c  clear rtp stats\n"
    "  n  loss concealment " "\xa7" "\t s  save options\n"
    "  j  adaptive delay  " "\xa8" "\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_CODEC[] =
    "codec\n"
    "\x80" "\n"
    " setup\tregisters\n"
    "  0  init\t 1  write\n"
    "  5  i2s on\t 2  set bits\n"
    "  6  i2s off\t 3  clear bits\n"
    "  7  dac gain\t 4  read\n"
    "  8  input pga\t 9  read all\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_DEBUG[] =
    "debug\vlevel " "\x85" "\n"
    "\x80" "\n"
    " port debug\tport ascii\n"
    "  0  com0    " "\x86" "\t 4  com0    " "\x8a" "\n"
    "  1  com1    " "\x87" "\t 5  com1    " "\x8b" "\n"
    "  2  com2    " "\x88" "\t 6  com2    " "\x8c" "\n"
    "  3  com3    " "\x89" "\t 7  com3    " "\x8d" "\n"
    "\n"
    " other\n"
    "  8  debug2      " "\x8e" "\t m  mode 10      " "\x90" "\n"
    "  i  icom mic    " "\x8f" "\t t  timestamps   " "\x91" "\n"
    "  w  winkeyer    " "\x92" "\t y  yaesu rg test\n"
    "  + -  level\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_FLASH[] =
    "flash\vserial flash\n"
    "\x80" "\n"
    " read\twrite\n"
    "  0  dump\t 3  status 0\n"
    "  1  id\t 4  write enable\n"
    "  2  status\t 5  write disable\n"
    "\t 6  erase sector 0\n"
    "\t 8  erase block 0\n"
    "\t 9  erase chip\n"
    "\t p  delete profiles\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_HWTEST[] =
    "hwtest\vcom0 and com2 echo\n"
    "\x80" "\n"
    " outputs\tchecks\n"
    "  1  out 1     " "\x9e" "\t 7  read inputs\n"
    "  2  out 2     " "\x9f" "\t a  audio normal\n"
    "  3  out 3     " "\xa0" "\t b  audio bypass\n"
    "  4  rts 0     " "\xa1" "\t c  tone 1000 Hz\n"
    "  5  p3.26     " "\xa2" "\t f  flash id\n"
    "  6  p1.30     " "\xa3" "\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_LED[] =
    "led\vall leds\n"
    "\x80" "\n"
    "  0  off\t 3  normal       6  flash\n"
    "  1  on\t 4  fast\n"
    "  2  slow\t 5  superfast\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_POWER[] =
    "power\n"
    "\x80" "\n"
    "  1  supply and reference\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_RADIO[] =
    "radio\n"
    "\x80" "\n"
    " test\tmode 20 cat controller\n"
    "  1  panel/radio  " "\x96" "\t a  s-meter      " "\x97" "\n"
    "  2  keyer ascii\t b  rf gain      " "\x98" "\n"
    "  3  pass details\t c  status       " "\x99" "\n"
    "  4  audio stream " "\xa5" "\t d  read-only    " "\x9a" "\n"
    "  5  leave rig on " "\xac" "\t e  queries      " "\x9b" "\n"
    " sidetone\t f  errors       " "\x9c" "\n"
    "  k  key input    " "\xa9" "\t g  filter       " "\xa4" "\n"
    "  p  paddle       " "\xaa" "\t 9  all  0  none  s  save\n"
    "  w  winkeyer     " "\xab" "\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_SIP[] =
    "sip\n"
    "\x80" "\n"
    "  1  invite\t 4  register\n"
    "  2  ok\t 5  info\n"
    "  3  bye\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_SYS[] =
    "sys\n"
    "\x80" "\n"
    " settings\tnetwork\n"
    "  1  edit\t 7  dns query\n"
    "  2  view\t 8  network info\n"
    "  3  clear\t 9  stun test\n"
    "  c  defaults control\t a  udp send\n"
    "  d  defaults radio\t b  udp receive\n"
    "  p  profile\t 4  sntp\n"
    "  r  com1 rts/cts  " "\x9d" "\t 5  clock\n"
    "\n"
    " system\n"
    "  0  memory\t 6  watchdog reset\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_QUALITY[] =
    "audio quality\vnow " "\x95" "\n"
    "\x80" "\n"
    " 8 kHz\t12 kHz\n"
    "  1  g711\t 4  g711\n"
    "  2  lin12\t 5  lin12\n"
    "  3  lin16\t 6  lin16\n"
    " 16 kHz\t24 kHz\n"
    "  7  g711\t a  g711\n"
    "  8  lin12\t b  lin12\n"
    "  9  lin16\t c  lin16\n"
    "\x80" "\n"
    "\x81" "\n";

static const char PAGE_USB[] =
    "usb\n"
    "\x80" "\n"
    "  0  install callbacks\t 1  line status on\n"
    "  a  baudot 00-1f\t 2  line status off\n"
    "  A-Z  baudot letter\n"
    "\x80" "\n"
    "\x81" "\n";


/* ---- item tables ---- */

#define KEY(k, act, unused) {(uint8_t)(k), (uint8_t)(k), -1, (uint8_t)(act), 0, NULL}
#define RANGE(lo, hi, act, unused) {(uint8_t)(lo), (uint8_t)(hi), -1, (uint8_t)(act), 0, NULL}
#define ASK(k, act, prompts) {(uint8_t)(k), (uint8_t)(k), -1, (uint8_t)(act), \
                              (uint8_t)(sizeof(prompts) / sizeof((prompts)[0])), (prompts)}
#define ENTER(k, menu) {(uint8_t)(k), (uint8_t)(k), (menu), CONSOLE_ACTION_NONE, 0, NULL}
#define PAIR(k_lower, k_upper, act, banner) \
    KEY(k_lower, act, banner), KEY(k_upper, act, banner)

static const struct console_item ROOT_ITEMS[] = {
    ENTER('a', CONSOLE_MENU_AUDIO),   ENTER('c', CONSOLE_MENU_CODEC),   ENTER('d', CONSOLE_MENU_DEBUG),
    ENTER('f', CONSOLE_MENU_FLASH),   ENTER('h', CONSOLE_MENU_HWTEST),  ENTER('i', CONSOLE_MENU_SIP),
    ENTER('l', CONSOLE_MENU_LED),     ENTER('p', CONSOLE_MENU_POWER),   ENTER('k', CONSOLE_MENU_AUDIO_QUALITY),
    ENTER('r', CONSOLE_MENU_RADIO),   ENTER('s', CONSOLE_MENU_SYS),     ENTER('u', CONSOLE_MENU_USB),
    KEY('v', CONSOLE_ACTION_SYSTEM_REPORT, false),
};

static const struct console_item AUDIO_ITEMS[] = {
    KEY('0', CONSOLE_ACTION_AUDIO_IDLE, true),
    KEY('1', CONSOLE_ACTION_AUDIO_OPEN, true),
    KEY('2', CONSOLE_ACTION_AUDIO_BYPASS, true),
    KEY('3', CONSOLE_ACTION_AUDIO_RTP, true),
    KEY('4', CONSOLE_ACTION_AUDIO_TONE_1000_LOCAL, true),
    KEY('5', CONSOLE_ACTION_AUDIO_TONE_1000_REMOTE, true),
    ASK('6', CONSOLE_ACTION_AUDIO_TONE_LOCAL, TONE_PROMPTS),
    ASK('7', CONSOLE_ACTION_AUDIO_TONE_LOCAL, TONE_PROMPTS),
    KEY('8', CONSOLE_ACTION_AUDIO_TONE_OFF, true),
    KEY('g', CONSOLE_ACTION_AUDIO_SHOW_LEVELS, true),
    PAIR('r', 'R', CONSOLE_ACTION_AUDIO_RTP_STATS, true),
    PAIR('c', 'C', CONSOLE_ACTION_AUDIO_RTP_STATS_RESET, true),
    KEY('p', CONSOLE_ACTION_AUDIO_SMOOTH_PLAYOUT, false),
    KEY('n', CONSOLE_ACTION_AUDIO_CONCEALMENT, false),
    KEY('j', CONSOLE_ACTION_AUDIO_ADAPTIVE_DELAY, false),
    KEY('s', CONSOLE_ACTION_AUDIO_OPTIONS_SAVE, false),
};

static const struct console_item CODEC_ITEMS[] = {
    KEY('0', CONSOLE_ACTION_CODEC_INIT, true),
    ASK('1', CONSOLE_ACTION_CODEC_REGISTER, REG_PROMPTS),
    ASK('2', CONSOLE_ACTION_CODEC_REGISTER, REG_PROMPTS),
    ASK('3', CONSOLE_ACTION_CODEC_REGISTER, REG_PROMPTS),
    ASK('4', CONSOLE_ACTION_CODEC_REGISTER, REG_PROMPTS),
    KEY('5', CONSOLE_ACTION_CODEC_I2S_ON, true),
    KEY('6', CONSOLE_ACTION_CODEC_I2S_OFF, true),
    KEY('7', CONSOLE_ACTION_CODEC_DAC_ADJUST, true),
    KEY('8', CONSOLE_ACTION_CODEC_PGA_ADJUST, true),
    KEY('9', CONSOLE_ACTION_CODEC_READ_ALL, true),
};

static const struct console_item DEBUG_ITEMS[] = {
    KEY('+', CONSOLE_ACTION_DEBUG_LEVEL_UP, true),
    KEY('-', CONSOLE_ACTION_DEBUG_LEVEL_DOWN, true),
    RANGE('0', '3', CONSOLE_ACTION_DEBUG_COM_TRACE, true),
    RANGE('4', '7', CONSOLE_ACTION_DEBUG_COM_ASCII, true),
    KEY('8', CONSOLE_ACTION_DEBUG_DEBUG2, true),
    KEY('i', CONSOLE_ACTION_DEBUG_ICOM_MIC, true),
    KEY('m', CONSOLE_ACTION_DEBUG_MODE10, true),
    KEY('t', CONSOLE_ACTION_DEBUG_TIMESTAMP, true),
    KEY('w', CONSOLE_ACTION_DEBUG_WINKEYER, true),
    KEY('y', CONSOLE_ACTION_DEBUG_YAESU_RG_TEST, true),
};

static const struct console_item FLASH_ITEMS[] = {
    KEY('0', CONSOLE_ACTION_FLASH_READ, true),
    KEY('1', CONSOLE_ACTION_FLASH_ID, true),
    KEY('2', CONSOLE_ACTION_FLASH_STATUS, true),
    KEY('3', CONSOLE_ACTION_FLASH_WRITE_STATUS, true),
    KEY('4', CONSOLE_ACTION_FLASH_ENABLE, true),
    KEY('5', CONSOLE_ACTION_FLASH_DISABLE, true),
    KEY('6', CONSOLE_ACTION_FLASH_ERASE_SECTOR, true),
    KEY('8', CONSOLE_ACTION_FLASH_ERASE_BLOCK, true),
    KEY('9', CONSOLE_ACTION_FLASH_ERASE_CHIP, true),
    KEY('p', CONSOLE_ACTION_FLASH_DELETE_PROFILES, true),
};

static const struct console_item HWTEST_ITEMS[] = {
    KEY('0', CONSOLE_ACTION_NONE, true),
    RANGE('1', '6', CONSOLE_ACTION_HWTEST_TOGGLE_PIN, true),
    KEY('7', CONSOLE_ACTION_HWTEST_READ_INPUTS, true),
    KEY('a', CONSOLE_ACTION_HWTEST_AUDIO_NORMAL, true),
    KEY('b', CONSOLE_ACTION_HWTEST_AUDIO_BYPASS, true),
    KEY('c', CONSOLE_ACTION_HWTEST_TONE_SPEAKER, true),
    KEY('f', CONSOLE_ACTION_HWTEST_FLASH_CHECK, true),
};

static const struct console_item LED_ITEMS[] = {RANGE('0', '6', CONSOLE_ACTION_LED_PATTERN, true)};
static const struct console_item POWER_ITEMS[] = {KEY('1', CONSOLE_ACTION_POWER_SHOW, true)};
static const struct console_item RADIO_ITEMS[] = {
    KEY('1', CONSOLE_ACTION_RADIO_TOGGLE_PANEL, true),
    KEY('2', CONSOLE_ACTION_RADIO_TEST_KEYER_ASCII, true),
    KEY('3', CONSOLE_ACTION_RADIO_TS590_PASS_SHOW, false),
    KEY('4', CONSOLE_ACTION_RADIO_AUDIO_STREAM, false),
    KEY('5', CONSOLE_ACTION_RADIO_LEAVE_ON, false),
    KEY('k', CONSOLE_ACTION_RADIO_SIDETONE_SOURCE, false),
    KEY('p', CONSOLE_ACTION_RADIO_SIDETONE_SOURCE, false),
    KEY('w', CONSOLE_ACTION_RADIO_SIDETONE_SOURCE, false),
    RANGE('a', 'g', CONSOLE_ACTION_RADIO_TS590_PASS_TOGGLE, false),
    KEY('9', CONSOLE_ACTION_RADIO_TS590_PASS_ALL, false),
    KEY('0', CONSOLE_ACTION_RADIO_TS590_PASS_NONE, false),
    KEY('s', CONSOLE_ACTION_RADIO_TS590_PASS_SAVE, false),
};

static const struct console_item SIP_ITEMS[] = {
    KEY('1', CONSOLE_ACTION_SIP_INVITE, false),
    KEY('2', CONSOLE_ACTION_SIP_OK, false),
    KEY('3', CONSOLE_ACTION_SIP_BYE, false),
    KEY('4', CONSOLE_ACTION_SIP_REGISTER, false),
    KEY('5', CONSOLE_ACTION_SIP_INFO, false),
};

static const struct console_item SYS_ITEMS[] = {
    KEY('&', CONSOLE_ACTION_SYS_MARK, true),
    KEY('0', CONSOLE_ACTION_MEMORY_REPORT, true),
    KEY('1', CONSOLE_ACTION_SYS_SETUP_EDIT, true),
    KEY('2', CONSOLE_ACTION_SYS_SETUP_VIEW, true),
    KEY('3', CONSOLE_ACTION_SYS_SETUP_CLEAR, true),
    KEY('4', CONSOLE_ACTION_SYS_SNTP, true),
    KEY('5', CONSOLE_ACTION_SYS_RTC, true),
    KEY('6', CONSOLE_ACTION_SYS_WDT_RESET, true),
    KEY('7', CONSOLE_ACTION_SYS_DNS_QUERY, true),
    KEY('8', CONSOLE_ACTION_SYS_NETWORK_INFO, true),
    KEY('9', CONSOLE_ACTION_SYS_STUN_TEST, true),
    PAIR('a', 'A', CONSOLE_ACTION_SYS_UDP_SEND, true),
    PAIR('b', 'B', CONSOLE_ACTION_SYS_UDP_RECEIVE, true),
    PAIR('c', 'C', CONSOLE_ACTION_SYS_DEFAULTS_CONTROL, true),
    PAIR('d', 'D', CONSOLE_ACTION_SYS_DEFAULTS_RADIO, true),
    PAIR('p', 'P', CONSOLE_ACTION_SYS_PROFILE, true),
    PAIR('r', 'R', CONSOLE_ACTION_SYS_COM1_RTSCTS, true),
};

static const struct console_item AUDIO_QUALITY_ITEMS[] = {
    RANGE('1', '9', CONSOLE_ACTION_AUDIO_QUALITY, true),
    RANGE('a', 'c', CONSOLE_ACTION_AUDIO_QUALITY, true),
};

static const struct console_item USB_ITEMS[] = {
    KEY('0', CONSOLE_ACTION_USB_INSTALL_CALLBACKS, true),
    KEY('1', CONSOLE_ACTION_USB_LINE_STATUS_ON, true),
    KEY('2', CONSOLE_ACTION_USB_LINE_STATUS_OFF, true),
    KEY('3', CONSOLE_ACTION_NONE, true),
    KEY('a', CONSOLE_ACTION_USB_BAUDOT_ALL, true),
    RANGE('A', 'Z', CONSOLE_ACTION_USB_BAUDOT_CHAR, true),
};

#define MENU(name, page, items, fallback) {(name), (page), (items), sizeof(items) / sizeof((items)[0]), (fallback)}

static const struct console_menu_def MENUS[CONSOLE_MENU_COUNT] = {
    MENU(NULL, PAGE_ROOT, ROOT_ITEMS, CONSOLE_ACTION_NONE),
    MENU("audio", PAGE_AUDIO, AUDIO_ITEMS, CONSOLE_ACTION_NONE),
    MENU("codec", PAGE_CODEC, CODEC_ITEMS, CONSOLE_ACTION_NONE),
    MENU("debug", PAGE_DEBUG, DEBUG_ITEMS, CONSOLE_ACTION_NONE),
    MENU("flash", PAGE_FLASH, FLASH_ITEMS, CONSOLE_ACTION_NONE),
    MENU("hwtest", PAGE_HWTEST, HWTEST_ITEMS, CONSOLE_ACTION_HWTEST_COM_ECHO),
    MENU("led", PAGE_LED, LED_ITEMS, CONSOLE_ACTION_NONE),
    MENU("power", PAGE_POWER, POWER_ITEMS, CONSOLE_ACTION_NONE),
    MENU("radio", PAGE_RADIO, RADIO_ITEMS, CONSOLE_ACTION_NONE),
    MENU("sip", PAGE_SIP, SIP_ITEMS, CONSOLE_ACTION_SIP_NOTICE_POLL),
    MENU("sys", PAGE_SYS, SYS_ITEMS, CONSOLE_ACTION_NONE),
    MENU("quality", PAGE_QUALITY, AUDIO_QUALITY_ITEMS, CONSOLE_ACTION_NONE),
    MENU("usb", PAGE_USB, USB_ITEMS, CONSOLE_ACTION_NONE),
};

const struct console_menu_def *console_menu_table(unsigned menu)
{
    return menu < CONSOLE_MENU_COUNT ? &MENUS[menu] : NULL;
}

/* ---- engine ---- */

static void print(const struct console_menu *m, const char *text)
{
    m->hal.print(m->hal.ctx, text);
}

static void clear_args(struct console_menu *m)
{
    for (unsigned i = 0; i < CONSOLE_PROMPTS_MAX; ++i)
        m->args[i][0] = '\0';
}

static int run(struct console_menu *m, enum console_action action, uint8_t key)
{
    if (action == CONSOLE_ACTION_NONE)
        return 0;
    return m->hal.run(m->hal.ctx, action, key, (const char (*)[CONSOLE_LINE_BUFFER])m->args);
}

void console_menu_init(struct console_menu *m, const struct console_menu_hal *hal)
{
    memset(m, 0, sizeof *m);
    m->hal = *hal;
}

bool console_menu_line_active(const struct console_menu *m)
{
    return m->line_active;
}

static bool printable(int key)
{
    return key >= 0x20 && key <= 0x7e;
}

static const char RULE[] = "----------------------------------------------------------------";
static const char FOOTER[] = " q  back    ?  this page";
_Static_assert(sizeof RULE == 65, "64 columns");

struct page_out {
    struct console_menu *m;
    unsigned col, n;
    char chunk[64];
};

static void page_flush(struct page_out *o)
{
    o->chunk[o->n] = '\0';
    print(o->m, o->chunk);
    o->n = 0;
}

static void page_put(struct page_out *o, char ch)
{
    if (o->n == sizeof o->chunk - 1)
        page_flush(o);
    o->chunk[o->n++] = ch;
    o->col = ch == '\n' ? 0 : o->col + 1;
}

/* The page with its live values. Text goes out in chunks; the column is counted for the layout bytes. */
static void print_page(struct console_menu *m)
{
    struct page_out o = {m, 0, 0, {0}};

    for (const char *p = MENUS[m->state].banner; *p != '\0'; ++p) {
        const uint8_t ch = (uint8_t)*p;

        if (ch == '\t' || ch == '\v') {
            const unsigned to = ch == '\t' ? CONSOLE_PAGE_COL2 : CONSOLE_PAGE_TITLE_RIGHT;
            while (o.col < to)
                page_put(&o, ' ');
        } else if (ch >= 0x80u) {
            const uint8_t slot = ch & 0x7fu;
            char state[CONSOLE_STATE_MAX];
            const char *text = slot == CONSOLE_STATE_RULE ? RULE : slot == CONSOLE_STATE_FOOTER ? FOOTER : state;

            state[0] = '\0';
            if (text == state && m->hal.state != NULL)
                m->hal.state(m->hal.ctx, slot, state);
            while (*text != '\0')
                page_put(&o, *text++);
        } else {
            page_put(&o, (char)ch);
        }
    }
    page_flush(&o);
}

void console_menu_prompt(struct console_menu *m)
{
    const char *name = MENUS[m->state].name;

    print(m, "openrrc");
    if (name != NULL) {
        print(m, "/");
        print(m, name);
    }
    print(m, "> ");
    m->prompt_shown = true;
}

bool console_menu_prompt_shown(const struct console_menu *m)
{
    return m->prompt_shown && !m->line_active;
}

static void show_page(struct console_menu *m)
{
    print_page(m);
    console_menu_prompt(m);
}

static void begin_prompt(struct console_menu *m)
{
    const struct console_prompt *p = &m->pending->prompts[m->prompt_index];
    print(m, p->text);
    m->line_len = 0;
    m->line_max = p->max_len < CONSOLE_LINE_MAX ? p->max_len : CONSOLE_LINE_MAX;
    m->line_active = true;
}

/* Line editor with a key: edit the open line. */
static void edit_line(struct console_menu *m, int key)
{
    char *line = m->args[m->prompt_index];
    if (key == CONSOLE_KEY_ENTER) {
        print(m, "\n");
        line[m->line_len] = '\0';
        m->line_active = false;
        ++m->prompt_index;
    } else if (key == CONSOLE_KEY_BACKSPACE) {
        if (m->line_len != 0) {
            --m->line_len;
            print(m, "\b \b");
        }
    } else if (printable(key) && m->line_len < m->line_max) {
        if (m->hal.echo_char != NULL)
            m->hal.echo_char(m->hal.ctx, (uint8_t)key);
        line[m->line_len++] = (char)key;
    }
}

/* A multi-prompt command continues on the poll after a line is complete: it opens the
 * next prompt, or runs the action once every prompt is answered. */
static void advance_prompts(struct console_menu *m)
{
    if (m->pending == NULL || m->line_active)
        return;
    if (m->prompt_index < m->pending->prompt_count) {
        begin_prompt(m);
        return;
    }
    const struct console_item *item = m->pending;
    m->pending = NULL;
    (void)run(m, (enum console_action)item->action, m->pending_key);
    console_menu_prompt(m);
}

static const struct console_item *find_item(const struct console_menu_def *def, uint8_t key)
{
    for (size_t i = 0; i < def->item_count; ++i) {
        if (key >= def->items[i].key_lo && key <= def->items[i].key_hi)
            return &def->items[i];
    }
    return NULL;
}

static void enter_menu(struct console_menu *m, uint8_t menu)
{
    m->state = menu;
    if (menu == CONSOLE_MENU_HWTEST) {
        (void)run(m, CONSOLE_ACTION_HWTEST_ENTER, 0);
    } else if (menu == CONSOLE_MENU_SYS) {
        if (run(m, CONSOLE_ACTION_PROFILE_IS_FOREIGN, 0) != 0) {
            print(m, "note: a profile other than the default is active, press a key\n");
            if (m->hal.wait_key != NULL)
                (void)m->hal.wait_key(m->hal.ctx);
        }
    }
    show_page(m);
}

bool console_menu_key(struct console_menu *m, int key)
{
    advance_prompts(m);
    if (m->line_active) {
        if (key == CONSOLE_NO_KEY)
            return true;
        edit_line(m, key);
        return true;
    }

    if (key == CONSOLE_NO_KEY) {
        /* keyless poll: only the fallbacks of hwtest and sip run (the default case of the key switch) */
        (void)run(m, (enum console_action)MENUS[m->state].fallback, 0);
        return false;
    }
    if (!printable(key) && key != CONSOLE_KEY_ENTER && key != CONSOLE_KEY_ESC)
        return false;   /* other control bytes, among them the LF of a CR LF line end: Enter was the CR */

    if (m->hal.flush_input != NULL)
        m->hal.flush_input(m->hal.ctx);
    m->prompt_shown = false;
    char echo[3] = {(char)key, '\n', '\0'};
    print(m, printable(key) && key != ' ' ? echo : echo + 1);

    if (key == 'q' || key == 'x' || key == CONSOLE_KEY_ESC) {
        m->state = CONSOLE_MENU_ROOT;
        (void)run(m, CONSOLE_ACTION_HWTEST_LEAVE, 0);
        console_menu_prompt(m);
        return false;
    }
    if (key == CONSOLE_KEY_ENTER || key == '?' || key == ' ') {   /* space: Setup Manager wakes the console with one */
        show_page(m);
        return false;
    }

    const struct console_menu_def *def = &MENUS[m->state];
    const struct console_item *item = find_item(def, (uint8_t)key);
    clear_args(m);
    if (item == NULL) {
        (void)run(m, (enum console_action)def->fallback, (uint8_t)key);
        console_menu_prompt(m);
        return false;
    }
    if (item->enter >= 0) {
        enter_menu(m, (uint8_t)item->enter);
        return false;
    }
    if (item->prompt_count != 0) {
        m->pending = item;
        m->pending_key = (uint8_t)key;
        m->prompt_index = 0;
        begin_prompt(m);
        return false;
    }
    (void)run(m, (enum console_action)item->action, (uint8_t)key);
    console_menu_prompt(m);
    return false;
}
