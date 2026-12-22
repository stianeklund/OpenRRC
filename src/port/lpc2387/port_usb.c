/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_usb.h"

#include <stddef.h>
#include <string.h>

#include "app/app_main.h"
#include "io/usb_ptt.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_vic.h"
#include "settings/settings.h"
#include "usb/usb_device.h"

/* LPC2387 USB device controller bit masks and SIE commands (NXP UM10211, Chapter 13). */
enum {
    DEVINT_CCEMPTY = 0x10,
    DEVINT_CDFULL = 0x20,
    DEVINT_EP_SLOW = 0x04,
    DEVINT_DEV_STAT = 0x08,
    DEVINT_EP_RLZED = 0x100,
    DEVINT_ERR = 0x200,
    DEVINT_ENABLE = 0x20c,
    DEVICE_STATUS_CONNECT_CHANGE = 0x02,
    DEVICE_STATUS_SUSPEND_CHANGE = 0x08,
    DEVICE_STATUS_SUSPEND = 0x04,
    DEVICE_STATUS_RESET = 0x10,
    ENDPOINT_STATUS_SETUP = 0x04,
    SIE_PHASE_COMMAND = 0x0500,
    SIE_PHASE_READ = 0x0200,
    SIE_PHASE_WRITE = 0x0100,
    SIE_CMD_SET_ADDRESS = 0xd0,
    SIE_CMD_CONFIGURE = 0xd8,
    SIE_CMD_DEVICE_STATUS = 0xfe,
    SIE_CMD_ERROR_STATUS = 0xfb,
    SIE_CMD_VALIDATE_BUFFER = 0xfa,
    SIE_CMD_CLEAR_BUFFER = 0xf2,
    SIE_CMD_SELECT_ENDPOINT = 0x00,
    SIE_CMD_SET_ENDPOINT_STATUS = 0x40,
    SIE_ENDPOINT_STALL = 0x01,
    SIE_ENDPOINT_DISABLE = 0x20,
    SIE_DEVICE_CONNECT = 0x01,
    SIE_ADDRESS_ENABLE = 0x80,
    CTRL_READ_ENABLE = 1,
    CTRL_WRITE_ENABLE = 2,
    RXPLEN_PACKET_READY = 0x800,
    RXPLEN_LENGTH_MASK = 0x3ff,
    BOOT_REALIZED_MASK = 0x38e38e0f,   /* ReEp after "configure device" */
    CLKCTRL_DEV_AHB = 0x12,
    USB_VIC_PRIORITY = 0,
    SIE_WAIT_LIMIT = 200000,            /* bound replacing v2.95's unbounded polls */
    SHUTDOWN_WAIT_MS = 0x1f3,
    HID_OUT_ENDPOINT = 0x01,
    HID_IN_ENDPOINT = 0x81
};

static const uint32_t PCONP_USB = 0x80000000u;
static const uint32_t ALL_BITS = 0xffffffffu;

static struct usb_device g_dev;
static struct usb_cdc g_cdc;
static struct usb_cdc_uart_binding g_uart_binding[3];
static struct usb_cdc_com3_binding g_com3_binding;
static struct usb_ptt g_ptt;
static struct app *g_app;
static bool g_hid_attached;    /* the HID processor takes OUT reports: the endpoint is released by port_usb_hid_release */
static bool g_hid_out_held;    /* a report was read from the HID OUT endpoint and its buffer is not cleared yet: the host gets NAK */

static uint32_t command_word(uint32_t cmd, uint32_t phase) { return (cmd << 16) | phase; }

static bool wait_devint(uint32_t flag)
{
    for (unsigned n = 0; n < SIE_WAIT_LIMIT; ++n) {
        if ((reg_read(R_USB_DevIntSt) & flag) != 0) {
            return true;
        }
    }
    return false;
}

/* The USB source is masked and the watchdog fed around every SIE access. */
static uint32_t sie_begin(void)
{
    return port_vic_disable(1u << PORT_IRQ_USB);
}

static void sie_end(uint32_t was)
{
    reg_write(R_VIC_IntEnable, was);
    port_watchdog_feed();
}

