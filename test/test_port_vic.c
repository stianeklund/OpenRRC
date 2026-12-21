/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for src/port/lpc2387/port_vic.c against a fake VIC and a model of the CPU's interrupt mask (CPSR I and F): a source is
 * disabled only while the CPU's IRQ is masked, a VIC read follows that write before the mask is lifted, and the caller's CPSR
 * comes back unchanged (an IRQ-mode caller stays masked). */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_vic.h"
#include "test.h"

enum {
    CPSR_I = 0x80,
    CPSR_F = 0x40,
    CPSR_SYS = 0x1f,                    /* main loop: SYS mode, interrupts enabled */
    CPSR_IRQ = 0x12 | CPSR_I,           /* inside an interrupt handler */
    MAX_OPS = 16
};

struct op {
    char kind;       /* 'R' read, 'W' write */
    uint32_t addr;
    uint32_t value;
    bool masked;     /* CPSR I was set when the access ran */
};

static struct {
    uint32_t enable;                    /* VICIntEnable */
    uint32_t vect[PORT_VIC_SOURCES];
    uint32_t priority[PORT_VIC_SOURCES];
    uint32_t cpsr;
    unsigned masks, restores;
    struct op ops[MAX_OPS];
    unsigned n_ops;
} vic;

static void fresh(uint32_t cpsr, uint32_t enabled)
{
    memset(&vic, 0, sizeof vic);
    vic.cpsr = cpsr;
    vic.enable = enabled;
}

static void record(char kind, uint32_t addr, uint32_t value)
{
    if (vic.n_ops < MAX_OPS)
        vic.ops[vic.n_ops] = (struct op){ kind, addr, value, (vic.cpsr & CPSR_I) != 0 };
    ++vic.n_ops;
}

static bool in_block(uint32_t addr, uint32_t base) { return addr >= base && addr < base + 4u * PORT_VIC_SOURCES; }

uint32_t reg_read(uint32_t addr)
{
    uint32_t value = 0;
    if (addr == R_VIC_IntEnable)
        value = vic.enable;
    else if (in_block(addr, R_VIC_VectAddr0))
        value = vic.vect[(addr - R_VIC_VectAddr0) / 4u];
    else
        CHECK(false);
    record('R', addr, value);
    return value;
}

void reg_write(uint32_t addr, uint32_t value)
{
    record('W', addr, value);
    if (addr == R_VIC_IntEnClr)
        vic.enable &= ~value;
    else if (addr == R_VIC_IntEnable)
        vic.enable |= value;
    else if (in_block(addr, R_VIC_VectAddr0))
        vic.vect[(addr - R_VIC_VectAddr0) / 4u] = value;
    else if (in_block(addr, R_VIC_VectPriority0))
        vic.priority[(addr - R_VIC_VectPriority0) / 4u] = value;
    else
        CHECK(false);
}

uint32_t port_cpu_irq_fiq_mask(void)
{
    const uint32_t old = vic.cpsr;
    vic.cpsr |= CPSR_I | CPSR_F;
    ++vic.masks;
    return old;
}

void port_cpu_irq_fiq_restore(uint32_t cpsr)
{
    vic.cpsr = cpsr;
    ++vic.restores;
}

static void check_op(unsigned i, char kind, uint32_t addr, uint32_t value, bool masked)
{
    CHECK(i < vic.n_ops && i < MAX_OPS);
    if (i >= vic.n_ops || i >= MAX_OPS)
        return;
    CHECK_EQ_INT(kind, vic.ops[i].kind);
    CHECK_EQ_INT(addr, vic.ops[i].addr);
    CHECK_EQ_INT(value, vic.ops[i].value);
    CHECK_EQ_INT(masked, vic.ops[i].masked);
}

/* Read, clear and read back, all with the CPU masked; the caller's CPSR comes back. */
static void check_masked_disable(uint32_t enabled_before, uint32_t cleared)
{
    check_op(0, 'R', R_VIC_IntEnable, enabled_before, true);
    check_op(1, 'W', R_VIC_IntEnClr, cleared, true);
    check_op(2, 'R', R_VIC_IntEnable, enabled_before & ~cleared, true);
}

static void dummy_isr(void) {}

static void test_disable_masks_the_cpu_around_the_clear(void)
{
    const uint32_t i2s = 1u << PORT_IRQ_I2S, usb = 1u << PORT_IRQ_USB, timer2 = 1u << PORT_IRQ_TIMER2;

    fresh(CPSR_SYS, i2s | usb | timer2);
    CHECK_EQ_INT(i2s, port_vic_disable(i2s));
    CHECK_EQ_INT(usb | timer2, vic.enable);
    CHECK_EQ_INT(3, vic.n_ops);
    check_masked_disable(i2s | usb | timer2, i2s);
    CHECK_EQ_INT(1, vic.masks);
    CHECK_EQ_INT(1, vic.restores);
    CHECK_EQ_INT(CPSR_SYS, vic.cpsr);   /* IRQs enabled again for the main loop */
}

