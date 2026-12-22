/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PTT release on RTP timeout. */
#include "radio/rtp_ptt_off.h"

enum {
    MODE_IC7100 = 2,
    MODE_AURORA = 6,
    MODE_IC2725 = 7,
    MODE_ICE2820 = 9,
    MODE_TRANSPARENT_EM = 11,
    MODE_DX_SR8 = 12,
    MODE_NANO_PULSE = 13,
    BAUD_38400 = 38400,
    HEAD_FRAME_LEN = 4
};

static const char DX_SR8_PTT_OFF[] = "SWDS000000000100\r\n";

void rtp_ptt_off(const struct rtp_ptt_off_config *cfg, const struct rtp_ptt_off_hal *hal)
{
    if (cfg->control_panel)
        return;
    hal->log(hal->ctx, LOG_TAG(LOG_RADIO, LOG_WARN), cfg->reason != NULL ? cfg->reason : "ptt off: rtp timeout");
    hal->cancel_delayed_release(hal->ctx);
    hal->clear_tx_memo(hal->ctx);

    switch (cfg->program_mode) {
    case MODE_IC7100: {
        const uint8_t frame[HEAD_FRAME_LEN] = {0xfe, cfg->com0_baud == BAUD_38400 ? 0x11 : 0x00, cfg->head_flags, 0xfd};
        hal->com0_bracketed(hal->ctx, frame, sizeof frame);
        return;
    }
    case MODE_AURORA:
        hal->pin_write(hal->ctx, RTP_PTT_OFF_PIN_P326, false);
        hal->pin_write(hal->ctx, RTP_PTT_OFF_PIN_P130, false);
        return;
    case MODE_IC2725:
        if (cfg->ic2725_variant) {
            static const uint8_t frame[] = {0xfe, 0x08, 0x08, 0x08, 0xfd};
            for (unsigned i = 0; i < sizeof frame; ++i)
                hal->com0_byte(hal->ctx, frame[i]);
            return;
        }
        break;
    case MODE_ICE2820:
    case MODE_NANO_PULSE:
        hal->pulse_ptt_off(hal->ctx);
        break;
    case MODE_TRANSPARENT_EM:
        hal->pin_write(hal->ctx, RTP_PTT_OFF_PIN_P326, true);
        return;
    case MODE_DX_SR8:
        for (unsigned i = 0; DX_SR8_PTT_OFF[i] != '\0'; ++i)
            hal->com0_byte(hal->ctx, (uint8_t)DX_SR8_PTT_OFF[i]);
        return;
    default:
        break;
    }
    hal->pin_write(hal->ctx, RTP_PTT_OFF_PIN_P326, false);
}
