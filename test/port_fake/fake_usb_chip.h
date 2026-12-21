/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fake LPC23xx USB device controller shared by the port tests (test_port_usb, test_port_hid): the register accessors of test/port_fake are
 * routed to this model, plus stand-ins for the port units the USB glue calls (watchdog, VIC). Include once per test executable, after
 * "port/lpc2387/lpc23xx_regs.h", "port/lpc2387/port_vic.h" and the headers that declare port_watchdog_feed. */
#ifndef RRC_TEST_FAKE_USB_CHIP_H
#define RRC_TEST_FAKE_USB_CHIP_H

enum {
    DEVINT_CCEMPTY = 0x10,
    DEVINT_CDFULL = 0x20,
    DEVINT_EP_SLOW = 0x04,
    DEVINT_DEV_STAT = 0x08,
    DEVINT_EP_RLZED = 0x100,
    PHYS_COUNT = 32,
    MAX_EVENTS = 512,
    MAX_TX = 64,
    BOOT_REEP = 0x38e38e0f
};

/* ---- fake controller ------------------------------------------------------------------------ */

struct rx_packet {
    bool valid;
    uint8_t data[64];
    size_t len;
};

struct tx_packet {
    unsigned phys;
    size_t len;
    uint8_t data[64];
};

struct sie_event {
    char kind;       /* 'C' command phase, 'W' data write phase */
    uint8_t value;   /* command code or data byte */
};

static struct chip {
    uint32_t dev_int_st, dev_int_en, ep_int_st, ep_int_en, re_ep, ep_ind, ctrl, tx_len, clk_ctrl, pconp, def_vect;
    uint32_t max_packet[PHYS_COUNT];
    uint32_t cmd_data;
    uint8_t current_cmd;
    uint8_t selected;
    uint8_t dev_status;
    uint8_t ep_status[PHYS_COUNT];
    struct rx_packet rx[PHYS_COUNT];
    struct rx_packet rx_next[PHYS_COUNT];   /* second buffer of a double-buffered OUT endpoint: moves up on "clear buffer" */
    size_t rx_words_read;
    uint8_t tx_buf[1024];
    size_t tx_bytes;
    struct tx_packet tx[MAX_TX];
    size_t tx_count;
    struct sie_event events[MAX_EVENTS];
    size_t event_count;
    uint32_t vic_enable;
    unsigned unknown_accesses;
    bool dead;   /* never raises CCEMPTY / CDFULL / EP_RLZED */
} chip;

static void (*usb_isr)(void);
static unsigned usb_isr_priority;
static unsigned eoi_count;
static unsigned watchdog_feeds;

static void event(char kind, uint8_t value)
{
    if (chip.event_count < MAX_EVENTS) {
        chip.events[chip.event_count].kind = kind;
        chip.events[chip.event_count].value = value;
        ++chip.event_count;
    }
}

static void raise(uint32_t flag)
{
    if (!chip.dead) {
        chip.dev_int_st |= flag;
    }
}

static void command_phase(uint8_t cmd)
{
    chip.current_cmd = cmd;
    event('C', cmd);
    if (cmd < PHYS_COUNT) {
        chip.selected = cmd;
    } else if (cmd == 0xfa && chip.tx_count < MAX_TX) {   /* validate buffer: the packet written through TxData goes out */
        struct tx_packet *p = &chip.tx[chip.tx_count++];
        p->phys = chip.selected;
        p->len = chip.tx_len;
        memcpy(p->data, chip.tx_buf, p->len < sizeof p->data ? p->len : sizeof p->data);
    } else if (cmd == 0xf2) {                             /* clear buffer: the received packet is consumed */
        chip.rx[chip.selected] = chip.rx_next[chip.selected];
        chip.rx_next[chip.selected].valid = false;
    }
    raise(DEVINT_CCEMPTY);
}

static void write_phase(uint8_t data)
{
    event('W', data);
    raise(DEVINT_CCEMPTY);
}

static void read_phase(void)
{
    if (chip.current_cmd == 0xfe) {
        chip.cmd_data = chip.dev_status;
    } else if (chip.current_cmd < PHYS_COUNT) {
        chip.cmd_data = chip.ep_status[chip.current_cmd];
    } else {
        chip.cmd_data = 0;
    }
    raise(DEVINT_CDFULL);
}

