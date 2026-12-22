/* SPDX-License-Identifier: GPL-3.0-or-later */
/* LPC2387/88 register addresses used by the port layer, and volatile 8/32-bit accessors.
 * Every R_<name> is the address of <name> in the NXP UM10211 register list. Register behaviour is not described here but where each register is used. */
#ifndef RRC_PORT_LPC23XX_REGS_H
#define RRC_PORT_LPC23XX_REGS_H

#include <stdint.h>

/* ---- system control block ---- */
#define R_SCB_MAMCR 0xe01fc000u
#define R_SCB_MAMTIM 0xe01fc004u
#define R_SCB_MEMMAP 0xe01fc040u
#define R_SCB_PLLCON 0xe01fc080u
#define R_SCB_PLLCFG 0xe01fc084u
#define R_SCB_PLLSTAT 0xe01fc088u
#define R_SCB_PLLFEED 0xe01fc08cu
#define R_SCB_PCON 0xe01fc0c0u
#define R_SCB_PCONP 0xe01fc0c4u
#define R_SCB_CCLKCFG 0xe01fc104u
#define R_SCB_USBCLKCFG 0xe01fc108u
#define R_SCB_CLKSRCSEL 0xe01fc10cu
#define R_SCB_EXTINT 0xe01fc140u
#define R_SCB_EXTMODE 0xe01fc148u
#define R_SCB_EXTPOLAR 0xe01fc14cu
#define R_SCB_RSID 0xe01fc180u
#define R_SCB_SCS 0xe01fc1a0u
#define R_SCB_PCLKSEL0 0xe01fc1a8u
#define R_SCB_PCLKSEL1 0xe01fc1acu

/* ---- watchdog ---- */
#define R_WDT_WDMOD 0xe0000000u
#define R_WDT_WDTC 0xe0000004u
#define R_WDT_WDFEED 0xe0000008u
#define R_WDT_WDCLKSEL 0xe0000010u

/* ---- timers ---- */
#define R_T0IR 0xe0004000u
#define R_T0TCR 0xe0004004u
#define R_T0TC 0xe0004008u
#define R_T0MCR 0xe0004014u
#define R_T0MR0 0xe0004018u
#define R_T0MR1 0xe000401cu
#define R_T0CCR 0xe0004028u
#define R_T0CR1 0xe0004030u
#define R_T0EMR 0xe000403cu
#define R_T1TCR 0xe0008004u
#define R_T1MCR 0xe0008014u
#define R_T1MR0 0xe0008018u
#define R_T1EMR 0xe000803cu
#define R_T2IR 0xe0070000u
#define R_T2TCR 0xe0070004u
#define R_T2MCR 0xe0070014u
#define R_T2MR0 0xe0070018u
#define R_T3TCR 0xe0074004u   /* TIMER3: used only by the bootloader */
#define R_T3TC 0xe0074008u
#define R_T3PR 0xe007400cu

/* ---- UART blocks: base addresses; offsets in lpc23xx_uart_offsets below ---- */
#define R_U0RBR_THR_DLL 0xe000c000u
#define R_U1RBR_THR_DLL 0xe0010000u
#define R_U2RBR_THR_DLL 0xe0078000u
#define R_U3RBR_THR_DLL 0xe007c000u

/* ---- SPI0 ---- */
#define R_S0_SPCR 0xe0020000u
#define R_S0_SPSR 0xe0020004u
#define R_S0_SPDR 0xe0020008u
#define R_S0_SPCCR 0xe002000cu

/* ---- pin connect block ---- */
#define R_PINCON_PINSEL0 0xe002c000u
#define R_PINCON_PINSEL1 0xe002c004u
#define R_PINCON_PINSEL2 0xe002c008u
#define R_PINCON_PINSEL3 0xe002c00cu
#define R_PINCON_PINSEL4 0xe002c010u
#define R_PINCON_PINSEL7 0xe002c01cu
#define R_PINCON_PINSEL10 0xe002c028u
#define R_PINCON_PINMODE0 0xe002c040u
#define R_PINCON_PINMODE1 0xe002c044u
#define R_PINCON_PINMODE2 0xe002c048u
#define R_PINCON_PINMODE3 0xe002c04cu
#define R_PINCON_PINMODE4 0xe002c050u
#define R_PINCON_PINMODE5 0xe002c054u
#define R_PINCON_PINMODE6 0xe002c058u
#define R_PINCON_PINMODE7 0xe002c05cu
#define R_PINCON_PINMODE8 0xe002c060u
#define R_PINCON_PINMODE9 0xe002c064u

/* ---- legacy GPIO port 1 (bootloader flash chip select; the application uses fast GPIO) ---- */
#define R_GPIO_IOSET1 0xe0028014u
#define R_GPIO_IODIR1 0xe0028018u
#define R_GPIO_IOCLR1 0xe002801cu

/* ---- fast GPIO: port n is at +0x20 * n ---- */
#define R_FIO0DIR 0x3fffc000u
#define R_FIO0PIN 0x3fffc014u
#define R_FIO0SET 0x3fffc018u
#define R_FIO0CLR 0x3fffc01cu

/* ---- ADC ---- */
#define R_AD0_CR 0xe0034000u
#define R_AD0_DR0 0xe0034010u
#define R_AD0_STAT 0xe0034030u

