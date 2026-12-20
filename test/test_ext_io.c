/* SPDX-License-Identifier: GPL-3.0-or-later */
/* External I/O inputs: EINT ISRs, queues, report message, DTMF strobe. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fw_serial_vectors.h"
#include "io/ext_io.h"
#include "test.h"

struct mock {
    uint8_t byte1, byte0;
    bool rising[4];
    bool int_pending[4];
    int clears[4];
    bool installed[4];
    bool install_ok;
    bool edge_rising_first[4];
    bool enabled[4];
    uint8_t sent[40][3];
    int sent_count;
    char log[512];
};

static uint8_t m_b1(void *c) { return ((struct mock *)c)->byte1; }
static uint8_t m_b0(void *c) { return ((struct mock *)c)->byte0; }
static bool m_pol(void *c, unsigned n) { return ((struct mock *)c)->rising[n]; }
static void m_setpol(void *c, unsigned n, bool r) { ((struct mock *)c)->rising[n] = r; }
static void m_clear(void *c, unsigned n) { ((struct mock *)c)->clears[n]++; }
static void m_edge(void *c, unsigned n, bool first)
{
    struct mock *m = c;
    m->edge_rising_first[n] = first;
    m->rising[n] = first;
}
static bool m_install(void *c, unsigned n)
{
    struct mock *m = c;
    m->installed[n] = true;
    return m->install_ok;
}
static void m_en(void *c, unsigned n, bool e) { ((struct mock *)c)->enabled[n] = e; }
static void m_send(void *c, const uint8_t d[3])
{
    struct mock *m = c;
    memcpy(m->sent[m->sent_count++], d, 3);
}
static void m_log(void *c, uint8_t tag, const char *l)
{
    (void)tag;
    struct mock *m = c;
    strncat(m->log, l, sizeof m->log - strlen(m->log) - 1);
}

static void setup(struct mock *m, struct ext_io *e)
{
    memset(m, 0, sizeof *m);
    m->install_ok = true;
    struct ext_io_hal hal = { m, m_b1, m_b0, m_pol, m_setpol, m_clear, m_edge, m_install, m_en, m_send, m_log };
    ext_io_init(e, &hal);
}

static void test_enable(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);

    CHECK(!ext_io_enable_line(&e, EXT_IO_IN0, 0));       /* program mode 0: nothing installed */
    CHECK(!m.installed[0]);

    m.byte1 = EXT_IO_FIO2PIN1_IN0;                       /* pin high: wait for the falling edge */
    CHECK(ext_io_enable_line(&e, EXT_IO_IN0, 3));
    CHECK(m.installed[0]);
    CHECK(!m.edge_rising_first[0]);

    m.byte1 = 0;                                         /* pin low: wait for the rising edge */
    CHECK(ext_io_enable_line(&e, EXT_IO_IN1, 3));
    CHECK(m.installed[1] && m.edge_rising_first[1]);
    CHECK(ext_io_enable_line(&e, EXT_IO_IN2, 1));
    CHECK(m.installed[3] && m.edge_rising_first[3]);     /* IN2 is EINT3 */

    m.install_ok = false;
    CHECK(!ext_io_enable_line(&e, EXT_IO_IN0, 3));
}

