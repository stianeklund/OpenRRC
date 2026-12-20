/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "boot_board.h"

#include <string.h>

#include "port/lpc2387/lpc23xx_regs.h"

/* Bit positions: NXP LPC23xx User Manual (UM10211); pin function codes: the PINSEL function tables. */
enum {
    PCONP_TIM3_UART0_SPI = (1u << 23) | (1u << 3) | (1u << 8),
    PCLKSEL0_FIELDS = (3u << 6) | (3u << 16),   /* PCLK_UART0, PCLK_SPI */
    PCLKSEL0_CCLK = (1u << 6) | (1u << 16),     /* 01 = CCLK */
    PINSEL0_FIELDS = (0xfu << 4) | (3u << 30),  /* P0.2, P0.3, P0.15 */
    PINSEL0_FUNCS = (0x5u << 4) | (3u << 30),   /* TXD0, RXD0, SCK */
    PINSEL1_FIELDS = 0xfu << 2,                 /* P0.17, P0.18 */
    PINSEL1_FUNCS = 0xfu << 2,                  /* MISO, MOSI */
    FLASH_CS = 1u << 20,                        /* P1.20, revision >= 4 */

    U0 = R_U0RBR_THR_DLL,
    LCR_8N1 = 0x03,
    LCR_DLAB = 0x80,
    FCR_ENABLE_RESET = 0x07,
    U0_DLL_38400 = 5,                           /* 4 MHz / (16 x 5 x (1 + 3/10)) = 38461 baud */
    U0_FDR_38400 = (10u << 4) | 3u,             /* MULVAL 10, DIVADDVAL 3 */
    LSR_RDR = 0x01,
    LSR_THRE = 0x20,
    LSR_TEMT = 0x40,

    T3_PRESCALE_MS = 999,                       /* PCLK_TIMER3 = CCLK/4 = 1 MHz (reset selection) */
    TCR_ENABLE = 1,
    TCR_RESET = 2,

    SPCR_MASTER = 0x20,                         /* MSTR; CPHA = CPOL = 0, 8 bit */
    SPCCR_DIV = 8,                              /* SPI clock = PCLK / 8: 500 kHz at PCLK 4 MHz */
    SPSR_SPIF = 0x80,
};

void boot_board_open(struct boot_saved *s)
{
    s->pconp = reg_read(R_SCB_PCONP);
    reg_write(R_SCB_PCONP, s->pconp | PCONP_TIM3_UART0_SPI);   /* registers of an unpowered block cannot be read */
    s->pclksel0 = reg_read(R_SCB_PCLKSEL0);
    s->pinsel0 = reg_read(R_PINCON_PINSEL0);
    s->pinsel1 = reg_read(R_PINCON_PINSEL1);
    s->iodir1 = reg_read(R_GPIO_IODIR1);
    s->u0lcr = reg_read(U0 + UART_OFF_LCR);
    reg_write(U0 + UART_OFF_LCR, s->u0lcr | LCR_DLAB);
    s->u0dll = reg_read(U0 + UART_OFF_RBR_THR_DLL);
    s->u0dlm = reg_read(U0 + UART_OFF_IER_DLM);
    reg_write(U0 + UART_OFF_LCR, s->u0lcr & ~(uint32_t)LCR_DLAB);
    s->u0ier = reg_read(U0 + UART_OFF_IER_DLM);
    s->u0fdr = reg_read(U0 + UART_OFF_FDR);
    s->t3pr = reg_read(R_T3PR);
    s->t3tcr = reg_read(R_T3TCR);
    s->s0spcr = reg_read(R_S0_SPCR);
    s->s0spccr = reg_read(R_S0_SPCCR);

    reg_write(R_SCB_PCLKSEL0, (s->pclksel0 & ~(uint32_t)PCLKSEL0_FIELDS) | PCLKSEL0_CCLK);
    reg_write(R_PINCON_PINSEL0, (s->pinsel0 & ~(uint32_t)PINSEL0_FIELDS) | PINSEL0_FUNCS);
    reg_write(R_PINCON_PINSEL1, (s->pinsel1 & ~(uint32_t)PINSEL1_FIELDS) | PINSEL1_FUNCS);

    reg_write(U0 + UART_OFF_IER_DLM, 0);
    reg_write(U0 + UART_OFF_LCR, LCR_DLAB);
    reg_write(U0 + UART_OFF_RBR_THR_DLL, U0_DLL_38400);
    reg_write(U0 + UART_OFF_IER_DLM, 0);
    reg_write(U0 + UART_OFF_FDR, U0_FDR_38400);
    reg_write(U0 + UART_OFF_LCR, LCR_8N1);
    reg_write(U0 + UART_OFF_IIR_FCR, FCR_ENABLE_RESET);

    reg_write(R_T3TCR, TCR_RESET);
    reg_write(R_T3PR, T3_PRESCALE_MS);
    reg_write(R_T3TCR, TCR_ENABLE);

    reg_write(R_S0_SPCCR, SPCCR_DIV);
    reg_write(R_S0_SPCR, SPCR_MASTER);
    reg_write(R_GPIO_IOSET1, FLASH_CS);                 /* deselected before it becomes an output */
    reg_write(R_GPIO_IODIR1, s->iodir1 | FLASH_CS);
}