static bool sie_write_locked(uint32_t cmd, uint32_t data)
{
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY);
    reg_write(R_USB_CmdCode, command_word(cmd, SIE_PHASE_COMMAND));
    bool ok = wait_devint(DEVINT_CCEMPTY);
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY);
    reg_write(R_USB_CmdCode, command_word(data, SIE_PHASE_WRITE));
    ok = wait_devint(DEVINT_CCEMPTY) && ok;
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY);
    return ok;
}

static bool sie_write(uint32_t cmd, uint32_t data)
{
    const uint32_t was = sie_begin();
    const bool ok = sie_write_locked(cmd, data);
    sie_end(was);
    return ok;
}

static bool sie_command(uint32_t cmd)
{
    const uint32_t was = sie_begin();
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY | DEVINT_CDFULL);
    reg_write(R_USB_CmdCode, command_word(cmd, SIE_PHASE_COMMAND));
    const bool ok = wait_devint(DEVINT_CCEMPTY);
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY);
    sie_end(was);
    return ok;
}

static bool sie_read(uint32_t cmd, uint32_t *value)
{
    const uint32_t was = sie_begin();
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY | DEVINT_CDFULL);
    reg_write(R_USB_CmdCode, command_word(cmd, SIE_PHASE_COMMAND));
    bool ok = wait_devint(DEVINT_CCEMPTY);
    reg_write(R_USB_DevIntClr, DEVINT_CCEMPTY | DEVINT_CDFULL);
    reg_write(R_USB_CmdCode, command_word(cmd, SIE_PHASE_READ));
    ok = wait_devint(DEVINT_CDFULL) && ok;
    *value = reg_read(R_USB_CmdData);
    reg_write(R_USB_DevIntClr, DEVINT_CDFULL);
    sie_end(was);
    return ok;
}

static uint8_t physical_index(uint8_t ep_address) { return usb_physical_endpoint(ep_address); }

static bool ep_command(uint8_t phys, uint32_t base_cmd, bool with_data, uint32_t data)
{
    return with_data ? sie_write(base_cmd + phys, data) : sie_command(base_cmd + phys);
}

/* TxPLen, then the words through TxData, then select endpoint and validate buffer. */
static bool write_endpoint(uint8_t ep_address, const uint8_t *data, size_t len)
{
    if (len > 0x3ffu) {
        return false;
    }
    reg_write(R_USB_Ctrl, ((uint32_t)(ep_address & 15u) << 2) | CTRL_WRITE_ENABLE);
    reg_write(R_USB_TxPLen, (uint32_t)len);
    port_watchdog_feed();
    for (size_t i = 0; i < (len + 3u) / 4u; ++i) {
        uint32_t word = 0;
        for (size_t b = 0; b < 4u && i * 4u + b < len; ++b) {
            word |= (uint32_t)data[i * 4u + b] << (8u * b);
        }
        reg_write(R_USB_TxData, word);
    }
    reg_write(R_USB_Ctrl, 0);
    const uint8_t phys = physical_index(ep_address);
    return ep_command(phys, SIE_CMD_SELECT_ENDPOINT, false, 0) && sie_command(SIE_CMD_VALIDATE_BUFFER);
}

/* Returns the packet length (bytes beyond `cap` are read and dropped), -1 on timeout. */
static int read_endpoint(uint8_t ep_address, uint8_t *buf, size_t cap, bool clear)
{
    reg_write(R_USB_Ctrl, ((uint32_t)(ep_address & 15u) << 2) | CTRL_READ_ENABLE);
    uint32_t plen = 0;
    unsigned polls = 0;
    do {
        plen = reg_read(R_USB_RxPLen);
    } while ((plen & RXPLEN_PACKET_READY) == 0 && ++polls < SIE_WAIT_LIMIT);
    if ((plen & RXPLEN_PACKET_READY) == 0) {
        reg_write(R_USB_Ctrl, 0);
        return -1;
    }
    const size_t len = plen & RXPLEN_LENGTH_MASK;
    port_watchdog_feed();
    for (size_t i = 0; i < (len + 3u) / 4u; ++i) {
        const uint32_t word = reg_read(R_USB_RxData);
        for (size_t b = 0; b < 4u && i * 4u + b < len; ++b) {
            if (i * 4u + b < cap) {
                buf[i * 4u + b] = (uint8_t)(word >> (8u * b));
            }
        }
    }
    reg_write(R_USB_Ctrl, 0);
    if (!clear) {
        return (int)len;
    }
    const uint8_t phys = physical_index(ep_address);
    /* v2.95 skips the clear for logical endpoint 1; here every endpoint is re-armed. */
    if (!ep_command(phys, SIE_CMD_SELECT_ENDPOINT, false, 0) || !sie_command(SIE_CMD_CLEAR_BUFFER)) {
        return -1;
    }
    return (int)len;
}

