/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The complete PTT release of a radio unit, per program mode: when the RTP stream stalls in a call, and when a call ends.
 *
 * Why: the peer keys the radio through the audio stream, so if the stream stops while PTT is on, nothing would ever unkey it. */
#ifndef RRC_RADIO_RTP_PTT_OFF_H
#define RRC_RADIO_RTP_PTT_OFF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum rtp_ptt_off_pin {
    RTP_PTT_OFF_PIN_P326,  /* PTT / power key output */
    RTP_PTT_OFF_PIN_P130   /* radio power line output */
};

struct rtp_ptt_off_hal {
    void *ctx;
    /* Cancel a pending delayed release and the PTT-state memo bytes. */
    void (*cancel_delayed_release)(void *ctx);
    /* Clear the "transmitting" memo. */
    void (*clear_tx_memo)(void *ctx);
    /* COM0 bytes inside a TX bracket, and single raw bytes. */
    void (*com0_bracketed)(void *ctx, const uint8_t *data, size_t len);
    void (*com0_byte)(void *ctx, uint8_t byte);
    void (*pin_write)(void *ctx, enum rtp_ptt_off_pin pin, bool level);
    /* Pulse-link PTT frame, "off" (modes 9 and 13). */
    void (*pulse_ptt_off)(void *ctx);
    log_fn log;
};

struct rtp_ptt_off_config {
    bool control_panel;     /* panels do nothing */
    uint8_t program_mode;
    uint16_t com0_baud;     /* 16-bit field (38400 fits) */
    uint8_t head_flags;     /* mode 2 head flag bits other than PTT */
    bool ic2725_variant;    /* mode 7 variant that takes a key-up frame */
    const char *reason;     /* log line; NULL = "ptt off: rtp timeout" */
};

void rtp_ptt_off(const struct rtp_ptt_off_config *cfg, const struct rtp_ptt_off_hal *hal);

#endif