/* ---- RTC ---- */
#define R_RTC_ILR 0xe0024000u
#define R_RTC_CCR 0xe0024008u
#define R_RTC_CIIR 0xe002400cu
#define R_RTC_AMR 0xe0024010u
#define R_RTC_CTIME0 0xe0024014u
#define R_RTC_CTIME1 0xe0024018u
#define R_RTC_CTIME2 0xe002401cu
#define R_RTC_SEC 0xe0024020u
#define R_RTC_MIN 0xe0024024u
#define R_RTC_HOUR 0xe0024028u
#define R_RTC_DOM 0xe002402cu
#define R_RTC_DOW 0xe0024030u
#define R_RTC_DOY 0xe0024034u
#define R_RTC_MONTH 0xe0024038u
#define R_RTC_YEAR 0xe002403cu
#define R_RTC_CISS 0xe0024040u

/* ---- battery RAM (reset reason word) ---- */
#define R_BATTERY_RAM 0xe0084000u

/* ---- I2S ---- */
#define R_I2S_DAO 0xe0088000u
#define R_I2S_DAI 0xe0088004u
#define R_I2S_TXFIFO 0xe0088008u
#define R_I2S_RXFIFO 0xe008800cu
#define R_I2S_STATE 0xe0088010u
#define R_I2S_IRQ 0xe008801cu

/* ---- Ethernet MAC ---- */
#define R_MAC_MAC1 0xffe00000u
#define R_MAC_MAC2 0xffe00004u
#define R_MAC_IPGT 0xffe00008u
#define R_MAC_IPGR 0xffe0000cu
#define R_MAC_CLRT 0xffe00010u
#define R_MAC_MAXF 0xffe00014u
#define R_MAC_SUPP 0xffe00018u
#define R_MAC_MCFG 0xffe00020u
#define R_MAC_MCMD 0xffe00024u
#define R_MAC_MADR 0xffe00028u
#define R_MAC_MWTD 0xffe0002cu
#define R_MAC_MRDD 0xffe00030u
#define R_MAC_MIND 0xffe00034u
#define R_MAC_SA0 0xffe00040u
#define R_MAC_SA1 0xffe00044u
#define R_MAC_SA2 0xffe00048u
#define R_MAC_Command 0xffe00100u
#define R_MAC_Status 0xffe00104u
#define R_MAC_RxDescriptor 0xffe00108u
#define R_MAC_RxStatus 0xffe0010cu
#define R_MAC_RxDescriptorNumber 0xffe00110u
#define R_MAC_RxProduceIndex 0xffe00114u
#define R_MAC_RxConsumeIndex 0xffe00118u
#define R_MAC_TxDescriptor 0xffe0011cu
#define R_MAC_TxStatus 0xffe00120u
#define R_MAC_TxDescriptorNumber 0xffe00124u
#define R_MAC_TxProduceIndex 0xffe00128u
#define R_MAC_TxConsumeIndex 0xffe0012cu
#define R_MAC_RxFilterCtrl 0xffe00200u
#define R_MAC_IntClear 0xffe00fe8u
#define R_MAC_RSV 0xffe00160u
#define R_MAC_IntStatus 0xffe00fe0u
#define R_MAC_Module_ID 0xffe00ffcu

/* ---- USB device controller ---- */
#define R_USB_DevIntSt 0xffe0c200u
#define R_USB_DevIntEn 0xffe0c204u
#define R_USB_DevIntClr 0xffe0c208u
#define R_USB_CmdCode 0xffe0c210u
#define R_USB_CmdData 0xffe0c214u
#define R_USB_RxData 0xffe0c218u
#define R_USB_TxData 0xffe0c21cu
#define R_USB_RxPLen 0xffe0c220u
#define R_USB_TxPLen 0xffe0c224u
#define R_USB_Ctrl 0xffe0c228u
#define R_USB_EpIntSt 0xffe0c230u
#define R_USB_EpIntEn 0xffe0c234u
#define R_USB_EpIntClr 0xffe0c238u
#define R_USB_ReEp 0xffe0c244u
#define R_USB_EpInd 0xffe0c248u
#define R_USB_MaxPSize 0xffe0c24cu
#define R_USB_ClkCtrl 0xffe0cff4u
#define R_USB_ClkSt 0xffe0cff8u

/* ---- vectored interrupt controller ---- */
#define R_VIC_IntSelect 0xfffff00cu
#define R_VIC_IntEnable 0xfffff010u
#define R_VIC_IntEnClr 0xfffff014u
#define R_VIC_VectAddr0 0xfffff100u
#define R_VIC_VectPriority0 0xfffff200u
#define R_VIC_Address 0xffffff00u

/* UART register offsets from the block base. */
enum {
    UART_OFF_RBR_THR_DLL = 0x00,
    UART_OFF_IER_DLM = 0x04,
    UART_OFF_IIR_FCR = 0x08,
    UART_OFF_LCR = 0x0c,
    UART_OFF_LSR = 0x14,
    UART_OFF_FDR = 0x28
};

static inline uint32_t reg_read(uint32_t addr) { return *(volatile uint32_t *)(uintptr_t)addr; }
static inline void reg_write(uint32_t addr, uint32_t value) { *(volatile uint32_t *)(uintptr_t)addr = value; }
static inline void reg_or(uint32_t addr, uint32_t bits) { reg_write(addr, reg_read(addr) | bits); }
static inline void reg_clear(uint32_t addr, uint32_t bits) { reg_write(addr, reg_read(addr) & ~bits); }
static inline uint8_t reg_read8(uint32_t addr) { return *(volatile uint8_t *)(uintptr_t)addr; }
static inline void reg_write8(uint32_t addr, uint8_t value) { *(volatile uint8_t *)(uintptr_t)addr = value; }

#endif