/* Endpoint hooks of struct usb_device_hal. */
static bool hal_write_ep0(void *ctx, const uint8_t *data, size_t len) { (void)ctx; return write_endpoint(0x80, data, len); }

static bool hal_stall_ep0(void *ctx)
{
    (void)ctx;
    return ep_command(physical_index(0x80), SIE_CMD_SET_ENDPOINT_STATUS, true, SIE_ENDPOINT_STALL);
}

/* The address command is written twice. */
static bool hal_set_address(void *ctx, uint8_t address)
{
    (void)ctx;
    const uint32_t value = SIE_ADDRESS_ENABLE | address;
    return sie_write(SIE_CMD_SET_ADDRESS, value) && sie_write(SIE_CMD_SET_ADDRESS, value);
}

static bool reset_realized_endpoints(void)
{
    reg_write(R_USB_DevIntClr, DEVINT_EP_RLZED);
    reg_write(R_USB_ReEp, BOOT_REALIZED_MASK);
    const bool ok = wait_devint(DEVINT_EP_RLZED);
    reg_write(R_USB_DevIntClr, DEVINT_EP_RLZED);
    return ok;
}

static bool hal_set_configured(void *ctx, bool configured)
{
    (void)ctx;
    return sie_write(SIE_CMD_CONFIGURE, configured ? 1u : 0u) && reset_realized_endpoints();
}

static bool hal_realize_endpoint(void *ctx, uint8_t ep_address, uint16_t max_packet)
{
    (void)ctx;
    const uint8_t phys = physical_index(ep_address);
    reg_write(R_USB_DevIntClr, DEVINT_EP_RLZED);
    reg_or(R_USB_ReEp, 1u << phys);
    reg_write(R_USB_EpInd, phys);
    reg_write(R_USB_MaxPSize, max_packet);
    const bool ok = wait_devint(DEVINT_EP_RLZED);
    reg_write(R_USB_DevIntClr, DEVINT_EP_RLZED);
    return ok;
}

static bool hal_disable_endpoint(void *ctx, uint8_t ep_address)
{
    (void)ctx;
    return ep_command(physical_index(ep_address), SIE_CMD_SET_ENDPOINT_STATUS, true, SIE_ENDPOINT_DISABLE);
}

static bool hal_set_endpoint_halt(void *ctx, uint8_t ep_address, bool halt)
{
    (void)ctx;
    return ep_command(physical_index(ep_address), SIE_CMD_SET_ENDPOINT_STATUS, true, halt ? SIE_ENDPOINT_STALL : 0u);
}

/* COM3 FIFO lock: the source is masked only if it was enabled and that state comes back at the end.
 * Sections nest (a FIFO push kicks the CDC pump, which locks again), so only the outermost pair touches the VIC. */
/* Other interrupt handlers take the lock too (console output from the I2S tick reaches the USB COM ring), so both words are
 * volatile and the outermost unlock reads the saved state before it drops the depth: a handler that runs right after the depth
 * reaches 0 sees the source still masked, saves "was disabled" and must not change what this unlock restores. */
static volatile unsigned g_usb_irq_lock_depth;
static volatile bool g_usb_irq_was_enabled;

void port_usb_irq_lock(void)
{
    if (g_usb_irq_lock_depth++ != 0)
        return;
    g_usb_irq_was_enabled = (reg_read(R_VIC_IntEnable) & (1u << PORT_IRQ_USB)) != 0;
    if (g_usb_irq_was_enabled)
        port_vic_enable(PORT_IRQ_USB, false);
}

