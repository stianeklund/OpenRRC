/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Speech record / play over a modelled 25-series flash. */
#include "audio/speech.h"

#include <stdio.h>
#include <string.h>

#include "audio/audio_dsp.h"
#include "test.h"

/* ---- flash model: 64 KB, byte program (AND), 4 KB erase, busy for a few status reads ---- */

enum { FLASH_SIZE = 0x10000 };

struct flash_model {
    uint8_t mem[FLASH_SIZE];
    bool selected;
    uint8_t cmd;
    uint32_t addr;
    bool wel;
    uint8_t status_protect;
    unsigned busy_reads;      /* status reads that still report busy */
    unsigned program_count;
    unsigned erase_count;
    unsigned wren_count;
    unsigned wrdi_count;
    bool ewsr_seen;
    int exchanges_in_txn;
    uint32_t read_ptr;
};

static void m_select(void *c, bool on)
{
    struct flash_model *m = c;
    m->selected = on;
    if (on) {
        m->exchanges_in_txn = 0;
        m->cmd = 0;
    }
}

static void m_exchange(void *c, uint8_t *buf, size_t len)
{
    struct flash_model *m = c;
    if (m->exchanges_in_txn++ > 0) {
        /* second exchange of a read: stream data */
        for (size_t i = 0; i < len; ++i)
            buf[i] = m->mem[(m->read_ptr++) % FLASH_SIZE];
        return;
    }
    m->cmd = buf[0];
    switch (m->cmd) {
    case SPI_FLASH_CMD_RDSR:
        buf[1] = (uint8_t)(m->status_protect | (m->busy_reads != 0 ? SPI_FLASH_STATUS_BUSY : 0));
        if (m->busy_reads != 0)
            --m->busy_reads;
        break;
    case SPI_FLASH_CMD_WREN:
        m->wel = true;
        ++m->wren_count;
        break;
    case SPI_FLASH_CMD_WRDI:
        m->wel = false;
        ++m->wrdi_count;
        break;
    case SPI_FLASH_CMD_EWSR:
        m->ewsr_seen = true;
        break;
    case SPI_FLASH_CMD_WRSR:
        if (m->ewsr_seen)
            m->status_protect = buf[1];
        m->ewsr_seen = false;
        break;
    case SPI_FLASH_CMD_READ:
        m->read_ptr = ((uint32_t)buf[1] << 16) | ((uint32_t)buf[2] << 8) | buf[3];
        break;
    case SPI_FLASH_CMD_PROGRAM_BYTE:
        m->addr = ((uint32_t)buf[1] << 16) | ((uint32_t)buf[2] << 8) | buf[3];
        if (m->wel && m->status_protect == 0) {
            m->mem[m->addr % FLASH_SIZE] &= buf[4];
            m->busy_reads = 2;
            ++m->program_count;
        }
        m->wel = false;
        break;
    case SPI_FLASH_CMD_SECTOR_ERASE_4K:
        m->addr = ((uint32_t)buf[1] << 16) | ((uint32_t)buf[2] << 8) | buf[3];
        if (m->wel && m->status_protect == 0) {
            memset(&m->mem[(m->addr & ~0xfffu) % FLASH_SIZE], 0xff, SPI_FLASH_SECTOR_SIZE);
            m->busy_reads = 3;
            ++m->erase_count;
        }
        m->wel = false;
        break;
    default:
        break;
    }
}

static struct flash_model model;
static struct spi_flash flash;
static struct speech sp;
static char log_text[256];
static unsigned irq_masks, irq_unmasks;

static void h_log(void *c, uint8_t tag, const char *t)
{
    (void)tag;
    (void)c;
    strncat(log_text, t, sizeof log_text - strlen(log_text) - 1);
}
static void h_mask(void *c, bool masked)
{
    (void)c;
    if (masked)
        ++irq_masks;
    else
        ++irq_unmasks;
}

static void setup(void)
{
    memset(&model, 0xff, sizeof model.mem);
    model.selected = false;
    model.wel = false;
    model.status_protect = SPI_FLASH_PROTECT_ALL;
    model.busy_reads = 0;
    model.program_count = model.erase_count = model.wren_count = model.wrdi_count = 0;
    model.ewsr_seen = false;
    log_text[0] = '\0';
    irq_masks = irq_unmasks = 0;
    struct spi_flash_hal fh = {&model, NULL, m_select, m_exchange, NULL, NULL};
    spi_flash_construct(&flash, &fh);
    struct speech_hal sh = {NULL, h_mask, h_log};
    speech_init(&sp, &flash, &sh);
}

