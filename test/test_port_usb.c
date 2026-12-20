/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for src/port/lpc2387/port_usb.c against a fake LPC23xx USB device controller.
 * The register accessors are replaced (test/port_fake), so the SIE command sequences, the endpoint FIFO accesses and the interrupt
 * dispatch run exactly as on the chip, with a model of the controller on the other side. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/app_main.h"
#include "io/usb_ptt.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_usb.h"
#include "port/lpc2387/port_vic.h"
#include "test.h"
#include "usb/usb_descriptors.h"
#include "usb/usb_device.h"

#include "port_fake/fake_usb_chip.h"

/* ---- harness -------------------------------------------------------------------------------- */

static struct app app_mem;

static char g_printed[256];

void port_console_print_serial(const char *text)
{
    if (strlen(g_printed) + strlen(text) < sizeof g_printed)
        strcat(g_printed, text);
}

static char g_logged[64];

void port_console_log(const char *text)
{
    if (strlen(g_logged) + strlen(text) < sizeof g_logged)
        strcat(g_logged, text);
}

/* Shutdown: detach, power the block down, then the log line printed before the restart. Runs first, before any setup,
 * so the module has no app and the 500 ms wait is skipped. */
static void test_shutdown_logs_power_down(void)
{
    port_usb_shutdown();
    CHECK_EQ_STR("usb power down\n", g_logged);
}

static void fresh(void)
{
    memset(&chip, 0, sizeof chip);
    memset(&app_mem, 0, sizeof app_mem);
    usb_isr = NULL;
    eoi_count = 0;
    port_usb_setup(&app_mem);
}

static void run_isr(void)
{
    CHECK(usb_isr != NULL);
    if (usb_isr != NULL) {
        usb_isr();
    }
}

static unsigned phys_of(unsigned address) { return usb_physical_endpoint((uint8_t)address); }

/* Events since `from` as text like "C:d0 W:87", for exact sequence checks. */
static const char *events_text(size_t from)
{
    static char text[2048];
    size_t used = 0;
    text[0] = '\0';
    for (size_t i = from; i < chip.event_count && used + 8 < sizeof text; ++i) {
        used += (size_t)snprintf(text + used, sizeof text - used, "%s%c:%02x", used == 0 ? "" : " ", chip.events[i].kind, chip.events[i].value);
    }
    return text;
}

static void start_connected(void)
{
    fresh();
    CHECK(port_usb_start());
}

static void bus_reset(void)
{
    chip.dev_status = 0x11;   /* CON | RST */
    chip.dev_int_st |= DEVINT_DEV_STAT;
    run_isr();
}

static void inject_out(unsigned phys, const uint8_t *data, size_t len, uint8_t status)
{
    chip.rx[phys].valid = true;
    chip.rx[phys].len = len;
    memcpy(chip.rx[phys].data, data, len);
    chip.ep_status[phys] = status;
    chip.ep_int_st |= 1u << phys;
    chip.dev_int_st |= DEVINT_EP_SLOW;
}

static void inject_setup(const uint8_t raw[8])
{
    inject_out(0, raw, 8, 0x04);
    run_isr();
}

static void in_complete(unsigned phys)
{
    chip.ep_status[phys] = 0;
    chip.ep_int_st |= 1u << phys;
    chip.dev_int_st |= DEVINT_EP_SLOW;
    run_isr();
}

/* ---- tests ---------------------------------------------------------------------------------- */

static void test_start_sequence(void)
{
    fresh();
    CHECK(port_usb_start());
    CHECK_EQ_INT(0x80000000u, chip.pconp & 0x80000000u);
    CHECK_EQ_INT(0x12, chip.clk_ctrl);
    CHECK(usb_isr != NULL);
    CHECK_EQ_INT(0, usb_isr_priority);
    CHECK((chip.vic_enable & (1u << PORT_IRQ_USB)) != 0);
    CHECK_EQ_INT(0x20c, chip.dev_int_en);
    CHECK_EQ_INT(0xffffffffu, chip.ep_int_en);

    /* The sixteen boot endpoints: 64 bytes except the four interrupt IN endpoints with 16. */
    const unsigned boot[16] = {0, 1, 2, 3, 9, 10, 11, 15, 16, 17, 21, 22, 23, 27, 28, 29};
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned small = boot[i] == 9 || boot[i] == 15 || boot[i] == 21 || boot[i] == 27;
        CHECK_EQ_INT(small ? 16 : 64, chip.max_packet[boot[i]]);
    }
    /* Address 0 written twice, then connect (command 0xfe, data 1). */
    CHECK_EQ_STR("C:d0 W:80 C:d0 W:80 C:fe W:01", events_text(0));
    CHECK_EQ_INT(0, chip.unknown_accesses);
    CHECK(watchdog_feeds > 0);
}

/* The USB-interrupt lock masks the source only if it was enabled and restores that state:
 * nested sections stay masked until the outermost unlock, and a source that was off stays off. */