static void test_isr_and_report(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);
    e.debug_level = 3;

    /* IN0 rises: polarity was "rising", becomes "falling" */
    m.rising[0] = true;
    ext_io_isr(&e, EXT_IO_IN0);
    CHECK_EQ_STR("extio: EINT0 high\n", m.log);   /* OpenRRC wording, not v2.95 */
    CHECK(!m.rising[0]);
    CHECK_EQ_INT(1, e.level[EXT_IO_IN0]);
    CHECK_EQ_INT(1, m.clears[0]);

    m.log[0] = 0;
    ext_io_isr(&e, EXT_IO_IN0);                          /* falls */
    CHECK_EQ_STR("extio: EINT0 low\n", m.log);
    CHECK(m.rising[0]);
    CHECK_EQ_INT(0, e.level[EXT_IO_IN0]);

    m.log[0] = 0;
    m.rising[1] = true;
    ext_io_isr(&e, EXT_IO_IN1);
    CHECK_EQ_STR("extio: EINT1 high\n", m.log);
    m.log[0] = 0;
    m.rising[3] = false;
    ext_io_isr(&e, EXT_IO_IN2);
    CHECK_EQ_STR("extio: EINT3 low\n", m.log);
    CHECK_EQ_INT(1, m.clears[3]);
    m.log[0] = 0;
    m.rising[3] = true;
    ext_io_isr(&e, EXT_IO_IN2);
    CHECK_EQ_STR("extio: EINT3 high\n", m.log);

    /* below debug level 3 the ISR is silent */
    e.debug_level = 2;
    m.log[0] = 0;
    ext_io_isr(&e, EXT_IO_IN1);
    CHECK_EQ_STR("", m.log);

    /* report: all queues drained one value per call, message order IN1 IN2 IN0 */
    e.debug_level = 1;
    m.log[0] = 0;
    CHECK(ext_io_send_inputs(&e, false, 1, 0));
    CHECK_EQ_INT(1, m.sent_count);
    CHECK_EQ_INT(1, m.sent[0][0]);   /* IN1: high */
    CHECK_EQ_INT(0, m.sent[0][1]);   /* IN2: low (first of its two) */
    CHECK_EQ_INT(1, m.sent[0][2]);   /* IN0: high (first of its two) */
    char expect[64];
    snprintf(expect, sizeof expect, "extio: inputs sent, IN1=%d IN2=%d IN0=%d\n", 1, 0, 1);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(expect, m.log);

    CHECK(ext_io_send_inputs(&e, false, 1, 0));
    CHECK_EQ_INT(0, m.sent[1][0]);   /* IN1 second event: the low edge queued by the extra ISR call */
    CHECK_EQ_INT(1, m.sent[1][1]);
    CHECK_EQ_INT(0, m.sent[1][2]);

    /* nothing left: no message; the last values stay in the report */
    CHECK(!ext_io_send_inputs(&e, false, 1, 0));
    CHECK_EQ_INT(2, m.sent_count);
}

static void test_gating_program_mode_zero(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);
    m.rising[0] = m.rising[1] = m.rising[3] = true;
    ext_io_isr(&e, EXT_IO_IN0);
    ext_io_isr(&e, EXT_IO_IN1);
    ext_io_isr(&e, EXT_IO_IN2);

    /* program mode 0 discards IN1 only */
    CHECK(ext_io_send_inputs(&e, false, 0, 0));
    CHECK_EQ_INT(0xff, m.sent[0][0]);   /* IN1 keeps its initial report value */
    CHECK_EQ_INT(1, m.sent[0][1]);
    CHECK_EQ_INT(1, m.sent[0][2]);
    CHECK_EQ_INT(0, e.ring[EXT_IO_IN1].write);
}

static void test_gating_keyer_and_in0_mode(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);
    m.rising[0] = m.rising[1] = m.rising[3] = true;
    ext_io_isr(&e, EXT_IO_IN0);
    ext_io_isr(&e, EXT_IO_IN1);
    ext_io_isr(&e, EXT_IO_IN2);

    /* keyer on and IN0 mode set: all three queues are discarded, nothing sent */
    CHECK(!ext_io_send_inputs(&e, true, 2, 1));
    CHECK_EQ_INT(0, m.sent_count);
    CHECK_EQ_INT(e.ring[EXT_IO_IN0].write, e.ring[EXT_IO_IN0].read);
    CHECK_EQ_INT(0, e.ring[EXT_IO_IN1].write);
    CHECK_EQ_INT(0, e.ring[EXT_IO_IN2].write);

    /* keyer on, IN0 free: only IN0 is reported (IN1/IN2 keep their initial 0xff) */
    ext_io_isr(&e, EXT_IO_IN0);
    ext_io_isr(&e, EXT_IO_IN1);
    CHECK(ext_io_send_inputs(&e, true, 2, 0));
    CHECK_EQ_INT(0xff, m.sent[0][0]);
    CHECK_EQ_INT(0xff, m.sent[0][1]);
    CHECK_EQ_INT(0, m.sent[0][2]);   /* IN0 polarity flipped to falling by the first ISR round */
}

