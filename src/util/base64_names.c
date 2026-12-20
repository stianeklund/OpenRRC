/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base64_names.h"

#include <stdlib.h>
#include <string.h>
#include "util/fw_atoi.h"
#include "util/fmt.h"

static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static bool is_space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/* Validate what may follow the first '=' and the leftover-bits byte. */
static long finish_padding(const char *rest, unsigned phase, const uint8_t *out, size_t n)
{
    if (phase < 2)
        return BASE64_ERROR;
    if (phase == 2) {
        while (is_space(*rest))
            ++rest;
        if (*rest != '=')
            return BASE64_ERROR;
        ++rest;
    }
    for (; *rest != '\0'; ++rest) {
        if (!is_space(*rest))
            return BASE64_ERROR;
    }
    if (out != NULL && out[n] != 0)
        return BASE64_ERROR;
    return (long)n;
}

long base64_decode(const char *src, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned phase = 0;

    for (; *src != '\0'; ++src) {
        if (is_space(*src))
            continue;
        if (*src == '=')
            return finish_padding(src + 1, phase, out, n);

        const char *hit = strchr(ALPHABET, *src);
        if (hit == NULL)
            return BASE64_ERROR;
        unsigned v = (unsigned)(hit - ALPHABET);

        switch (phase) {
        case 0:
            if (out != NULL) {
                if (n >= cap)
                    return BASE64_ERROR;
                out[n] = (uint8_t)(v << 2);
            }
            break;
        case 1:
            if (out != NULL) {
                if (cap <= n + 1)
                    return BASE64_ERROR;
                out[n] = (uint8_t)(out[n] | (v >> 4));
                out[n + 1] = (uint8_t)(v << 4);
            }
            ++n;
            break;
        case 2:
            if (out != NULL) {
                if (cap <= n + 1)
                    return BASE64_ERROR;
                out[n] = (uint8_t)(out[n] | (v >> 2));
                out[n + 1] = (uint8_t)(v << 6);
            }
            ++n;
            break;
        default:
            if (out != NULL) {
                if (n >= cap)
                    return BASE64_ERROR;
                out[n] = (uint8_t)(out[n] | v);
            }
            ++n;
            break;
        }
        phase = (phase + 1) & 3u;
    }
    return phase == 0 ? (long)n : BASE64_ERROR;
}

void k3_cat_init(struct k3_cat *k, const struct k3_cat_hal *hal)
{
    memset(k, 0, sizeof *k);
    k->hal = *hal;
}

static void log_line(const struct k3_cat *k, const char *format, const char *line)
{
    char text[96];
    fmt_snprintf(text, sizeof text, format, line);
    k->hal.log(k->hal.ctx, LOG_TAG(LOG_RADIO, LOG_DEBUG), text);
}

static size_t filter_id(struct k3_cat *k, bool from_network, const char *line, size_t len)
{
    if (((unsigned)fw_atoi(line + 2) & 0xffffu) != 17u)
        return from_network ? 0 : len;
    if (from_network) {
        k->k3_remote_seen = true;
        log_line(k, "K3 ID from the remote side [%s]\n", line);
        return 0;
    }
    k->k3_local_seen = true;
    log_line(k, "K3 ID from the radio [%s]\n", line);
    return len;
}

static size_t filter_ctrl_panel(struct k3_cat *k, bool from_network, const char *line, size_t len)
{
    if (memcmp(line, "PS", 2) == 0) {
        if (from_network) {
            if (line[2] == '1')
                k->ps_state[0] = k->ps_state[1] = 0;
            return 0;
        }
        if (k->ps_holdoff != 0)
            return 0;
        k->ps_holdoff = K3_PS_HOLDOFF;
        return len;
    }
    if (k->keyer_enabled && memcmp(line, "KS", 2) == 0) {
        /* As in v2.95, a KS line whose third character is not a digit (a "KS;" query) is swallowed as well,
         * without a speed update. */
        if (is_digit(line[2]))
            k->hal.set_keyer_wpm(k->hal.ctx, (uint8_t)((unsigned)fw_atoi(line + 2) & 0xffu));
        return 0;
    }
    return len;
}

size_t k3_cat_filter(struct k3_cat *k, bool from_network, char *buf, size_t len)
{
    char line[K3_CAT_LINE_MAX + 1] = {0};
    size_t copy = len < K3_CAT_LINE_MAX ? len : K3_CAT_LINE_MAX;

    buf[len] = '\0';
    memcpy(line, buf, copy);
    line[copy] = '\0';

    if (memcmp(line, "ID", 2) == 0)
        return filter_id(k, from_network, line, len);
    if (!k->ctrl_panel)
        return memcmp(line, "PS", 2) == 0 ? 0 : len;
    return filter_ctrl_panel(k, from_network, line, len);
}