static void test_usb_irq_lock_nests_and_restores(void)
{
    fresh();
    CHECK(port_usb_start());
    port_usb_irq_lock();
    port_usb_irq_lock();
    port_usb_irq_unlock();
    CHECK((chip.vic_enable & (1u << PORT_IRQ_USB)) == 0);       /* inner unlock: still masked */
    port_usb_irq_unlock();
    CHECK((chip.vic_enable & (1u << PORT_IRQ_USB)) != 0);
    port_vic_enable(PORT_IRQ_USB, false);
    port_usb_irq_lock();
    port_usb_irq_unlock();
    CHECK((chip.vic_enable & (1u << PORT_IRQ_USB)) == 0);       /* was off: stays off */
    port_vic_enable(PORT_IRQ_USB, true);
}

static void test_dead_controller_is_bounded(void)
{
    fresh();
    chip.dead = true;
    CHECK(!port_usb_start());   /* every wait gives up instead of spinning forever */
}

static void test_bus_reset_interrupt(void)
{
    start_connected();
    const size_t mark = chip.event_count;
    memset(chip.max_packet, 0, sizeof chip.max_packet);
    bus_reset();
    CHECK_EQ_STR("C:fe", events_text(mark));   /* command phase, then the read phase (not logged) */
    CHECK_EQ_INT(64, chip.max_packet[1]);
    CHECK_EQ_INT(16, chip.max_packet[9]);
    CHECK_EQ_INT(1, eoi_count);
    CHECK_EQ_INT(0, chip.dev_int_st & DEVINT_DEV_STAT);
}

static void test_get_descriptor_device(void)
{
    start_connected();
    bus_reset();
    const uint8_t setup[8] = {0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x40, 0x00};
    inject_setup(setup);
    CHECK_EQ_INT(1, chip.tx_count);
    CHECK_EQ_INT(1, chip.tx[0].phys);
    CHECK_EQ_INT(USB_DEVICE_DESC_LEN, chip.tx[0].len);
    CHECK(memcmp(chip.tx[0].data, usb_device_descriptor, USB_DEVICE_DESC_LEN) == 0);
    CHECK(!chip.rx[0].valid);      /* the SETUP packet was consumed (clear buffer) */
    CHECK_EQ_INT(0, chip.ep_int_st);
    CHECK_EQ_INT(0, chip.dev_int_st & DEVINT_EP_SLOW);
    CHECK_EQ_INT(0, chip.unknown_accesses);
}

static void test_start_refreshes_serial_from_settings(void)
{
    fresh();
    app_mem.settings.raw[settings_off_serial] = 0x39;
    app_mem.settings.raw[settings_off_serial + 1] = 0x05;
    app_mem.settings.raw[settings_off_serial + 2] = 0x00;
    app_mem.settings.raw[settings_off_serial + 3] = 0x00; /* 1337 */
    app_mem.settings.raw[settings_off_usb_serial] = 0;
    CHECK(port_usb_start());
    bus_reset();
    const uint8_t setup[8] = {0x80, 0x06, 0x03, 0x03, 0x09, 0x04, 0x40, 0x00};
    inject_setup(setup);
    CHECK_EQ_INT(1, chip.tx_count);
    CHECK_EQ_INT(26, chip.tx[0].len);
    /* UTF-16LE "125800001337" starts at byte 2: "00001337" at 10..24 */
    CHECK_EQ_INT('0', chip.tx[0].data[10]);
    CHECK_EQ_INT('1', chip.tx[0].data[18]);
    CHECK_EQ_INT('3', chip.tx[0].data[20]);
    CHECK_EQ_INT('3', chip.tx[0].data[22]);
    CHECK_EQ_INT('7', chip.tx[0].data[24]);
}

static void test_get_descriptor_configuration_in_packets(void)
{
    start_connected();
    bus_reset();
    const uint8_t setup[8] = {0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02};
    inject_setup(setup);
    for (unsigned guard = 0; guard < 16 && chip.tx_count < 5; ++guard) {
        in_complete(1);
    }
    CHECK_EQ_INT(5, chip.tx_count);
    uint8_t all[USB_CONFIG_DESC_LEN];
    size_t used = 0;
    for (size_t i = 0; i < chip.tx_count && used < sizeof all; ++i) {
        CHECK_EQ_INT(1, chip.tx[i].phys);
        CHECK_EQ_INT(i < 4 ? 64 : 49, chip.tx[i].len);
        const size_t n = chip.tx[i].len < sizeof all - used ? chip.tx[i].len : sizeof all - used;
        memcpy(all + used, chip.tx[i].data, n);
        used += n;
    }
    CHECK_EQ_INT(USB_CONFIG_DESC_LEN, used);
    CHECK(memcmp(all, usb_config_descriptor, sizeof all) == 0);
}

