/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for src/port/lpc2387/port_wifi.c against a fake register file with no module on the bus: the reset line,
 * chip select and USB mask and the console line per board revision. The real port_vic.c is linked, with a model of the
 * CPU's interrupt mask. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_vic.h"
#include "port/lpc2387/port_wifi.h"
#include "test.h"

struct app *port_app(void) { return 0; }

static bool cpu_masked;

uint32_t port_cpu_irq_fiq_mask(void)
{
    const uint32_t old = cpu_masked ? 1u : 0u;
    cpu_masked = true;
    return old;
}

void port_cpu_irq_fiq_restore(uint32_t cpsr) { cpu_masked = cpsr != 0; }

enum { PIN_EVENTS = 64 };
struct pin_event {
    unsigned port, bit;
    bool high;
    uint32_t ms;
};

static struct {
    struct pin_event pins[PIN_EVENTS];
    unsigned n_pins;
    unsigned cs_frames;           /* P1.21 low edges */
    unsigned spi_bytes;
    unsigned usb_masks, usb_unmasks;
    unsigned unmasked_clears;     /* VICIntEnClr writes while the CPU could take an IRQ */
    unsigned other_pin_writes;    /* writes to pins other than P1.21 and the reset line under test */
    uint32_t vic_enable;
    uint32_t ms;
    char log[256];
} bus;

static unsigned reset_port, reset_bit;

uint32_t reg_read(uint32_t addr)
{
    if (addr == R_S0_SPSR)
        return 0x80u;             /* SPIF: every byte completes at once */
    if (addr == R_S0_SPDR)
        return 0xffu;             /* nothing drives MISO */
    if (addr == R_VIC_IntEnable)
        return bus.vic_enable;
    return 0;
}

static void pin_write(uint32_t value, bool high, unsigned port)
{
    for (unsigned bit = 0; bit < 32; ++bit) {
        if ((value & (1u << bit)) == 0)
            continue;
        if (port == 1 && bit == 21) {
            bus.cs_frames += !high;
            continue;
        }
        if (port == reset_port && bit == reset_bit) {
            if (bus.n_pins < PIN_EVENTS)
                bus.pins[bus.n_pins++] = (struct pin_event){port, bit, high, bus.ms};
            continue;
        }
        ++bus.other_pin_writes;
    }
}

void reg_write(uint32_t addr, uint32_t value)
{
    if (addr == R_S0_SPDR) {
        ++bus.spi_bytes;
    } else if (addr == R_VIC_IntEnClr) {
        bus.usb_masks += (value >> PORT_IRQ_USB) & 1u;
        bus.unmasked_clears += !cpu_masked;
        bus.vic_enable &= ~value;
    } else if (addr == R_VIC_IntEnable) {
        bus.usb_unmasks += (value >> PORT_IRQ_USB) & 1u;
        bus.vic_enable |= value;
    } else if (addr >= R_FIO0SET && addr < R_FIO0SET + 5u * 0x20u) {
        const uint32_t off = addr - R_FIO0SET;
        if (off % 0x20u == 0)
            pin_write(value, true, off / 0x20u);
        else if (off % 0x20u == R_FIO0CLR - R_FIO0SET)
            pin_write(value, false, off / 0x20u);
    }
}

static uint32_t fake_now(void) { return bus.ms++; }
static void fake_log(const char *text) { strncat(bus.log, text, sizeof bus.log - strlen(bus.log) - 1); }

static bool run(uint8_t hw_rev, unsigned port, unsigned bit, bool usb_enabled)
{
    memset(&bus, 0, sizeof bus);
    bus.vic_enable = usb_enabled ? 1u << PORT_IRQ_USB : 0;
    reset_port = port;
    reset_bit = bit;
    return port_wifi_start(hw_rev, fake_now, fake_log);
}

/* Revision 5: reset on P2.7, low for 30 ms then high; the resident probe retries for about one second, then the start line follows. */
static void test_revision_5_no_module(void)
{
    CHECK(!run(5, 2, 7, true));
    CHECK_EQ_INT(2, bus.n_pins);
    CHECK(!bus.pins[0].high && bus.pins[1].high);
    CHECK(bus.pins[1].ms - bus.pins[0].ms >= 30);
    CHECK_EQ_STR("wifi: module not running, loading its firmware\n", bus.log);
    CHECK(bus.cs_frames > 100);   /* handshake frames until the 1000 ms limit */
    CHECK(bus.ms >= 1000);
    CHECK_EQ_INT(0, bus.other_pin_writes);
    CHECK_EQ_INT(bus.cs_frames, bus.usb_masks);
    CHECK_EQ_INT(bus.usb_masks, bus.usb_unmasks);
    CHECK_EQ_INT(0, bus.unmasked_clears);   /* each frame's USB mask ran with the CPU's IRQ masked */
    CHECK(!cpu_masked);                     /* and the CPU mask was lifted again */
    CHECK(bus.vic_enable == 1u << PORT_IRQ_USB);
}

/* Revision 8: reset on P1.19, no probe and no line, a single ping frame. */
static void test_revision_8_no_module(void)
{
    CHECK(!run(8, 1, 19, false));
    CHECK_EQ_INT(2, bus.n_pins);
    CHECK(!bus.pins[0].high && bus.pins[1].high);
    CHECK_EQ_STR("", bus.log);
    CHECK_EQ_INT(1, bus.cs_frames);
    CHECK_EQ_INT(2, bus.spi_bytes);
    CHECK_EQ_INT(0, bus.other_pin_writes);
    CHECK_EQ_INT(0, bus.usb_masks);   /* USB not enabled: nothing to mask or restore */
    CHECK_EQ_INT(0, bus.usb_unmasks);
}

/* Revision 6 is the last on P2.7; 7 is the first on P1.19. */
static void test_reset_line_boundary(void)
{
    (void)run(6, 2, 7, false);
    CHECK_EQ_INT(2, bus.n_pins);
    CHECK_EQ_INT(0, bus.other_pin_writes);
    (void)run(7, 1, 19, false);
    CHECK_EQ_INT(2, bus.n_pins);
    CHECK_EQ_INT(0, bus.other_pin_writes);
}

int main(void)
{
    RUN(test_revision_5_no_module);
    RUN(test_revision_8_no_module);
    RUN(test_reset_line_boundary);
    return test_report("port_wifi");
}