static int32_t pcm(int n)
{
    /* a slow triangle wave in the 13-bit range the A-law encoder sees */
    int v = ((n * 97) % 4000) - 2000;
    return (int32_t)((uint32_t)(uint16_t)(int16_t)(v * 8) << 16);
}

static void test_idle_hooks(void)
{
    setup();
    CHECK_EQ_INT(SPEECH_IDLE, speech_mode(&sp));
    speech_record_sample(&sp, pcm(1));
    CHECK_EQ_INT(0, sp.fill);
    CHECK_EQ_INT(0, speech_play_sample(&sp));
    CHECK(!speech_pump(&sp));
    CHECK_EQ_INT(0, (long long)speech_stop(&sp));
    CHECK_EQ_STR("", log_text);
}

static void test_record_programs_flash(void)
{
    setup();
    speech_start(&sp, SPEECH_RECORD, 0x1000, 0x2800);
    CHECK_EQ_STR("speech: recording 0x1000 to 0x2800\n", log_text);
    CHECK_EQ_INT(SPEECH_RECORD, speech_mode(&sp));
    CHECK_EQ_INT(0, model.status_protect);                  /* unprotected */
    CHECK_EQ_INT(2, model.erase_count);                      /* 0x1000 and 0x2000, 0x2800 is not a sector start */

    /* the audio tick pushes samples, the pump drains all but the newest byte */
    uint8_t expect[40];
    for (int n = 0; n < 40; ++n) {
        speech_record_sample(&sp, pcm(n));
        expect[n] = audio_alaw_encode(pcm(n));
        for (int k = 0; k < 6; ++k)
            CHECK(speech_pump(&sp));
    }
    CHECK_EQ_INT(1, sp.fill);                                /* newest byte stays */
    CHECK_EQ_INT(0x1000 + 39, (long long)sp.addr);
    for (int n = 0; n < 39; ++n)
        CHECK_EQ_INT(expect[n], model.mem[0x1000 + n]);
    CHECK_EQ_INT(0xff, model.mem[0x1000 + 39]);

    CHECK(irq_masks > 0 && irq_masks == irq_unmasks);

    unsigned wrdi = model.wrdi_count;
    uint32_t at = speech_stop(&sp);
    CHECK_EQ_INT(0x1000 + 39, (long long)at);
    CHECK_EQ_STR("speech: recording 0x1000 to 0x2800\nspeech: stopped at 0x1027\n", log_text);
    CHECK_EQ_INT(SPEECH_IDLE, speech_mode(&sp));
    CHECK_EQ_INT(wrdi + 1, model.wrdi_count);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, model.status_protect);
    CHECK(!speech_pump(&sp));
}

static void test_record_ring_full_drops(void)
{
    setup();
    speech_start(&sp, SPEECH_RECORD, 0x0, 0x1000);
    for (int n = 0; n < 40; ++n)
        speech_record_sample(&sp, pcm(n));
    CHECK_EQ_INT(SPEECH_RING_SIZE, sp.fill);
    for (int n = 0; n < SPEECH_RING_SIZE; ++n)
        CHECK_EQ_INT(audio_alaw_encode(pcm(n)), sp.ring[n]);
}

static void test_record_stops_at_end(void)
{
    setup();
    speech_start(&sp, SPEECH_RECORD, 0x0, 4);
    for (int n = 0; n < 12; ++n) {
        speech_record_sample(&sp, pcm(n));
        for (int k = 0; k < 6; ++k)
            (void)speech_pump(&sp);
    }
    CHECK_EQ_INT(SPEECH_IDLE, speech_mode(&sp));
    CHECK_EQ_INT(4, model.program_count);
    CHECK(strstr(log_text, "speech: stopped at 0x4\n") != NULL);
}