void port_usb_irq_unlock(void)
{
    if (g_usb_irq_lock_depth == 0)
        return;
    const bool restore = g_usb_irq_was_enabled;
    if (--g_usb_irq_lock_depth != 0)
        return;
    if (restore)
        port_vic_enable(PORT_IRQ_USB, true);
}

static void cdc_lock(void *ctx) { (void)ctx; port_usb_irq_lock(); }
static void cdc_unlock(void *ctx) { (void)ctx; port_usb_irq_unlock(); }
static bool cdc_write(void *ctx, uint8_t ep, const uint8_t *data, size_t len) { (void)ctx; return write_endpoint(ep, data, len); }
/* The HID OUT endpoint (0x01) is cleared only when the command processor has consumed the report (port_usb_hid_release): until then the
 * controller answers NAK, so a host that writes the next 64-byte report at once (firmware upload, settings write) waits instead of
 * overwriting the pending one. */
static int cdc_read(void *ctx, uint8_t ep, uint8_t *buf, size_t cap)
{
    (void)ctx;
    const bool hold = ep == HID_OUT_ENDPOINT && g_hid_attached;
    const int n = read_endpoint(ep, buf, cap, !hold);
    if (hold && n >= 0) {
        g_hid_out_held = true;
    }
    return n;
}

/* Flow-controlled CDC OUT (usb_cdc rx_room): the packet is read and its buffer left full, so the controller answers the
 * host's next packet with NAK; release re-arms the buffer once usb_cdc has handed over the whole packet. */
static int cdc_read_held(void *ctx, uint8_t ep, uint8_t *buf, size_t cap)
{
    (void)ctx;
    return read_endpoint(ep, buf, cap, false);
}

static bool cdc_release(void *ctx, uint8_t ep)
{
    (void)ctx;
    return ep_command(physical_index(ep), SIE_CMD_SELECT_ENDPOINT, false, 0) && sie_command(SIE_CMD_CLEAR_BUFFER);
}

static bool release_hid_out_locked(void)
{
    if (!g_hid_out_held) {
        return true;
    }
    g_hid_out_held = false;
    return ep_command(physical_index(HID_OUT_ENDPOINT), SIE_CMD_SELECT_ENDPOINT, false, 0) && sie_command(SIE_CMD_CLEAR_BUFFER);
}

/* For each of the sixteen boot endpoints EpInd = physical index, MaxPSize = size, wait for EP_RLZED (never cleared in
 * between, so every wait after the first passes at once); ReEp is NOT written here, it is set by "configure device" and by the
 * per-endpoint realize of SET_CONFIGURATION. Then every endpoint interrupt on, DevInt cleared and enabled. */
static void bus_reset_endpoints(void)
{
    const struct usb_ep_config *eps = usb_boot_endpoints();
    for (unsigned i = 0; i < USB_BOOT_ENDPOINT_COUNT; ++i) {
        reg_write(R_USB_EpInd, physical_index(eps[i].address));
        reg_write(R_USB_MaxPSize, eps[i].max_packet);
        (void)wait_devint(DEVINT_EP_RLZED);
    }
    reg_write(R_USB_EpIntClr, ALL_BITS);
    reg_write(R_USB_EpIntEn, ALL_BITS);
    reg_write(R_USB_DevIntClr, ALL_BITS);
    reg_write(R_USB_DevIntEn, DEVINT_ENABLE);
}

static volatile bool g_release_lines;   /* set by a bus reset: the PC restarted and no longer holds RTS or DTR */

static void handle_device_status(void)
{
    uint32_t status = 0;
    if (!sie_read(SIE_CMD_DEVICE_STATUS, &status)) {
        return;
    }
    if ((status & DEVICE_STATUS_RESET) != 0) {
        bus_reset_endpoints();
        g_hid_out_held = false;
        usb_cdc_bus_reset(&g_cdc);
        usb_device_bus_reset(&g_dev);
        g_release_lines = true;
    }
    if ((status & DEVICE_STATUS_SUSPEND_CHANGE) != 0) {
        if ((status & DEVICE_STATUS_SUSPEND) != 0) {
            usb_device_suspend(&g_dev);
        } else {
            usb_device_resume(&g_dev);
        }
    }
}