static void test_set_address_applied_after_status(void)
{
    start_connected();
    bus_reset();
    const size_t mark = chip.event_count;
    const uint8_t setup[8] = {0x00, 0x05, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00};
    inject_setup(setup);
    CHECK_EQ_INT(1, chip.tx_count);
    CHECK_EQ_INT(0, chip.tx[0].len);   /* zero-length status packet */
    CHECK(strstr(events_text(mark), "C:d0") == NULL);   /* not yet */
    const size_t after_setup = chip.event_count;
    in_complete(1);
    CHECK_EQ_STR("C:d0 W:87 C:d0 W:87", events_text(after_setup));   /* enable bit | address, written twice */
}

static void test_set_configuration(void)
{
    start_connected();
    bus_reset();
    const size_t mark = chip.event_count;
    const uint8_t setup[8] = {0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    inject_setup(setup);
    CHECK(strstr(events_text(mark), "C:d8 W:01") != NULL);   /* configure device */
    CHECK_EQ_INT(1, chip.tx_count);
    CHECK_EQ_INT(0, chip.tx[0].len);
    CHECK((chip.re_ep & BOOT_REEP) == BOOT_REEP);
    CHECK_EQ_INT(16, chip.max_packet[phys_of(0x84)]);   /* notification endpoint realized with its descriptor size */
    CHECK_EQ_INT(64, chip.max_packet[phys_of(0x85)]);
}

static void test_stall_unknown_request(void)
{
    start_connected();
    bus_reset();
    const size_t mark = chip.event_count;
    const uint8_t setup[8] = {0x80, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00};   /* GET_STATUS-like but an unsupported request 2 */
    g_printed[0] = '\0';
    inject_setup(setup);
    CHECK(strstr(events_text(mark), "C:41 W:01") != NULL);   /* set endpoint status 0x40 + physical 1 (EP0 IN), data 1 = stall */
    CHECK_EQ_INT(0, chip.tx_count);
    /* The ISR only queues the log line; the main loop's 1 ms USB service prints it. */
    CHECK_EQ_STR("", g_printed);
    port_usb_tick_1ms();
    CHECK_EQ_STR("usb: endpoint 0 stalled\n", g_printed);
    port_usb_tick_1ms();
    CHECK_EQ_STR("usb: endpoint 0 stalled\n", g_printed);

    /* The device qualifier stalls without a line. */
    g_printed[0] = '\0';
    const uint8_t qualifier[8] = {0x80, 0x06, 0x00, 0x06, 0x00, 0x00, 0x0a, 0x00};
    inject_setup(qualifier);
    port_usb_tick_1ms();
    CHECK_EQ_STR("", g_printed);
}

static void test_suspend_countdown_clears_ptt_and_cw(void)
{
    start_connected();
    bus_reset();
    struct usb_ptt *ptt = port_usb_ptt();
    usb_ptt_manual_set(ptt, true);
    usb_cw_manual_set(ptt, true);
    CHECK_EQ_INT(1, ptt->ptt);
    CHECK_EQ_INT(1, ptt->cw);

    chip.dev_status = 0x0c;   /* SUS_CH | SUS */
    chip.dev_int_st |= DEVINT_DEV_STAT;
    run_isr();
    for (unsigned i = 0; i < USB_DISCONNECT_TICKS - 1; ++i) {
        CHECK(!port_usb_tick_100ms());
    }
    CHECK_EQ_INT(1, ptt->ptt);
    CHECK(port_usb_tick_100ms());
    CHECK_EQ_INT(0, ptt->ptt);
    CHECK_EQ_INT(0, ptt->cw);
    CHECK(!port_usb_tick_100ms());
}

static void test_bulk_out_is_read_and_rearmed(void)
{
    start_connected();
    bus_reset();
    const uint8_t setup[8] = {0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    inject_setup(setup);
    in_complete(1);

    const size_t mark = chip.event_count;
    const uint8_t payload[5] = {'C', 'Q', ' ', 'D', 'X'};
    inject_out(phys_of(0x05), payload, sizeof payload, 0);
    run_isr();
    CHECK(!chip.rx[phys_of(0x05)].valid);                      /* read out */
    CHECK_EQ_STR("C:0a C:f2", events_text(mark));              /* select endpoint 5 OUT (physical 10), clear buffer */
    CHECK_EQ_INT(0, chip.unknown_accesses);
}

int main(void)
{
    RUN(test_shutdown_logs_power_down);   /* must stay first: needs the module before port_usb_setup */
    RUN(test_start_sequence);
    RUN(test_usb_irq_lock_nests_and_restores);
    RUN(test_dead_controller_is_bounded);
    RUN(test_bus_reset_interrupt);
    RUN(test_get_descriptor_device);
    RUN(test_start_refreshes_serial_from_settings);
    RUN(test_get_descriptor_configuration_in_packets);
    RUN(test_set_address_applied_after_status);
    RUN(test_set_configuration);
    RUN(test_stall_unknown_request);
    RUN(test_suspend_countdown_clears_ptt_and_cw);
    RUN(test_bulk_out_is_read_and_rearmed);
    return test_report("port_usb");
}