uint32_t reg_read(uint32_t addr)
{
    switch (addr) {
    case R_USB_DevIntSt: return chip.dev_int_st;
    case R_USB_DevIntEn: return chip.dev_int_en;
    case R_USB_CmdData: chip.dev_int_st &= ~(uint32_t)DEVINT_CDFULL; return chip.cmd_data;
    case R_USB_EpIntSt: return chip.ep_int_st;
    case R_USB_EpIntEn: return chip.ep_int_en;
    case R_USB_ReEp: return chip.re_ep;
    case R_USB_ClkSt: return chip.clk_ctrl;
    case R_USB_RxPLen: {
        const struct rx_packet *p = &chip.rx[((chip.ctrl >> 2) & 15u) * 2u];
        return (chip.ctrl & 1u) != 0 && p->valid ? 0x800u | (uint32_t)p->len : 0;
    }
    case R_USB_RxData: {
        const struct rx_packet *p = &chip.rx[((chip.ctrl >> 2) & 15u) * 2u];
        uint32_t word = 0;
        for (size_t b = 0; b < 4; ++b) {
            const size_t i = chip.rx_words_read * 4 + b;
            word |= (uint32_t)(i < p->len ? p->data[i] : 0) << (8 * b);
        }
        ++chip.rx_words_read;
        return word;
    }
    case R_VIC_IntEnable: return chip.vic_enable;
    case R_SCB_PCONP: return chip.pconp;
    default:
        ++chip.unknown_accesses;
        return 0;
    }
}

void reg_write(uint32_t addr, uint32_t v)
{
    switch (addr) {
    case R_USB_DevIntClr: chip.dev_int_st &= ~v; break;
    case R_USB_DevIntEn: chip.dev_int_en = v; break;
    case R_USB_CmdCode:
        if (((v >> 8) & 0xffu) == 0x05) {
            command_phase((uint8_t)(v >> 16));
        } else if (((v >> 8) & 0xffu) == 0x01) {
            write_phase((uint8_t)(v >> 16));
        } else if (((v >> 8) & 0xffu) == 0x02) {
            read_phase();
        } else {
            ++chip.unknown_accesses;
        }
        break;
    case R_USB_EpIntClr: {
        chip.ep_int_st &= ~v;
        for (unsigned n = 0; n < PHYS_COUNT; ++n) {
            if ((v & (1u << n)) != 0) {
                chip.cmd_data = chip.ep_status[n];   /* clearing an endpoint interrupt latches that endpoint's status */
                raise(DEVINT_CDFULL);
            }
        }
        break;
    }
    case R_USB_EpIntEn: chip.ep_int_en = v; break;
    case R_USB_ReEp: chip.re_ep = v; raise(DEVINT_EP_RLZED); break;
    case R_USB_EpInd: chip.ep_ind = v; break;
    case R_USB_MaxPSize:
        if (chip.ep_ind < PHYS_COUNT) {
            chip.max_packet[chip.ep_ind] = v;
        }
        raise(DEVINT_EP_RLZED);
        break;
    case R_USB_ClkCtrl: chip.clk_ctrl = v; break;
    case R_USB_Ctrl:
        chip.ctrl = v;
        chip.rx_words_read = 0;
        chip.tx_bytes = 0;
        break;
    case R_USB_TxPLen: chip.tx_len = v; break;
    case R_USB_TxData:
        for (size_t b = 0; b < 4 && chip.tx_bytes < sizeof chip.tx_buf; ++b) {
            chip.tx_buf[chip.tx_bytes++] = (uint8_t)(v >> (8 * b));
        }
        break;
    case R_VIC_IntEnable: chip.vic_enable |= v; break;
    case R_VIC_IntEnClr: chip.vic_enable &= ~v; break;
    case R_SCB_PCONP: chip.pconp = v; break;
    default: ++chip.unknown_accesses; break;
    }
}

/* ---- stand-ins for the port units the glue calls -------------------------------------------- */

void port_watchdog_feed(void) { ++watchdog_feeds; }

bool port_vic_install(unsigned irq, void (*isr)(void), unsigned priority)
{
    if (irq == PORT_IRQ_USB) {
        usb_isr = isr;
        usb_isr_priority = priority;
    }
    chip.vic_enable |= 1u << irq;
    return irq < PORT_VIC_SOURCES;
}

void port_vic_enable(unsigned irq, bool enable)
{
    if (enable) {
        chip.vic_enable |= 1u << irq;
    } else {
        chip.vic_enable &= ~(1u << irq);
    }
}

/* The real one also masks the CPU's interrupts around the write; test_port_vic covers that. */
uint32_t port_vic_disable(uint32_t sources)
{
    const uint32_t was = chip.vic_enable & sources;
    chip.vic_enable &= ~was;
    return was;
}

void port_vic_end_of_interrupt(void) { ++eoi_count; }


#endif