static void handle_endpoint(unsigned phys)
{
    uint32_t status = 0;
    reg_write(R_USB_EpIntClr, 1u << phys);
    if (!wait_devint(DEVINT_CDFULL)) {
        return;
    }
    status = reg_read(R_USB_CmdData);
    const uint8_t address = usb_endpoint_address((uint8_t)phys);
    if ((phys & 1u) != 0) {
        if (phys == 1) {
            (void)usb_device_ep0_in_complete(&g_dev);
        } else {
            (void)usb_cdc_in_complete(&g_cdc, address);
        }
        return;
    }
    if (phys == 0) {
        uint8_t packet[USB_CTRL_BUFFER];
        const int len = read_endpoint(0x00, packet, sizeof packet, true);
        if (len < 0) {
            return;
        }
        if ((status & ENDPOINT_STATUS_SETUP) != 0) {
            if (len == USB_SETUP_LEN) {
                (void)usb_device_handle_setup(&g_dev, packet);
            }
        } else {
            (void)usb_device_ep0_out(&g_dev, packet, (size_t)len);
        }
        return;
    }
    if (!usb_cdc_out_event(&g_cdc, address)) {
        (void)release_hid_out_locked();   /* a wrongly sized HID report was dropped: nothing will consume it */
    }
}

static void usb_isr(void) PORT_IRQ_HANDLER;
static void usb_isr(void)
{
    const uint32_t st = reg_read(R_USB_DevIntSt);
    reg_write(R_USB_DevIntClr, st & ~(uint32_t)DEVINT_EP_SLOW);
    if ((st & DEVINT_DEV_STAT) != 0) {
        handle_device_status();
    }
    if ((st & DEVINT_ERR) != 0) {
        uint32_t error = 0;
        (void)sie_read(SIE_CMD_ERROR_STATUS, &error);
    }
    if ((st & DEVINT_EP_SLOW) != 0) {
        uint32_t pending;
        while ((pending = reg_read(R_USB_EpIntSt)) != 0) {
            for (unsigned phys = 0; phys < 32; ++phys) {
                if ((pending & (1u << phys)) != 0) {
                    handle_endpoint(phys);
                }
            }
        }
        reg_write(R_USB_DevIntClr, DEVINT_EP_SLOW);
    }
    port_vic_end_of_interrupt();
}

static struct usb_device_config current_serial_config(void)
{
    return (struct usb_device_config){ .fixed_serial = settings_usb_serial_fixed(&g_app->settings),
                                       .serial = settings_get_serial(&g_app->settings) };
}

static void refresh_device_serial(void)
{
    const struct usb_device_config config = current_serial_config();
    usb_device_set_serial(&g_dev, config.serial, config.fixed_serial);
}

/* usb_device logs from the USB interrupt. Printing there ran the console writer (and its CR/LF chunk buffer) on the IRQ
 * stack and swapped the console redirect under the main loop's feet. The ISR only queues the line; the 1 ms USB service
 * in the main loop prints it. One producer (ISR), one consumer (main loop), byte-sized indices: no lock needed. */
enum { USB_LOG_LINES = 4, USB_LOG_CHARS = 40 };

static struct {
    char text[USB_LOG_LINES][USB_LOG_CHARS];
    volatile uint8_t head;   /* written by the ISR */
    volatile uint8_t tail;   /* written by the main loop */
} g_usb_log;

static void usb_dev_log(void *ctx, uint8_t tag, const char *line)
{
    (void)ctx;
    (void)tag;   /* usb_device already dropped the lines below the debug level */
    const uint8_t head = g_usb_log.head;
    const uint8_t next = (uint8_t)((head + 1u) % USB_LOG_LINES);
    if (next == g_usb_log.tail) {
        return;   /* full: drop the line rather than block in the ISR */
    }
    size_t n = 0;
    for (; n + 1 < USB_LOG_CHARS && line[n] != '\0'; ++n) {
        g_usb_log.text[head][n] = line[n];
    }
    g_usb_log.text[head][n] = '\0';
    g_usb_log.head = next;
}

/* usb_device hands over one line without its LF; the log strings end in "\n". A line waits in the queue until the console
 * takes it whole without waiting: the 1 ms service never holds the main loop for console output, and while the queue is
 * full the ISR drops new lines. */