static void test_ring_capacity_and_manual(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);
    e.debug_level = 1;

    /* 24 entries fit; the 25th is dropped (index wraps at 25) */
    for (int i = 0; i < 30; ++i) {
        m.rising[0] = (i & 1) == 0;
        ext_io_isr(&e, EXT_IO_IN0);
    }
    int popped = 0;
    while (ext_io_send_inputs(&e, false, 1, 0)) {
        ++popped;
    }
    CHECK_EQ_INT(24, popped);

    /* manual queueing stores masked pin bits */
    m.log[0] = 0;
    m.byte1 = EXT_IO_FIO2PIN1_IN1 | EXT_IO_FIO2PIN1_IN2;
    ext_io_queue_manually(&e);
    char expect[64];
    snprintf(expect, sizeof expect, "extio: inputs read, IN1=%d IN2=%d IN0=%d\n", 8, 0x20, 0);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(expect, m.log);
    m.sent_count = 0;
    CHECK(ext_io_send_inputs(&e, false, 1, 0));
    CHECK_EQ_INT(8, m.sent[0][0]);
    CHECK_EQ_INT(0x20, m.sent[0][1]);
    CHECK_EQ_INT(0, m.sent[0][2]);

    /* reset empties everything */
    ext_io_queue_manually(&e);
    ext_io_reset_queues(&e);
    CHECK(!ext_io_send_inputs(&e, false, 1, 0));
}

static void test_input_levels_are_read_live(void)
{
    struct mock m;
    struct ext_io e;

    setup(&m, &e);
    CHECK(!ext_io_input_high(&e, EXT_IO_IN0) && !ext_io_input_high(&e, EXT_IO_IN1) && !ext_io_input_high(&e, EXT_IO_IN2));
    m.byte1 = EXT_IO_FIO2PIN1_IN1 | EXT_IO_FIO2PIN1_IN2;
    CHECK(!ext_io_input_high(&e, EXT_IO_IN0));
    CHECK(ext_io_input_high(&e, EXT_IO_IN1));
    CHECK(ext_io_input_high(&e, EXT_IO_IN2));
    CHECK(!ext_io_input_high(&e, EXT_IO_LINE_COUNT));
}

static void test_dtmf(void)
{
    struct mock m;
    struct ext_io e;
    setup(&m, &e);

    CHECK(ext_io_dtmf_enable(&e));
    CHECK(m.installed[2] && m.edge_rising_first[2]);
    CHECK_EQ_INT(0, ext_io_dtmf_pop(&e));

    for (unsigned n = 0; n < 16; ++n) {
        m.byte0 = (uint8_t)(0xf0u | n);                  /* high nibble ignored */
        ext_io_dtmf_isr(&e);
    }
    CHECK_EQ_INT(16, m.clears[2]);
    for (unsigned n = 0; n < 16; ++n) {
        CHECK_EQ_INT(FW_DTMF_TABLE[n], ext_io_dtmf_pop(&e));
        CHECK(m.enabled[2]);
    }
    CHECK_EQ_INT(0, ext_io_dtmf_pop(&e));

    /* 32 slots, the rest are dropped */
    m.byte0 = 1;
    for (int i = 0; i < 40; ++i) {
        ext_io_dtmf_isr(&e);
    }
    CHECK_EQ_INT(32, e.dtmf_count);
    ext_io_dtmf_drain(&e);
    CHECK_EQ_INT(0, e.dtmf_count);
}

int main(void)
{
    RUN(test_enable);
    RUN(test_isr_and_report);
    RUN(test_gating_program_mode_zero);
    RUN(test_gating_keyer_and_in0_mode);
    RUN(test_ring_capacity_and_manual);
    RUN(test_input_levels_are_read_live);
    RUN(test_dtmf);
    return test_report("ext_io");
}