void boot_board_close(const struct boot_saved *s)
{
    while (!(reg_read(U0 + UART_OFF_LSR) & LSR_TEMT)) {
        /* the last banner/result bytes leave the shift register */
    }
    while (reg_read(U0 + UART_OFF_LSR) & LSR_RDR)
        (void)reg_read(U0 + UART_OFF_RBR_THR_DLL);      /* drop unread input */

    /* Direction restored; the P1.20 latch stays high (deselected) on purpose. The application makes P1.20 an output in pin stage 0 and sets
     * the latch only in stage 1, so the latch left here is briefly driven onto the flash chip select: high keeps the chip deselected. */
    reg_write(R_GPIO_IODIR1, s->iodir1);

    reg_write(R_S0_SPCR, s->s0spcr);
    reg_write(R_S0_SPCCR, s->s0spccr);

    reg_write(R_T3TCR, TCR_RESET);                      /* clears TC and the prescale counter */
    reg_write(R_T3PR, s->t3pr);
    reg_write(R_T3TCR, s->t3tcr);

    reg_write(U0 + UART_OFF_IIR_FCR, FCR_ENABLE_RESET);
    reg_write(U0 + UART_OFF_IIR_FCR, 0);                /* FIFOs off: the reset value; FCR cannot be read */
    reg_write(U0 + UART_OFF_LCR, LCR_DLAB);
    reg_write(U0 + UART_OFF_RBR_THR_DLL, s->u0dll);
    reg_write(U0 + UART_OFF_IER_DLM, s->u0dlm);
    reg_write(U0 + UART_OFF_LCR, s->u0lcr & ~(uint32_t)LCR_DLAB);
    reg_write(U0 + UART_OFF_IER_DLM, s->u0ier);
    reg_write(U0 + UART_OFF_FDR, s->u0fdr);
    reg_write(U0 + UART_OFF_LCR, s->u0lcr);

    reg_write(R_PINCON_PINSEL1, s->pinsel1);
    reg_write(R_PINCON_PINSEL0, s->pinsel0);
    reg_write(R_SCB_PCLKSEL0, s->pclksel0);
    reg_write(R_SCB_PCONP, s->pconp);
}

/* ---- serial_loader_io ---- */

static void uart_put(void *ctx, uint8_t byte)
{
    (void)ctx;
    while (!(reg_read(U0 + UART_OFF_LSR) & LSR_THRE)) {
        /* at most one FIFO's worth of characters (16 x 260 us) */
    }
    reg_write(U0 + UART_OFF_RBR_THR_DLL, byte);
}

static int uart_get(void *ctx)
{
    (void)ctx;
    if (!(reg_read(U0 + UART_OFF_LSR) & LSR_RDR))
        return -1;
    return (int)(reg_read(U0 + UART_OFF_RBR_THR_DLL) & 0xffu);
}

static uint32_t timer_ms(void *ctx)
{
    (void)ctx;
    return reg_read(R_T3TC);
}

void boot_board_io(struct serial_loader_io *io)
{
    *io = (struct serial_loader_io){NULL, uart_put, uart_get, timer_ms};
}

/* ---- spi_flash_hal ---- */

static void flash_select(void *ctx, bool asserted)
{
    (void)ctx;
    reg_write(asserted ? R_GPIO_IOCLR1 : R_GPIO_IOSET1, FLASH_CS);
}

static void spi_exchange(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    for (size_t i = 0; i < len; ++i) {
        reg_write(R_S0_SPDR, buf[i]);
        while (!(reg_read(R_S0_SPSR) & SPSR_SPIF)) {
            /* 8 bit times at 500 kHz */
        }
        buf[i] = (uint8_t)reg_read(R_S0_SPDR);   /* SPSR then SPDR read clears SPIF */
    }
}

void boot_board_flash_hal(struct spi_flash_hal *hal)
{
    *hal = (struct spi_flash_hal){NULL, NULL, flash_select, spi_exchange, NULL, NULL};
}

/* ---- app_install_hal ---- */

enum { IAP_ROM_ENTRY = 0x7ffffff1u };

/* Interrupts stay masked throughout the bootloader, so VICIntEnable is not touched here. */
static void boot_iap_call(void *ctx, uint32_t frame[IAP_FRAME_WORDS])
{
    (void)ctx;
    register uint32_t *command_reg __asm__("r0") = frame;
    register uint32_t *result_reg __asm__("r1") = frame;
    register uint32_t entry_reg __asm__("r4") = IAP_ROM_ENTRY;
    __asm__ volatile("mov lr, pc\n\tbx r4"
                     : "+r"(command_reg), "+r"(result_reg), "+r"(entry_reg)
                     :
                     : "r2", "r3", "r12", "lr", "memory", "cc");
}

static void internal_flash_read(void *ctx, uint32_t addr, uint8_t *dst, size_t len)
{
    (void)ctx;
    if (addr < BOOT_APP_BASE || addr > FLASH_MAP_USER_END || len > FLASH_MAP_USER_END - addr) {
        memset(dst, 0xff, len);
        return;
    }
    memcpy(dst, (const void *)(uintptr_t)addr, len);
}

void boot_board_install_hal(struct app_install_hal *hal, uint32_t ram_words[APP_INSTALL_BLOCK_SIZE / 4])
{
    *hal = (struct app_install_hal){
        NULL,
        {NULL, boot_iap_call},
        internal_flash_read,
        (uint8_t *)ram_words,
        (uint32_t)(uintptr_t)ram_words,
        APP_INSTALL_CCLK_KHZ,
    };
}