/* Only the enabled ones among the requested sources are cleared and returned (sie_begin and the Wi-Fi bus lock restore them). */
static void test_disable_returns_the_enabled_subset(void)
{
    const uint32_t usb = 1u << PORT_IRQ_USB, uart0 = 1u << PORT_IRQ_UART0;

    fresh(CPSR_SYS, usb | uart0);
    CHECK_EQ_INT(usb, port_vic_disable(usb | (1u << PORT_IRQ_I2S)));
    CHECK_EQ_INT(uart0, vic.enable);
    check_masked_disable(usb | uart0, usb);

    fresh(CPSR_SYS, usb | uart0);   /* all sources, as around an IAP call */
    CHECK_EQ_INT(usb | uart0, port_vic_disable(0xffffffffu));
    CHECK_EQ_INT(0, vic.enable);
    check_masked_disable(usb | uart0, usb | uart0);
    CHECK_EQ_INT(CPSR_SYS, vic.cpsr);
}

static void test_disable_of_a_disabled_source_writes_nothing(void)
{
    fresh(CPSR_SYS, 1u << PORT_IRQ_UART0);
    CHECK_EQ_INT(0, port_vic_disable(1u << PORT_IRQ_USB));
    CHECK_EQ_INT(1, vic.n_ops);
    check_op(0, 'R', R_VIC_IntEnable, 1u << PORT_IRQ_UART0, true);
    CHECK_EQ_INT(1u << PORT_IRQ_UART0, vic.enable);
    CHECK_EQ_INT(CPSR_SYS, vic.cpsr);
}

/* The SIE helpers also run in the USB interrupt: the CPU must stay masked there after the disable. */
static void test_disable_in_irq_mode_keeps_the_cpu_masked(void)
{
    const uint32_t usb = 1u << PORT_IRQ_USB;

    fresh(CPSR_IRQ, usb);
    CHECK_EQ_INT(usb, port_vic_disable(usb));
    check_masked_disable(usb, usb);
    CHECK_EQ_INT(CPSR_IRQ, vic.cpsr);
}

/* port_vic_enable(false) is the audio lock's and the USB lock's path; enabling needs no CPU mask. */
static void test_enable_false_takes_the_masked_path(void)
{
    const uint32_t i2s = 1u << PORT_IRQ_I2S;

    fresh(CPSR_SYS, i2s);
    port_vic_enable(PORT_IRQ_I2S, false);
    CHECK_EQ_INT(0, vic.enable);
    CHECK_EQ_INT(3, vic.n_ops);
    check_masked_disable(i2s, i2s);
    CHECK_EQ_INT(CPSR_SYS, vic.cpsr);

    fresh(CPSR_SYS, 0);
    vic.vect[PORT_IRQ_I2S] = 0x1234u;
    port_vic_enable(PORT_IRQ_I2S, true);
    CHECK_EQ_INT(i2s, vic.enable);
    CHECK_EQ_INT(0, vic.masks);

    fresh(CPSR_SYS, 0);   /* no handler installed: enabling is ignored */
    port_vic_enable(PORT_IRQ_I2S, true);
    CHECK_EQ_INT(0, vic.enable);

    fresh(CPSR_SYS, 0xffffffffu);   /* out of range: nothing touched */
    port_vic_enable(PORT_VIC_SOURCES, false);
    CHECK_EQ_INT(0, vic.n_ops);
    CHECK_EQ_INT(0, vic.masks);
}

/* A re-install finds the source enabled: it is cleared under the CPU mask before the vector changes. */
static void test_install_clears_masked_then_enables(void)
{
    const uint32_t uart0 = 1u << PORT_IRQ_UART0;
    const uint32_t isr = (uint32_t)(uintptr_t)dummy_isr;

    fresh(CPSR_SYS, uart0);
    vic.vect[PORT_IRQ_UART0] = 0x1234u;
    CHECK(port_vic_install(PORT_IRQ_UART0, dummy_isr, 3));
    CHECK_EQ_INT(6, vic.n_ops);
    check_masked_disable(uart0, uart0);
    check_op(3, 'W', R_VIC_VectAddr0 + 4u * PORT_IRQ_UART0, isr, false);
    check_op(4, 'W', R_VIC_VectPriority0 + 4u * PORT_IRQ_UART0, 3, false);
    check_op(5, 'W', R_VIC_IntEnable, uart0, false);
    CHECK_EQ_INT(uart0, vic.enable);
    CHECK_EQ_INT(3, vic.priority[PORT_IRQ_UART0]);
    CHECK_EQ_INT(CPSR_SYS, vic.cpsr);

    fresh(CPSR_SYS, 0);
    CHECK(!port_vic_install(PORT_VIC_SOURCES, dummy_isr, 3));
    CHECK_EQ_INT(0, vic.n_ops);
}

int main(void)
{
    RUN(test_disable_masks_the_cpu_around_the_clear);
    RUN(test_disable_returns_the_enabled_subset);
    RUN(test_disable_of_a_disabled_source_writes_nothing);
    RUN(test_disable_in_irq_mode_keeps_the_cpu_masked);
    RUN(test_enable_false_takes_the_masked_path);
    RUN(test_install_clears_masked_then_enables);
    return test_report("port_vic");
}