static void usb_log_flush(void)
{
    while (g_usb_log.tail != g_usb_log.head) {
        const uint8_t tail = g_usb_log.tail;
        if (port_console_serial_room() < strlen(g_usb_log.text[tail]) + 2u)
            return;
        port_console_print_serial(g_usb_log.text[tail]);
        port_console_print_serial("\n");
        g_usb_log.tail = (uint8_t)((tail + 1u) % USB_LOG_LINES);
    }
}

static uint8_t usb_dev_debug_level(void *ctx)
{
    (void)ctx;
    return g_app != NULL ? g_app->debug_level : 0;
}

void port_usb_setup(struct app *app)
{
    static const struct usb_device_hal dev_hal = {
        .ctx = NULL,
        .write_ep0 = hal_write_ep0,
        .stall_ep0 = hal_stall_ep0,
        .set_address = hal_set_address,
        .set_configured = hal_set_configured,
        .realize_endpoint = hal_realize_endpoint,
        .disable_endpoint = hal_disable_endpoint,
        .set_endpoint_halt = hal_set_endpoint_halt,
        .log = usb_dev_log,
        .debug_level = usb_dev_debug_level,
    };
    static const struct usb_cdc_hal cdc_hal = {
        .ctx = NULL, .write = cdc_write, .read = cdc_read, .lock = cdc_lock, .unlock = cdc_unlock,
        .read_held = cdc_read_held, .release = cdc_release,
    };
    g_app = app;
    g_hid_attached = false;
    g_hid_out_held = false;
    struct usb_class_ops ops;
    usb_cdc_init(&g_cdc, &cdc_hal, &g_dev);
    usb_cdc_class_ops(&g_cdc, &ops);
    /* USB serial string: the device number from the settings image (offset 4), or the fixed string when the config byte (offset 0x4c9) is set.
     * Setup Manager compares the digits after "1258" with that number and rejects a mismatch. */
    const struct usb_device_config config = current_serial_config();
    usb_device_init(&g_dev, &dev_hal, &ops, &config);

    static const enum usb_cdc_port_id port_of[3] = { USB_CDC_PORT_COM1, USB_CDC_PORT_COM0, USB_CDC_PORT_COM2 };
    static const enum uart_id uart_of[3] = { UART_ID_0, UART_ID_2, UART_ID_3 };
    /* Which "USB serial port" number (usb_ptt.h) each CDC port reports its RTS/DTR as: UART0 = COM1, UART2 = COM0, UART3 = COM2. */
    static const enum usb_serial_port ptt_port_of[3] = { USB_PORT_COM1, USB_PORT_COM0, USB_PORT_COM2 };
    usb_ptt_init(&g_ptt, NULL, NULL);
    for (unsigned i = 0; i < 3; ++i) {
        struct usb_cdc_port_hooks hooks;
        g_uart_binding[i] = (struct usb_cdc_uart_binding){ .uart = &app->uart[uart_of[i]], .ptt = &g_ptt, .ptt_port = (int)ptt_port_of[i] };
        usb_cdc_hooks_for_uart(&hooks, &g_uart_binding[i]);
        usb_cdc_set_port(&g_cdc, port_of[i], &hooks);
    }
    struct usb_cdc_port_hooks fsk;
    g_com3_binding = (struct usb_cdc_com3_binding){ .fifo = &app->com3, .ptt = &g_ptt };
    usb_cdc_hooks_for_com3(&fsk, &g_com3_binding);
    usb_cdc_set_port(&g_cdc, USB_CDC_PORT_FSK, &fsk);
}

bool port_usb_start(void)
{
    refresh_device_serial();
    reg_or(R_SCB_PCONP, PCONP_USB);
    reg_write(R_USB_ClkCtrl, CLKCTRL_DEV_AHB);
    unsigned polls = 0;
    while ((reg_read(R_USB_ClkSt) & CLKCTRL_DEV_AHB) != CLKCTRL_DEV_AHB) {
        if (++polls >= SIE_WAIT_LIMIT) {
            return false;
        }
    }
    if (!port_vic_install(PORT_IRQ_USB, usb_isr, USB_VIC_PRIORITY)) {
        return false;
    }
    bus_reset_endpoints();
    (void)hal_set_address(NULL, 0);
    return sie_write(SIE_CMD_DEVICE_STATUS, SIE_DEVICE_CONNECT);
}