static void test_record_waits_for_busy_flash(void)
{
    setup();
    speech_start(&sp, SPEECH_RECORD, 0x0, 0x100);
    speech_record_sample(&sp, pcm(1));
    speech_record_sample(&sp, pcm(2));
    speech_record_sample(&sp, pcm(3));
    CHECK(speech_pump(&sp));
    CHECK_EQ_INT(1, model.program_count);
    /* the next pump finds the part busy (2 busy status reads) and programs nothing */
    CHECK(speech_pump(&sp));
    CHECK_EQ_INT(1, model.program_count);
    CHECK(speech_pump(&sp));
    CHECK(speech_pump(&sp));
    CHECK_EQ_INT(2, model.program_count);
}

static void test_play_streams_flash(void)
{
    setup();
    for (int n = 0; n < 64; ++n)
        model.mem[0x3000 + n] = audio_alaw_encode(pcm(n));
    speech_start(&sp, SPEECH_PLAY, 0x3000, 0x3000 + 40);
    CHECK_EQ_STR("speech: playing 0x3000 to 0x3028\n", log_text);
    CHECK_EQ_INT(8, sp.fill);                                /* prefilled once */
    CHECK_EQ_INT(0x3008, (long long)sp.addr);

    int played = 0;
    int guard = 0;
    while (speech_mode(&sp) == SPEECH_PLAY && guard++ < 400) {
        (void)speech_pump(&sp);
        /* the audio tick pops a few samples between pumps */
        for (int k = 0; k < 3; ++k) {
            if (speech_mode(&sp) == SPEECH_PLAY && sp.fill != 0 && played < 40) {
                int32_t got = speech_play_sample(&sp);
                int32_t want = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(audio_alaw_encode(pcm(played))) << 16);
                CHECK_EQ_INT(want, got);
                ++played;
            }
        }
    }
    /* the session ends when the flash address reaches the end; bytes still in the ring are lost */
    CHECK_EQ_INT(SPEECH_IDLE, speech_mode(&sp));
    CHECK(played >= 25 && played <= 40);
    CHECK(strstr(log_text, "speech: stopped at 0x3028\n") != NULL);
    CHECK_EQ_INT(0, model.wrdi_count);                       /* no write-disable after playback */
    CHECK_EQ_INT(0, speech_play_sample(&sp));
}

static void test_play_refill_threshold(void)
{
    setup();
    speech_start(&sp, SPEECH_PLAY, 0x0, 0x100);
    CHECK_EQ_INT(8, sp.fill);
    CHECK(speech_pump(&sp));
    CHECK_EQ_INT(8, sp.fill);                                /* more than 7 queued: no read */
    for (int k = 0; k < 2; ++k)
        (void)speech_play_sample(&sp);
    CHECK(speech_pump(&sp));
    CHECK_EQ_INT(14, sp.fill);
    CHECK_EQ_INT(0x10, (long long)sp.addr);
    CHECK_EQ_INT(0, sp.write_index);                         /* wrapped to the start of the ring */
}

static void test_other_modes_are_inert(void)
{
    setup();
    speech_start(&sp, 3, 0x100, 0x200);
    CHECK_EQ_INT(3, speech_mode(&sp));
    CHECK(!speech_pump(&sp));
    CHECK_EQ_INT(0, speech_play_sample(&sp));
    speech_record_sample(&sp, pcm(1));
    CHECK_EQ_INT(0, sp.fill);
    CHECK(strstr(log_text, "speech: playing 0x100 to 0x200\n") != NULL);
}

static void test_mixer_bindings(void)
{
    setup();
    speech_start(&sp, SPEECH_RECORD, 0x0, 0x1000);
    speech_hal_record(&sp, pcm(5));
    CHECK_EQ_INT(1, sp.fill);
    speech_stop(&sp);
    speech_start(&sp, SPEECH_PLAY, 0x0, 0x10);
    CHECK(speech_hal_play(&sp) != 1);
}

int main(void)
{
    RUN(test_idle_hooks);
    RUN(test_record_programs_flash);
    RUN(test_record_ring_full_drops);
    RUN(test_record_stops_at_end);
    RUN(test_record_waits_for_busy_flash);
    RUN(test_play_streams_flash);
    RUN(test_play_refill_threshold);
    RUN(test_other_modes_are_inert);
    RUN(test_mixer_bindings);
    return test_report("speech");
}