void port_usb_shutdown(void)
{
    (void)sie_write(SIE_CMD_DEVICE_STATUS, 0);
    port_watchdog_feed();
    if (g_app != NULL) {
        const volatile uint32_t *ms = &g_app->timers.sip_nonce_secret;   /* the 1 ms counter */
        const uint32_t start = *ms;
        while ((uint16_t)(*ms - start) <= SHUTDOWN_WAIT_MS) {
        }
    }
    reg_clear(R_SCB_PCONP, PCONP_USB);
    port_console_log("usb power down\n");   /* the shutdown path prints directly, without the app */
}

struct usb_ptt *port_usb_ptt(void) { return &g_ptt; }

static bool radio_usb_ptt(void *ctx) { (void)ctx; return usb_ptt_get(&g_ptt) != 0; }
static bool radio_usb_ptt_shadow(void *ctx) { (void)ctx; return usb_ptt_get_shadow(&g_ptt) != 0; }
static bool radio_usb_cw(void *ctx) { (void)ctx; return usb_cw_get(&g_ptt) != 0; }

void port_usb_radio_fill(struct platform_radio_hal *hal)
{
    hal->ptt_input = radio_usb_ptt;
    hal->fsk_active = radio_usb_ptt_shadow;
    hal->usb_cw = radio_usb_cw;
}

void port_usb_attach_hid(void *ctx, void (*out_report)(void *ctx, const uint8_t report[USB_HID_REPORT_LEN]), void (*in_complete)(void *ctx))
{
    usb_cdc_set_hid(&g_cdc, ctx, out_report, in_complete);
    g_hid_attached = out_report != NULL;
}

bool port_usb_hid_send(const uint8_t report[USB_HID_REPORT_LEN])
{
    port_vic_enable(PORT_IRQ_USB, false);   /* the TX FIFO sequence must not interleave with the ISR's own writes */
    const bool ok = write_endpoint(HID_IN_ENDPOINT, report, USB_HID_REPORT_LEN);
    port_vic_enable(PORT_IRQ_USB, true);
    return ok;
}

void port_usb_hid_release(void)
{
    port_vic_enable(PORT_IRQ_USB, false);
    (void)release_hid_out_locked();
    port_vic_enable(PORT_IRQ_USB, true);
}

void port_usb_kick(enum usb_cdc_port_id port) { usb_cdc_kick(&g_cdc, port); }

/* The module keeps copies of the USB RTS/DTR source settings and the debug level, refreshed here (up to 1 ms old). */
static void refresh_ptt_sources(void)
{
    if (g_app == NULL) {
        return;
    }
    g_ptt.ptt_source = (uint8_t)settings_get_number(&g_app->settings, SETTING_USB_RTS_AS_PTT);
    g_ptt.cw_source = (uint8_t)settings_get_number(&g_app->settings, SETTING_USB_DTR_AS_CW);
    g_ptt.debug_level = g_app->debug_level;
}

static void release_ptt_and_cw(void)
{
    usb_cw_manual_set(&g_ptt, false);
    usb_ptt_manual_set(&g_ptt, false);
}

void port_usb_tick_1ms(void)
{
    usb_log_flush();
    /* Deviation from v2.95, which keeps PTT and the CW key on through a bus reset (only a suspend clears them). */
    if (g_release_lines) {
        g_release_lines = false;
        if (g_ptt.ptt != 0 || g_ptt.ptt_shadow != 0 || g_ptt.cw != 0)
            release_ptt_and_cw();
    }
    for (unsigned i = 0; i < 3; ++i) {
        usb_cdc_uart_binding_service(&g_cdc, &g_uart_binding[i]);
    }
    refresh_ptt_sources();
    usb_cdc_tick(&g_cdc);
}

/* When the suspend countdown ends, CW and PTT are cleared; no "USB cable disconnected" log line is printed. */
bool port_usb_tick_100ms(void)
{
    const bool expired = usb_device_tick_100ms(&g_dev);
    if (expired) {
        release_ptt_and_cw();
    }
    return expired;
}
